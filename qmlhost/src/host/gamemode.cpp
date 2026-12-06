#include "gamemode.hpp"

#include <algorithm>
#include <atomic>
#include <mutex>
#include <set>
#include <vector>

#include <qcoreapplication.h>
#include <qdir.h>
#include <qfile.h>
#include <qfileinfo.h>
#include <qjsondocument.h>
#include <qloggingcategory.h>
#include <qpointer.h>
#include <qtimer.h>

#include <windows.h>
#include <dwmapi.h>
#include <shellapi.h>

#include "modules/desktop/hotkeys.hpp"
#include "modules/support/sessionlock.hpp"
#include "perf.hpp"
#include "win/panelwindow.hpp"
#include "wm/rules.hpp"

Q_LOGGING_CATEGORY(logGame, "qmlhost.gamemode", QtInfoMsg);

namespace qmlhost::gamemode {

// ---------------------------------------------------------------------------- classification

const char* kindName(Kind k) {
	switch (k) {
	case Kind::None: return "none";
	case Kind::Borderless: return "borderless full-screen window";
	case Kind::Exclusive: return "exclusive full-screen app";
	}
	return "none";
}

namespace {

bool isShellSurface(const QString& winClass, const QString& exeBase) {
	// The desktop, the taskbar and the shell's own full-screen surfaces (Alt+Tab, Task View, Start,
	// search, the Windows lock screen).
	static const QStringList shellClasses {"Progman", "WorkerW", "Shell_TrayWnd", "Shell_SecondaryTrayWnd",
	                                       "XamlExplorerHostIslandWindow", "MultitaskingViewFrame", "ForegroundStaging",
	                                       "Windows.UI.Core.CoreWindow", "TaskListThumbnailWnd", "LockScreenBackstopFrame"};
	static const QStringList shellApps {"startmenuexperiencehost", "searchhost", "searchapp", "shellexperiencehost", "lockapp", "logonui"};
	return shellClasses.contains(winClass) || shellApps.contains(exeBase);
}

bool rectCovers(const RECT& r, const RECT& m) {
	return m.right > m.left && m.bottom > m.top && r.left <= m.left && r.top <= m.top && r.right >= m.right && r.bottom >= m.bottom;
}

} // namespace

Kind classify(const WindowDesc& w, QString* why) {
	auto no = [&](const char* reason) {
		if (why) *why = QString::fromLatin1(reason);
		return Kind::None;
	};
	if (!w.exists) return no("no foreground window");
	if (w.ownProcess) return no("a QmlHost window");
	if (w.desktopStudio) return no("a Desktop Studio window");
	if (isShellSurface(w.winClass, w.exeBase)) return no("a Windows shell surface");
	if (!w.visible || w.minimized || w.cloaked) return no("not visible");
	if (w.quns == QunsD3DFullScreen) {
		if (why) *why = "Windows reports an exclusive D3D full-screen app";
		return Kind::Exclusive;
	}
	const auto& m = w.monitor;
	if (m.right <= m.left || m.bottom <= m.top) return no("no monitor");
	bool covers = w.rect.left <= m.left && w.rect.top <= m.top && w.rect.right >= m.right && w.rect.bottom >= m.bottom;
	if (!covers) return no("does not cover its monitor");
	bool caption = (w.style & WS_CAPTION) == WS_CAPTION;
	bool popup = (w.style & WS_POPUP) != 0;
	// A maximised window's frame hangs over the monitor edges: it covers the monitor too.
	if (w.maximized && caption) return no("a maximised window with a title bar");
	if (!caption || popup) {
		if (why) *why = popup ? "a pop-up window covering its monitor" : "a window without a title bar covering its monitor";
		return Kind::Borderless;
	}
	if (w.quns == QunsBusy) {
		if (why) *why = "covers its monitor and Windows reports a full-screen app";
		return Kind::Borderless;
	}
	return no("a window with a title bar");
}

// ---------------------------------------------------------------------------- state machine

Machine::Change Machine::apply(bool active, Kind kind, unsigned long long window, unsigned long long monitor) {
	Change c;
	if (!active && !this->mActive) return c;
	if (active && this->mActive && this->mKind == kind && this->mWindow == window && this->mMonitor == monitor) return c;
	c.changed = true;
	c.oldMonitor = this->mActive ? this->mMonitor : 0;
	c.entered = active && !this->mActive;
	c.left = !active && this->mActive;
	this->mActive = active;
	this->mKind = active ? kind : Kind::None;
	this->mWindow = active ? window : 0;
	this->mMonitor = active ? monitor : 0;
	return c;
}

Machine::Change Machine::feed(Kind kind, unsigned long long window, unsigned long long monitor) {
	this->lastSeen = kind;
	this->lastWindow = window;
	this->lastMonitor = monitor;
	return this->apply(this->mEnabled && kind != Kind::None && monitor != 0, kind, window, monitor);
}

Machine::Change Machine::setEnabled(bool on) {
	this->mEnabled = on;
	return this->apply(on && this->lastSeen != Kind::None && this->lastMonitor != 0, this->lastSeen, this->lastWindow, this->lastMonitor);
}

bool readEnabled(const QJsonObject& manifest) {
	auto v = manifest.value("gameMode");
	return v.isBool() ? v.toBool() : true;
}

// ---------------------------------------------------------------------------- process state

namespace {

std::atomic<unsigned long long> gMonitor {0}; // NOLINT
std::atomic<bool> gPaused {false};            // NOLINT
std::mutex gMonitorsMutex;                    // NOLINT
std::set<HMONITOR> gFullscreenMonitors;       // NOLINT

QString exeOf(HWND h, DWORD* pidOut) {
	DWORD pid = 0;
	GetWindowThreadProcessId(h, &pid);
	if (pidOut) *pidOut = pid;
	QString out;
	if (HANDLE p = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid)) {
		wchar_t buf[MAX_PATH * 2] {};
		DWORD n = MAX_PATH * 2;
		if (QueryFullProcessImageNameW(p, 0, buf, &n)) out = QString::fromWCharArray(buf, static_cast<int>(n));
		CloseHandle(p);
	}
	return out;
}

class Watcher: public QObject {
public:
	explicit Watcher(QString shellDir): QObject(QCoreApplication::instance()), shellDir(std::move(shellDir)) {
		this->debounce.setSingleShot(true);
		this->debounce.setInterval(150);
		QObject::connect(&this->debounce, &QTimer::timeout, this, [this] { this->evaluate(); });
		// Exclusive mode and windows going full-screen without a location event; also the lock.
		this->poll.setInterval(2000);
		this->poll.setTimerType(Qt::CoarseTimer);
		QObject::connect(&this->poll, &QTimer::timeout, this, [this] { this->evaluate(); });
		this->manifestTimer.setInterval(3000);
		this->manifestTimer.setTimerType(Qt::CoarseTimer);
		QObject::connect(&this->manifestTimer, &QTimer::timeout, this, [this] { this->readManifest(false); });
		this->readManifest(true);
		gWatcher = this;
		this->fgHook = SetWinEventHook(EVENT_SYSTEM_FOREGROUND, EVENT_SYSTEM_FOREGROUND, nullptr, &Watcher::winEvent, 0, 0, WINEVENT_OUTOFCONTEXT);
		this->poll.start();
		this->manifestTimer.start();
		this->trackForeground(GetForegroundWindow());
		this->evaluate();
		QObject::connect(QCoreApplication::instance(), &QCoreApplication::aboutToQuit, this, [this] { this->stop(); });
	}

