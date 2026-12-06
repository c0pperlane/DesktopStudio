// Windows fork of upstream src/launch/launch.cpp (Quickshell 9b0f339b). Differences:
//  - HOME / XDG_* point at the CONTRACT fake home and are set explicitly (forward slashes)
//    before Common::INITIAL_ENVIRONMENT is captured, so Process children see them too;
//  - Quickshell data/state/cache dirs live under that home (pragmas still override; $BASE is
//    the home's .local/share, .local/state, .cache);
//  - IPC uses the named pipe \\.\pipe\quickshell-ipc-<instanceId> (core/paths.cpp DS-PATCH);
//  - no daemonising, crash handler, fontconfig filter or by-pid symlinks;
//  - --run: status.json, logs\qml.log, --parent / --stop-event, retry after an initial failure;
//  - --render: hidden windows, fake screen, fixed clock, deterministic animation steps.
#include "launch.hpp"

#include <qabstractanimation.h>
#include <qapplication.h>
#include <qcryptographichash.h>
#include <qdir.h>
#include <qdiriterator.h>
#include <qeventloop.h>
#include <qfile.h>
#include <qfileinfo.h>
#include <qfilesystemwatcher.h>
#include <qguiapplication.h>
#include <qicon.h>
#include <qjsondocument.h>
#include <qjsonobject.h>
#include <qprocess.h>
#include <qquickwindow.h>
#include <private/qquickwindow_p.h>
#include <qtenvironmentvariables.h>
#include <qtextstream.h>
#include <qtimer.h>
#include <qwineventnotifier.h>

#include <windows.h>

#include "core/common.hpp"
#include "core/instanceinfo.hpp"
#include "core/logging.hpp"
#include "core/paths.hpp"
#include "core/plugin.hpp"
#include "core/qmlglobal.hpp"
#include "core/rootwrapper.hpp"
#include "hostcommon.hpp"
#include "gamemode.hpp"
#include "perf.hpp"
#include "ipc/ipc.hpp"
#include "modules/support/stubhost.hpp"
#include "modules/support/sessionlock.hpp"
#include "nativelock.hpp"
#include "qmllog.hpp"
#include "screens.hpp"
#include "status.hpp"
#include "win/appbar.hpp"
#include "wm/manager.hpp"
#include "win/process_win.hpp"
#include "commands/caelestia_auto.hpp"
#include "commands/commands.hpp"
#include "commands/palette.hpp"