	void stop() {
		if (this->fgHook) UnhookWinEvent(this->fgHook);
		if (this->locHook) UnhookWinEvent(this->locHook);
		this->fgHook = this->locHook = nullptr;
		this->poll.stop();
		this->manifestTimer.stop();
		const bool hadMonitors = !this->lastMonitors.empty();
		this->lastMonitors.clear();
		this->publish(this->machine.setEnabled(false), hadMonitors, {}, "QmlHost is stopping");
		gWatcher = nullptr;
	}

private:
	static void CALLBACK winEvent(HWINEVENTHOOK, DWORD event, HWND hwnd, LONG idObject, LONG idChild, DWORD, DWORD) {
		if (gWatcher == nullptr) return;
		if (event == EVENT_SYSTEM_FOREGROUND) {
			gWatcher->trackForeground(hwnd);
			gWatcher->debounce.start();
			return;
		}
		if (event == EVENT_OBJECT_LOCATIONCHANGE && idObject == OBJID_WINDOW && idChild == CHILDID_SELF && hwnd == GetForegroundWindow())
			gWatcher->debounce.start();
	}

	// Location changes of the foreground window's process only (not every window on screen).
	void trackForeground(HWND fg) {
		DWORD pid = 0;
		if (fg) GetWindowThreadProcessId(fg, &pid);
		if (pid == this->locPid) return;
		if (this->locHook) UnhookWinEvent(this->locHook);
		this->locHook = nullptr;
		this->locPid = pid;
		if (pid != 0 && pid != GetCurrentProcessId())
			this->locHook = SetWinEventHook(EVENT_OBJECT_LOCATIONCHANGE, EVENT_OBJECT_LOCATIONCHANGE, nullptr, &Watcher::winEvent, pid, 0, WINEVENT_OUTOFCONTEXT);
	}