namespace qmlhost {

namespace apps {
void install(); // appcatalog.cpp: Windows apps for DesktopEntries + the icon provider
}

namespace {

QString base36(quint64 number) {
	const QString digits = "0123456789abcdefghijklmnopqrstuvwxyz";
	QString result;
	do {
		result.prepend(digits[static_cast<int>(number % 36)]);
		number /= 36;
	} while (number > 0);
	return result;
}

// Advances animations only when told to (render mode determinism).
class StepAnimationDriver: public QAnimationDriver {
public:
	void step(qint64 ms) {
		this->time += ms;
		this->advance();
	}
	[[nodiscard]] qint64 elapsed() const override { return this->time; }

private:
	qint64 time = 0;
};

// Render mode never shows windows, so no render loop polishes items while the scene settles and
// grabWindow() would run a single polish pass at capture. Items that converge over several polish
// cycles (Layouts, caelestia's LazyListView inside async Loaders) need them during the settle.
void polishRenderWindows() {
	for (auto* w: QGuiApplication::allWindows()) {
		auto* qw = qobject_cast<QQuickWindow*>(w);
		if (qw == nullptr) continue;
		const auto want = qw->property("_dsWantVisible");
		if (!(want.isValid() ? want.toBool() : qw->isVisible())) continue;
		QQuickWindowPrivate::get(qw)->polishItems();
	}
}

// Intercepts standard QML Window / ApplicationWindow (e.g. settings.qml, welcome.qml) under
// --render so they never flash on screen while still recording _dsWantVisible for renderCapture().
class RenderWindowFilter: public QObject {
public:
	explicit RenderWindowFilter(QObject* parent = nullptr): QObject(parent) {}
	bool eventFilter(QObject* watched, QEvent* event) override {
		auto* qw = qobject_cast<QQuickWindow*>(watched);
		if (!qw) return false;
		if (event->type() == QEvent::PlatformSurface) {
			if (!qw->property("_dsWantVisible").isValid()) qw->setOpacity(0.0);
		} else if (event->type() == QEvent::Show && !qw->property("_dsHiding").toBool()) {
			qw->setProperty("_dsWantVisible", true);
			qw->setProperty("_dsHiding", true);
			qw->setOpacity(0.0);
			QMetaObject::invokeMethod(qw, [qw] {
				qw->hide();
				qw->setOpacity(1.0);
				qw->setProperty("_dsHiding", false);
			}, Qt::QueuedConnection);
		}
		return false;
	}
};

void pumpFor(int ms) {
	QEventLoop loop;
	QTimer::singleShot(ms, &loop, &QEventLoop::quit);
	loop.exec();
}

void setEnvPath(const char* var, const QString& path) {
	QDir().mkpath(path);
	qputenv(var, QDir::fromNativeSeparators(path).toUtf8());
}

} // namespace

Pragmas readPragmas(const QString& rootFile) {
	Pragmas p;
	p.iconTheme = qEnvironmentVariable("QS_ICON_THEME");
	p.appId = qEnvironmentVariable("QS_APP_ID");

	auto file = QFile(rootFile);
	if (!file.open(QFile::ReadOnly | QFile::Text)) {
		p.error = "Could not open config file " + rootFile;
		return p;
	}

	auto stream = QTextStream(&file);
	while (!stream.atEnd()) {
		auto line = stream.readLine().trimmed();
		if (line.startsWith("//@ pragma ")) {
			auto pragma = line.sliced(11).trimmed();
			auto isEnv = pragma.startsWith("Env ");
			auto isDefaultEnv = pragma.startsWith("DefaultEnv ");
			if (isEnv || isDefaultEnv) {
				auto content = pragma.sliced(isDefaultEnv ? 11 : 4);
				auto split = content.indexOf('=');
				if (split == -1) {
					p.error = "Env pragma '" + pragma + "' not in the form 'VAR = VALUE'";
					return p;
				}
				auto pair = qMakePair(content.sliced(0, split).trimmed(), content.sliced(split + 1).trimmed());
				(isDefaultEnv ? p.defaultEnv : p.env).append(pair);
			} else if (pragma == "UseQApplication") p.useQApplication = true;
			else if (pragma == "NativeTextRendering") p.nativeTextRendering = true;
			else if (pragma == "IgnoreSystemSettings") p.desktopSettingsAware = false;
			else if (pragma == "RespectSystemStyle") p.useSystemStyle = true;
			else if (pragma == "DropExpensiveFonts") p.dropExpensiveFonts = true;
			else if (pragma.startsWith("IconTheme ")) p.iconTheme = pragma.sliced(10).trimmed();
			else if (pragma.startsWith("AppId ")) p.appId = pragma.sliced(6).trimmed();
			else if (pragma.startsWith("ShellId ")) p.shellId = pragma.sliced(8).trimmed();
			else if (pragma.startsWith("DataDir ")) p.dataDir = pragma.sliced(8).trimmed();
			else if (pragma.startsWith("StateDir ")) p.stateDir = pragma.sliced(9).trimmed();
			else if (pragma.startsWith("CacheDir ")) p.cacheDir = pragma.sliced(9).trimmed();
			else p.unknown.append(pragma);
		} else if (line.startsWith("import")) break;
	}
	return p;
}

int runHost(HostOptions& o) {
	auto rootFile = normPath(QDir(o.configDir).filePath(o.entry));
	if (!QFileInfo(rootFile).isFile()) {
		printErr("QmlHost: entry file not found: " + QDir::toNativeSeparators(rootFile));
		return o.mode == HostOptions::Render ? ExitLoadError : ExitBadArgs;
	}

	// Single-instance guard per canonical QML file in standalone --app mode.
	HANDLE appMutex = nullptr;
	HANDLE appShowEvent = nullptr;
	if (o.mode == HostOptions::App) {
		auto canonical = normPath(QFileInfo(rootFile).canonicalFilePath()).toLower();
		auto appHash = QString::fromLatin1(QCryptographicHash::hash(canonical.toUtf8(), QCryptographicHash::Sha1).toHex().left(24));
		auto showName = (QStringLiteral("Local\\DesktopStudio.QmlHost.AppShow.") + appHash).toStdWString();
		auto mtxName = (QStringLiteral("Local\\DesktopStudio.QmlHost.App.") + appHash).toStdWString();
		appMutex = CreateMutexW(nullptr, FALSE, mtxName.c_str());
		if (appMutex != nullptr && GetLastError() == ERROR_ALREADY_EXISTS) {
			if (auto ev = OpenEventW(EVENT_MODIFY_STATE, FALSE, showName.c_str())) {
				SetEvent(ev);
				CloseHandle(ev);
			}
			CloseHandle(appMutex);
			return ExitOk;
		}
		appShowEvent = CreateEventW(nullptr, FALSE, FALSE, showName.c_str());
	}

	// Ensure compat overlays + vendored submodules are present on shell copies before scanning.
	if (!o.shellDir.isEmpty() || QFileInfo(o.configDir + "/.qmlhost-compat.json").isFile()) {
		applyCompatOverlays(o.configDir, false);
	}

	auto pragmas = readPragmas(rootFile);
	if (!pragmas.error.isEmpty()) {
		printErr("QmlHost: " + pragmas.error);
		return o.mode == HostOptions::Render ? ExitLoadError : ExitBadArgs;
	}

	auto pathId = QString(QCryptographicHash::hash(rootFile.toUtf8(), QCryptographicHash::Md5).toHex());
	auto shellId = !pragmas.shellId.isEmpty() ? pragmas.shellId : (!o.shellId.isEmpty() ? o.shellId : pathId);

	// ---- environment: fake HOME + XDG dirs (CONTRACT "home\") -----------------------------
	auto home = o.homeDir;
	if (home.isEmpty()) home = QDir::temp().filePath("qmlhost-home/" + pathId.left(12));
	home = QDir::fromNativeSeparators(QDir(home).absolutePath());
	setEnvPath("HOME", home);
	setEnvPath("XDG_CONFIG_HOME", home + "/.config");
	setEnvPath("XDG_STATE_HOME", home + "/.local/state");
	setEnvPath("XDG_DATA_HOME", home + "/.local/share");
	setEnvPath("XDG_CACHE_HOME", home + "/.cache");
	QDir().mkpath(home + "/bin"); // shim dir, first on PATH for Process (process_win.cpp)
	qputenv("QMLHOST_SHELL_ID", shellId.toUtf8());
	qputenv("QMLHOST_CONFIG_DIR", QDir::fromNativeSeparators(o.configDir).toUtf8());
	if (o.mode == HostOptions::App) qputenv("QMLHOST_APP_MODE", "1");
	{
		auto winUser = qEnvironmentVariable("USERNAME", QStringLiteral("user"));
		if (!qEnvironmentVariableIsSet("USER")) qputenv("USER", winUser.toUtf8());
		if (!qEnvironmentVariableIsSet("LOGNAME")) qputenv("LOGNAME", winUser.toUtf8());
		if (!qEnvironmentVariableIsSet("SHELL")) {
			auto bash = commands::gitBash();
			qputenv("SHELL", (bash.isEmpty() ? QStringLiteral("/bin/sh") : bash).toUtf8());
		}
	}

	auto overrideDir = [&](const QString& pragma, const QString& base) {
		if (pragma.isEmpty()) return base + "/quickshell/by-shell/" + shellId;
		auto v = pragma;
		v.replace("$BASE", base);
		return v;
	};
	auto dataDir = overrideDir(pragmas.dataDir, home + "/.local/share");
	auto stateDir = overrideDir(pragmas.stateDir, home + "/.local/state");
	auto cacheDir = overrideDir(pragmas.cacheDir, home + "/.cache");

	// ---- log / status (run mode) ---------------------------------------------------------
	std::unique_ptr<StatusWriter> status;
	if (o.mode == HostOptions::Run && !o.shellDir.isEmpty()) {
		QDir(o.shellDir).mkpath("logs");
		QmlLog::instance().open(QDir(o.shellDir).filePath("logs/qml.log"));
		status = std::make_unique<StatusWriter>(QDir(o.shellDir).filePath("status.json"), o.configDir);
		status->setState("starting");
	}

	LogManager::init(false, true, false, QtInfoMsg, qEnvironmentVariable("QMLHOST_LOG_RULES"));
	for (const auto& u: pragmas.unknown) qWarning() << "Unrecognized pragma" << u;

	auto launchTime = qs::Common::LAUNCH_TIME.toSecsSinceEpoch();
	auto appId = pragmas.appId.isEmpty() ? QStringLiteral("org.quickshell") : pragmas.appId;
	auto pid = static_cast<int>(GetCurrentProcessId());

	InstanceInfo::CURRENT = InstanceInfo {
	    .instanceId = base36(static_cast<quint64>(pid)) + base36(static_cast<quint64>(launchTime)),
	    .configPath = rootFile,
	    .shellId = shellId,
	    .appId = appId,
	    .launchTime = qs::Common::LAUNCH_TIME,
	    .pid = pid,
	    .display = QStringLiteral("windows"),
	};

	QsPaths::init(shellId, pathId, dataDir, stateDir, cacheDir);

	if (!pragmas.useSystemStyle) {
		qunsetenv("QT_STYLE_OVERRIDE");
		qputenv("QT_QUICK_CONTROLS_STYLE", "Fusion");
	}
	for (const auto& [var, val]: pragmas.defaultEnv) {
		if (!qEnvironmentVariableIsSet(var.toUtf8())) qputenv(var.toUtf8(), val.toUtf8());
	}
	for (const auto& [var, val]: pragmas.env) qputenv(var.toUtf8(), val.toUtf8());

	qs::Common::INITIAL_ENVIRONMENT = QProcessEnvironment::systemEnvironment();

	// ---- render-mode configuration (must precede the application) -------------------------
	auto& hooks = qs::ds::hooks();
	hooks.exitOnInitialFailure = false;
	hooks.showReloadPopup = false;
	stubConfig().renderMode = o.mode == HostOptions::Render;
	stubConfig().fakeData = o.fakeData;
	stubConfig().shellDir = o.shellDir; // WlSessionLock re-reads shell.json "lockMode"

	if (o.mode == HostOptions::Render) {
		qputenv("QT_ENABLE_HIGHDPI_SCALING", "0");
		qputenv("QT_SCALE_FACTOR", "1");
		qputenv("QSG_RENDER_LOOP", "basic");
		qputenv("QMLHOST_RENDER", "1"); // compat modules: never run power/session actions

		auto clock = o.clockMs >= 0 ? QDateTime::fromMSecsSinceEpoch(o.clockMs)
		                            : QDateTime(QDate(2026, 1, 15), QTime(9, 41, 0));
		hooks.now = [clock]() { return clock; };
		hooks.setWindowVisible = [](QWindow* window, bool visible) {
			window->setProperty("_dsWantVisible", visible);
			return true;
		};
	}

	if (!pragmas.iconTheme.isEmpty()) QIcon::setThemeName(pragmas.iconTheme);
	QGuiApplication::setDesktopFileName(appId);
	QGuiApplication::setDesktopSettingsAware(pragmas.desktopSettingsAware);

	// GPU: follows Desktop Studio's gpuMode ("igpu" vs "dgpu") unless QMLHOST_GPU overrides it (perf.cpp).
	auto gpuChoice = perf::selectAdapter(o.mode == HostOptions::Run || o.mode == HostOptions::App);

	static int qArgC = 1;
	static char arg0[] = "QmlHostCore";
	static char* qArgV[] = {arg0, nullptr};
	QGuiApplication* app = pragmas.useQApplication ? new QApplication(qArgC, qArgV)
	                                                : new QGuiApplication(qArgC, qArgV);
	if (o.mode == HostOptions::Render) app->installEventFilter(new RenderWindowFilter(app));

	qInfo().noquote() << gpuChoice;

	ScreenConfig screens;
	if (o.mode == HostOptions::Render) {
		screens.fakeScreen = true;
		screens.fakeName = o.screenName;
		screens.fakeGeometry = QRect(QPoint(0, 0), o.size);
	}
	installScreenHooks(screens);
	loadShellFonts(o.configDir, home);
	// Desktop Studio palette -> scheme.json / colors.json (shell.json "usePalette"), and ~/.face.
	palette::install(o.usePalette, home, o.mode == HostOptions::Run);
	apps::install();
	if (o.mode == HostOptions::Run && !o.shellDir.isEmpty()) writeQmllsTooling(o.configDir, home + "/.cache/qmlls");
	palette::ensureFace(home, o.fakeData);
	// ~/Pictures/Wallpapers -> Windows wallpaper folders (junctions; caelestia / end_4 wallpaper pickers).
	if (o.mode == HostOptions::Run) commands::ensureWallpaperDirs(home);
	// caelestia: Windows wallpaper when none is chosen, dynamic scheme by default, colours follow
	// the wallpaper (commands/caelestia_auto.hpp; the DS palette wins with usePalette).
	if (o.mode == HostOptions::Run) commands::caelestia_auto::install({home, o.configDir, o.shellDir, o.usePalette, true, {}});
	installShaderCache(o.configDir, home);
	installWatchdog();
	if (o.mode == HostOptions::Run || o.mode == HostOptions::App) perf::installGpuWatch();
	if (o.mode == HostOptions::Run) perf::installRun(o.perfReportSeconds);

	QuickshellTracked::init();
	QsEnginePlugin::initPlugins();
	QQuickWindow::setDefaultAlphaBuffer(true);
	if (pragmas.nativeTextRendering) QQuickWindow::setTextRenderType(QQuickWindow::NativeTextRendering);

	// ---- load hooks ------------------------------------------------------------------------
	bool loaded = false;
	QList<qs::ds::LoadError> loadErrors;
	hooks.generationLoaded = [&](EngineGeneration*, bool) {
		loaded = true;
		loadErrors.clear();
		if (status) status->generationLoaded();
	};
	hooks.loadFailed = [&](const QList<qs::ds::LoadError>& errors, bool keepsRunning) {
		loadErrors = errors;
		if (status) status->loadFailed(errors, keepsRunning);
	};
	if (status) {
		auto* st = status.get();
		QmlLog::instance().setWarningCallback([st]() {
			QMetaObject::invokeMethod(st, &StatusWriter::scheduleWrite, Qt::QueuedConnection);
		});
	}

	int code = ExitOk;

	if (o.mode == HostOptions::Render) {
		auto* root = new RootWrapper(rootFile, shellId);
		if (!loaded) {
			for (const auto& e: loadErrors) {
				auto file = QDir::toNativeSeparators(relativePath(o.configDir, e.file));
				printErr(QString("%1:%2:%3: %4").arg(file).arg(e.line).arg(e.column).arg(e.message));
			}
			if (loadErrors.isEmpty()) printErr("QmlHost: configuration failed to load");
			code = ExitLoadError;
		} else {
			auto* driver = new StepAnimationDriver();
			driver->install();
			const int step = 16;
			for (int t = 0; t < o.settleMs; t += step) {
				pumpFor(step);
				driver->step(step);
				polishRenderWindows();
			}
			bool ipcOk = true;
			for (const auto& call: o.ipcCalls) ipcOk = renderIpcCall(call) && ipcOk;
			if (!o.ipcCalls.isEmpty()) {
				for (int t = 0; t < o.settleMs; t += step) {
					pumpFor(step);
					driver->step(step);
					polishRenderWindows();
				}
			}
			// --type: key events into the focused text field, then settle again (Process
			// results such as `caelestia scheme list` arrive during the settle).
			for (const auto& text: o.typeTexts) {
				ipcOk = renderTypeText(text) && ipcOk;
				for (int t = 0; t < o.settleMs; t += step) {
					pumpFor(step);
					driver->step(step);
					polishRenderWindows();
				}
			}
			code = ipcOk ? renderCapture(o) : ExitBadArgs;
			if (code == ExitOk && o.idleProbeMs > 0) {
				auto probe = perf::idleProbe(o.idleProbeMs, [&](int ms) {
					pumpFor(ms);
					driver->step(ms);
					polishRenderWindows();
				});
				auto json = QJsonDocument(probe).toJson();
				if (!o.idleReport.isEmpty()) {
					QFile f(o.idleReport);
					if (f.open(QFile::WriteOnly | QFile::Truncate)) f.write(json);
				}
				printOut(QString("idle probe %1 ms: %2 frames without the idle governor, %3 with it (%4 animations paused)")
				             .arg(o.idleProbeMs)
				             .arg(probe["ungoverned"].toObject()["frames"].toInt())
				             .arg(probe["governed"].toObject()["frames"].toInt())
				             .arg(probe["pausedCount"].toInt()));
			}
			driver->uninstall();
			delete driver;
		}
		delete root;
	} else if (o.mode == HostOptions::App) {
		QGuiApplication::setQuitOnLastWindowClosed(true);

		std::unique_ptr<QWinEventNotifier> showNotifier;
		if (appShowEvent != nullptr) {
			showNotifier = std::make_unique<QWinEventNotifier>(appShowEvent);
			QObject::connect(showNotifier.get(), &QWinEventNotifier::activated, app, [] {
				for (auto* w: QGuiApplication::topLevelWindows()) {
					if (!w->isVisible()) continue;
					if (w->windowState() & Qt::WindowMinimized) w->showNormal();
					w->raise();
					w->requestActivate();
				}
			});
		}

		HANDLE stopHandle = nullptr;
		std::unique_ptr<QWinEventNotifier> stopNotifier;
		if (!o.stopEvent.isEmpty()) {
			auto name = o.stopEvent.toStdWString();
			stopHandle = OpenEventW(SYNCHRONIZE | EVENT_MODIFY_STATE, FALSE, name.c_str());
			if (stopHandle == nullptr) stopHandle = CreateEventW(nullptr, TRUE, FALSE, name.c_str());
			if (stopHandle != nullptr) {
				stopNotifier = std::make_unique<QWinEventNotifier>(stopHandle);
				QObject::connect(stopNotifier.get(), &QWinEventNotifier::activated, app, &QCoreApplication::quit);
			}
		}

		HANDLE parentHandle = nullptr;
		std::unique_ptr<QWinEventNotifier> parentNotifier;
		bool parentGone = false;
		if (o.parentPid > 0) {
			parentHandle = OpenProcess(SYNCHRONIZE, FALSE, static_cast<DWORD>(o.parentPid));
			if (parentHandle != nullptr) {
				parentNotifier = std::make_unique<QWinEventNotifier>(parentHandle);
				QObject::connect(parentNotifier.get(), &QWinEventNotifier::activated, app, &QCoreApplication::quit);
			} else {
				parentGone = true;
			}
		}

		auto* root = new RootWrapper(rootFile, shellId + "-app");
		if (!loaded) {
			for (const auto& e: loadErrors) {
				auto file = QDir::toNativeSeparators(relativePath(o.configDir, e.file));
				printErr(QString("%1:%2:%3: %4").arg(file).arg(e.line).arg(e.column).arg(e.message));
			}
			if (loadErrors.isEmpty()) printErr("QmlHost --app: configuration failed to load");
			code = ExitLoadError;
		} else {
			if (parentGone) QTimer::singleShot(0, app, &QCoreApplication::quit);
			code = QGuiApplication::exec();
		}
		delete root;
		process::shutdown();
		if (stopHandle) CloseHandle(stopHandle);
		if (parentHandle) CloseHandle(parentHandle);
		if (appShowEvent) CloseHandle(appShowEvent);
		if (appMutex) CloseHandle(appMutex);
	} else {
		qs::ipc::IpcServer::start();
		QsPaths::instance()->createLock();
		installLockFailsafe(); // Ctrl+Alt+Shift+Q: force-release locks, hooks, focus grabs (support/sessionlock.hpp)
		nativelock::start(o.shellDir); // Win+L / sleep / idle -> the shell's lock (host/nativelock.hpp)
		QGuiApplication::setQuitOnLastWindowClosed(false);

		// --stop-event: Studio creates it first and sets it to request a clean stop.
		HANDLE stopHandle = nullptr;
		std::unique_ptr<QWinEventNotifier> stopNotifier;
		if (!o.stopEvent.isEmpty()) {
			auto name = o.stopEvent.toStdWString();
			stopHandle = OpenEventW(SYNCHRONIZE | EVENT_MODIFY_STATE, FALSE, name.c_str());
			if (stopHandle == nullptr) stopHandle = CreateEventW(nullptr, TRUE, FALSE, name.c_str());
			if (stopHandle != nullptr) {
				stopNotifier = std::make_unique<QWinEventNotifier>(stopHandle);
				QObject::connect(stopNotifier.get(), &QWinEventNotifier::activated, app, [] {
					qInfo() << "Stop event signalled; exiting.";
					QCoreApplication::quit();
				});
			} else {
				qWarning() << "Could not open or create stop event" << o.stopEvent;
			}
		}

		// --parent: exit when the parent process dies.
		HANDLE parentHandle = nullptr;
		std::unique_ptr<QWinEventNotifier> parentNotifier;
		bool parentGone = false;
		if (o.parentPid > 0) {
			parentHandle = OpenProcess(SYNCHRONIZE, FALSE, static_cast<DWORD>(o.parentPid));
			if (parentHandle != nullptr) {
				parentNotifier = std::make_unique<QWinEventNotifier>(parentHandle);
				QObject::connect(parentNotifier.get(), &QWinEventNotifier::activated, app, [] {
					qInfo() << "Parent process exited; exiting.";
					QCoreApplication::quit();
				});
			} else {
				parentGone = true;
			}
		}

		auto* root = new RootWrapper(rootFile, shellId);

		// Tiling window manager (shell.json "tiling"; follows the manifest live, stops on quit).
		wm::startForShell(wm::ShellContext {o.shellDir, o.configDir, home});
		// Game mode (shell.json "gameMode"): full-screen app in front -> bars lowered, shortcuts paused.
		if (qEnvironmentVariable("QMLHOST_NO_GAME_MODE") != "1") gamemode::start(o.shellDir);

		// Initial failure: keep running (state "error") and retry when any config file changes.
		QFileSystemWatcher retryWatcher;
		QTimer retryTimer;
		retryTimer.setSingleShot(true);
		retryTimer.setInterval(300);
		auto armRetry = [&]() {
			if (!retryWatcher.files().isEmpty()) retryWatcher.removePaths(retryWatcher.files());
			if (!retryWatcher.directories().isEmpty()) retryWatcher.removePaths(retryWatcher.directories());
			QStringList paths {o.configDir};
			QDirIterator it(o.configDir, {"*.qml", "*.js", "*.mjs", "qmldir", "*.json"}, QDir::Files | QDir::Dirs | QDir::NoDotAndDotDot, QDirIterator::Subdirectories);
			while (it.hasNext()) paths.append(it.next());
			retryWatcher.addPaths(paths);
		};
		QObject::connect(&retryWatcher, &QFileSystemWatcher::fileChanged, &retryTimer, qOverload<>(&QTimer::start));
		QObject::connect(&retryWatcher, &QFileSystemWatcher::directoryChanged, &retryTimer, qOverload<>(&QTimer::start));
		QObject::connect(&retryTimer, &QTimer::timeout, app, [&]() {
			if (loaded) return;
			qInfo() << "Retrying configuration load after a change...";
			root->reloadGraph(true);
			if (!loaded) armRetry();
			else {
				retryWatcher.removePaths(retryWatcher.files() + retryWatcher.directories());
			}
		});
		if (!loaded) {
			qCritical() << "Initial load failed; waiting for changes in" << o.configDir;
			if (status && status->state() != "error") status->setState("error");
			armRetry();
		}

		if (parentGone) {
			qInfo() << "Parent process" << o.parentPid << "is not running; exiting.";
			QTimer::singleShot(0, app, &QCoreApplication::quit);
		}

		code = QGuiApplication::exec();

		const bool gpuSwitch = (code == ExitGpuSwitch);
		if (status) status->setState(gpuSwitch ? "starting" : "stopped");
		delete root; // destroys the generation, its windows and their AppBars
		appbar::removeAll();
		process::shutdown();
		if (status) status->writeNow();
		if (stopHandle) CloseHandle(stopHandle);
		if (parentHandle) CloseHandle(parentHandle);
		code = gpuSwitch ? ExitGpuSwitch : ExitOk;
	}

	QmlLog::instance().setWarningCallback(nullptr);
	hooks = qs::ds::Hooks();
	delete app;
	return code;
}

} // namespace qmlhost