	void readManifest(bool first) {
		QFile f(this->shellDir + "/shell.json");
		bool on = true;
		if (f.open(QIODevice::ReadOnly)) on = readEnabled(QJsonDocument::fromJson(f.readAll()).object());
		if (qEnvironmentVariable("QMLHOST_NO_GAME_MODE") == "1") on = false;
		if (!first && on == this->machine.enabled()) return;
		if (first) {
			qCInfo(logGame).noquote() << (on ? "game mode on: bars drop below and shortcuts pause while a full-screen app is in front"
			                                 : "game mode off (shell.json \"gameMode\": false)");
			this->machine.setEnabled(on);
			return;
		}
		qCInfo(logGame).noquote() << "shell.json \"gameMode\" is now" << (on ? "true" : "false");
		const auto change = this->machine.setEnabled(on);
		if (!on) {
			const bool hadMonitors = !this->lastMonitors.empty();
			this->lastMonitors.clear();
			this->publish(change, hadMonitors, {}, "game mode turned off");
		} else {
			this->publish(change, false, this->lastMonitors, "game mode turned on");
			this->evaluate();
		}
	}

	void evaluate() {
		struct MonitorEntry {
			HMONITOR mon = nullptr;
			RECT rc {};
			bool isPrimary = false;
			bool blocked = false;
			bool covered = false;
		};
		std::vector<MonitorEntry> monitors;
		EnumDisplayMonitors(
		    nullptr,
		    nullptr,
		    [](HMONITOR mon, HDC, LPRECT, LPARAM lp) -> BOOL {
			    MONITORINFO mi {};
			    mi.cbSize = sizeof(mi);
			    if (GetMonitorInfoW(mon, &mi)) {
				    auto* list = reinterpret_cast<std::vector<MonitorEntry>*>(lp);
				    list->push_back({mon, mi.rcMonitor, (mi.dwFlags & MONITORINFOF_PRIMARY) != 0, false, false});
			    }
			    return TRUE;
		    },
		    reinterpret_cast<LPARAM>(&monitors)
		);

		int rawQuns = QunsOther;
		QUERY_USER_NOTIFICATION_STATE q {};
		if (SUCCEEDED(SHQueryUserNotificationState(&q))) rawQuns = static_cast<int>(q);

		HWND fg = GetForegroundWindow();
		WindowDesc d;
		d.exists = fg != nullptr && IsWindow(fg);
		HMONITOR mon = nullptr;
		QString exe;
		if (d.exists) {
			DWORD pid = 0;
			exe = exeOf(fg, &pid);
			d.ownProcess = pid == GetCurrentProcessId();
			d.desktopStudio = wm::isDesktopStudioExe(exe, QCoreApplication::applicationDirPath());
			d.exeBase = QFileInfo(exe).completeBaseName().toLower();
			wchar_t cls[256] {};
			GetClassNameW(fg, cls, 256);
			d.winClass = QString::fromWCharArray(cls);
			d.visible = IsWindowVisible(fg) != FALSE;
			d.minimized = IsIconic(fg) != FALSE;
			d.maximized = IsZoomed(fg) != FALSE;
			DWORD cloaked = 0;
			d.cloaked = SUCCEEDED(DwmGetWindowAttribute(fg, DWMWA_CLOAKED, &cloaked, sizeof(cloaked))) && cloaked != 0;
			d.style = static_cast<unsigned>(GetWindowLongW(fg, GWL_STYLE));
			d.exStyle = static_cast<unsigned>(GetWindowLongW(fg, GWL_EXSTYLE));
			RECT r {};
			GetWindowRect(fg, &r);
			d.rect = {r.left, r.top, r.right, r.bottom};
			mon = MonitorFromWindow(fg, MONITOR_DEFAULTTONULL);
			MONITORINFO mi {};
			mi.cbSize = sizeof(mi);
			if (mon && GetMonitorInfoW(mon, &mi)) d.monitor = {mi.rcMonitor.left, mi.rcMonitor.top, mi.rcMonitor.right, mi.rcMonitor.bottom};
			// SHQueryUserNotificationState is system-wide: only pass QunsD3DFullScreen when fg covers its monitor
			// so a non-covering foreground window on Monitor 2 is not misclassified while Monitor 1 runs D3D.
			const bool fgCovers = mon && rectCovers(r, mi.rcMonitor);
			d.quns = (rawQuns == QunsD3DFullScreen && !fgCovers) ? QunsOther : rawQuns;
		}
		QString why;
		auto kind = classify(d, &why);
		// The shell's own lock screen is in front of everything (its surfaces are ours anyway).
		if (sessionLockEngaged()) kind = Kind::None;
		auto change = this->machine.feed(kind, reinterpret_cast<unsigned long long>(fg), reinterpret_cast<unsigned long long>(mon));

		std::set<HMONITOR> newMonitors;
		if (this->machine.enabled() && !sessionLockEngaged() && !monitors.empty()) {
			struct ScanCtx {
				std::vector<MonitorEntry>* monitors;
				int rawQuns;
				DWORD selfPid;
				QString appDir;
			} ctx {&monitors, rawQuns, GetCurrentProcessId(), QCoreApplication::applicationDirPath()};

			EnumWindows(
			    [](HWND h, LPARAM lp) -> BOOL {
				    auto* c = reinterpret_cast<ScanCtx*>(lp);
				    if (!IsWindowVisible(h) || IsIconic(h)) return TRUE;
				    RECT r {};
				    if (!GetWindowRect(h, &r) || r.right <= r.left || r.bottom <= r.top) return TRUE;

				    bool anyOverlap = false;
				    for (const auto& m: *c->monitors) {
					    if (m.covered || m.blocked) continue;
					    if (r.left < m.rc.right && r.right > m.rc.left && r.top < m.rc.bottom && r.bottom > m.rc.top) {
						    anyOverlap = true;
						    break;
					    }
				    }
				    if (!anyOverlap) return TRUE;

				    DWORD cloaked = 0;
				    if (SUCCEEDED(DwmGetWindowAttribute(h, DWMWA_CLOAKED, &cloaked, sizeof(cloaked))) && cloaked != 0) return TRUE;

				    DWORD pid = 0;
				    const QString winExe = exeOf(h, &pid);
				    if (pid == c->selfPid) return TRUE;
				    if (wm::isDesktopStudioExe(winExe, c->appDir)) return TRUE;

				    wchar_t cls[256] {};
				    GetClassNameW(h, cls, 256);
				    const QString winClass = QString::fromWCharArray(cls);
				    const QString exeBase = QFileInfo(winExe).completeBaseName().toLower();
				    if (isShellSurface(winClass, exeBase)) return TRUE;

				    const unsigned style = static_cast<unsigned>(GetWindowLongW(h, GWL_STYLE));
				    const unsigned exStyle = static_cast<unsigned>(GetWindowLongW(h, GWL_EXSTYLE));
				    const bool zoomed = IsZoomed(h) != FALSE;

				    for (auto& m: *c->monitors) {
					    if (m.covered || m.blocked) continue;
					    if (!(r.left < m.rc.right && r.right > m.rc.left && r.top < m.rc.bottom && r.bottom > m.rc.top)) continue;
					    if (rectCovers(r, m.rc)) {
						    WindowDesc wd;
						    wd.exists = true;
						    wd.visible = true;
						    wd.minimized = false;
						    wd.maximized = zoomed;
						    wd.cloaked = false;
						    wd.ownProcess = false;
						    wd.desktopStudio = false;
						    wd.winClass = winClass;
						    wd.exeBase = exeBase;
						    wd.style = style;
						    wd.exStyle = exStyle;
						    wd.rect = {r.left, r.top, r.right, r.bottom};
						    wd.monitor = {m.rc.left, m.rc.top, m.rc.right, m.rc.bottom};
						    wd.quns = c->rawQuns;
						    if (classify(wd) != Kind::None) {
							    m.covered = true;
						    } else if (!(exStyle & (WS_EX_TOPMOST | WS_EX_NOACTIVATE | WS_EX_TRANSPARENT))) {
							    m.blocked = true;
						    }
					    } else if (!(exStyle & (WS_EX_TOPMOST | WS_EX_NOACTIVATE | WS_EX_TRANSPARENT | WS_EX_TOOLWINDOW))) {
						    m.blocked = true;
					    }
				    }

				    for (const auto& m: *c->monitors) {
					    if (!m.covered && !m.blocked) return TRUE;
				    }
				    return FALSE;
			    },
			    reinterpret_cast<LPARAM>(&ctx)
			);

			for (const auto& m: monitors) {
				if (m.covered) newMonitors.insert(m.mon);
			}
		}

		const bool monitorsChanged = newMonitors != this->lastMonitors;
		if (!change.changed && !monitorsChanged) return;
		this->lastMonitors = newMonitors;

		wchar_t title[128] {};
		if (fg) GetWindowTextW(fg, title, 128);
		QString what = kind != Kind::None
		                 ? QString("%1 \"%2\" (%3) on %4x%5 monitor").arg(QString::fromLatin1(kindName(kind)), QString::fromWCharArray(title), QFileInfo(exe).fileName())
		                       .arg(d.monitor.right - d.monitor.left).arg(d.monitor.bottom - d.monitor.top)
		                 : "foreground: " + (d.exists ? QString("\"%1\" (%2), %3").arg(QString::fromWCharArray(title), QFileInfo(exe).fileName(), why) : why);
		this->publish(change, monitorsChanged, newMonitors, what);
	}

	void publish(const Machine::Change& c, bool monitorsChanged, const std::set<HMONITOR>& newMonitors, const QString& what) {
		if (!c.changed && !monitorsChanged) return;
		{
			std::lock_guard lock(gMonitorsMutex);
			gFullscreenMonitors = newMonitors;
		}
		auto monitor = this->machine.monitor();
		if (monitor == 0 && !newMonitors.empty()) {
			HMONITOR chosen = *newMonitors.begin();
			for (auto* m: newMonitors) {
				MONITORINFO mi {};
				mi.cbSize = sizeof(mi);
				if (GetMonitorInfoW(m, &mi) && (mi.dwFlags & MONITORINFOF_PRIMARY) != 0) {
					chosen = m;
					break;
				}
			}
			monitor = reinterpret_cast<unsigned long long>(chosen);
		}
		gMonitor = monitor;
		bool paused = this->machine.shortcutsPaused();
		bool wasPaused = gPaused.exchange(paused);
		auto lowered = win::setFullscreenMonitor(static_cast<quintptr>(monitor), static_cast<quintptr>(this->machine.window()));
		if (wasPaused != paused) desktop::HotkeyManager::instance()->setGamePaused(paused);
		perf::suppressionChanged();
		if (auto* app = QCoreApplication::instance()) app->setProperty("_dsGameMode", this->machine.active());
		if (c.entered) qCInfo(logGame).noquote() << "game mode: on -" << what << QString("- %1 bar window(s) lowered, shortcuts paused").arg(lowered);
		else if (c.left) qCInfo(logGame).noquote() << "game mode: off -" << what << "- bars and shortcuts restored";
		else if (c.changed) qCInfo(logGame).noquote() << "game mode: now" << what << QString("- %1 bar window(s) lowered").arg(lowered);
		else if (monitorsChanged) qCDebug(logGame).noquote() << "game mode monitors updated:" << newMonitors.size() << "fullscreen monitor(s)," << lowered << "bar window(s) lowered";
	}

	static inline Watcher* gWatcher = nullptr; // NOLINT
	QString shellDir;
	Machine machine;
	std::set<HMONITOR> lastMonitors;
	QTimer debounce;
	QTimer poll;
	QTimer manifestTimer;
	HWINEVENTHOOK fgHook = nullptr;
	HWINEVENTHOOK locHook = nullptr;
	DWORD locPid = 0;
};

} // namespace

unsigned long long fullscreenMonitor() { return gMonitor.load(); }

bool isMonitorFullscreen(HMONITOR mon) {
	if (mon == nullptr) return false;
	std::lock_guard lock(gMonitorsMutex);
	return gFullscreenMonitors.contains(mon);
}

bool shortcutsPaused() { return gPaused.load(); }

void start(const QString& shellDir) {
	static bool started = false;
	if (started) return;
	started = true;
	new Watcher(shellDir);
}

} // namespace qmlhost::gamemode
