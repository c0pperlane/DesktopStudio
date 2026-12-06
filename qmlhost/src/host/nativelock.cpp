#include "nativelock.hpp"

#include <atomic>
#include <memory>

#include <qcoreapplication.h>
#include <qdatetime.h>
#include <qdir.h>
#include <qfile.h>
#include <qfileinfo.h>
#include <qjsondocument.h>
#include <qloggingcategory.h>
#include <qthreadpool.h>
#include <qtimer.h>

#include <windows.h>
// windows.h first
#include <wtsapi32.h>

#include "commands/commands.hpp"
#include "modules/desktop/hotkeys.hpp"
#include "modules/support/sessionlock.hpp"
#include "modules/support/stubhost.hpp"
#include "win/locksettings.hpp"

Q_LOGGING_CATEGORY(logNativeLock, "qmlhost.nativelock", QtInfoMsg);

namespace qmlhost::nativelock {

namespace ls = locksettings;

bool takeoverWanted(const QJsonObject& manifest) {
	if (parseLockMode(manifest, nullptr) != "shell") return false;
	auto v = manifest.value("lockTakeover");
	return v.isUndefined() || v.isNull() || v.toBool(true);
}

bool locksOn(Event e, bool modernStandby) {
	switch (e) {
	case Event::WinL:
	case Event::Suspend:
	case Event::ConsoleConnect:
	case Event::ConsoleDisconnect:
	case Event::RemoteConnect:
	case Event::RemoteDisconnect: return true;
	case Event::DisplayOff: return modernStandby;
	// Windows locked anyway (policy, fast user switching): its own sign-in is the lock; showing
	// the shell's lock on top as well would ask twice.
	case Event::SessionLock:
	case Event::SessionUnlock:
	case Event::Resume:
	case Event::DisplayOn: return false;
	}
	return false;
}

QStringList policyWarnings() {
	QStringList out;
	ls::Value v;
	if (ls::readRegistry(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Policies\\System", L"InactivityTimeoutSecs", v) && v.exists && v.dw > 0)
		out << QString("machine policy \"Interactive logon: Machine inactivity limit\" (%1 s) locks Windows after idle; Windows' lock screen will still appear then").arg(v.dw);
	for (auto root: {HKEY_CURRENT_USER, HKEY_LOCAL_MACHINE}) {
		if (ls::readRegistry(root, L"Software\\Policies\\Microsoft\\Windows\\Control Panel\\Desktop", L"ScreenSaverIsSecure", v) && v.exists
		    && v.sz != L"0")
			out << "policy \"Password protect the screen saver\" is set; a screen saver will still lock Windows";
	}
	for (const auto* name: {L"ACSettingIndex", L"DCSettingIndex"}) {
		if (ls::readRegistry(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Policies\\Microsoft\\Power\\PowerSettings\\0e796bdb-100d-47d6-a2d5-f7d2daa51f51", name, v)
		    && v.exists && v.dw != 0)
			out << QString("policy \"Require a password when a computer wakes\" (%1) is set; Windows will still lock on wake").arg(QString::fromWCharArray(name));
	}
	return out;
}

bool allowedHere() {
	return !stubConfig().renderMode && !commands::dryRun() && qEnvironmentVariableIntValue("QMLHOST_NO_POWER") != 1
	    && qEnvironmentVariableIntValue("QMLHOST_NO_LOCK_TAKEOVER") != 1;
}

namespace {

std::atomic<int> gPending {0}; // NOLINT: lock requests in flight
bool gWindowsLocked = false;    // NOLINT: GUI thread; between WTS_SESSION_LOCK and _UNLOCK
quint64 gLastWinL = 0;          // NOLINT: GetTickCount64 of the last Win+L the hook took
bool gWinLIneffective = false;  // NOLINT: Windows locked on Win+L despite DisableLockWorkstation
bool gTakeoverActive = false;   // NOLINT: GUI thread; the shell locks on sleep / console events

void requestLock(const char* why) {
	if (sessionLockEngaged() || gPending.load() > 0) return;
	if (gWindowsLocked) {
		// Windows' own sign-in is up: a shell lock behind it would only ask a second time.
		qCInfo(logNativeLock) << "not showing the shell's lock (" << why << "): Windows' own lock screen is up";
		return;
	}
	if (qstrcmp(why, "Win+L") == 0) gLastWinL = GetTickCount64();
	gPending++;
	qCInfo(logNativeLock) << "showing the shell's lock:" << why;
	QThreadPool::globalInstance()->start([] {
		auto r = commands::run("loginctl", {"lock-session"}, {}, true);
		if (r.code != 0) qCWarning(logNativeLock).noquote() << "the shell's lock could not be shown:" << QString::fromUtf8(r.err).trimmed();
		gPending--;
	});
}

// Suspend / display callbacks run on a system thread: ask for the lock, then wait a little so the
// lock is on screen before the machine sleeps (Windows gives PBT_APMSUSPEND about 2 s).
void lockAndWait(const char* why) {
	if (sessionLockEngaged()) return;
	if (auto* app = QCoreApplication::instance()) QMetaObject::invokeMethod(app, [why] { requestLock(why); }, Qt::QueuedConnection);
	for (int i = 0; i < 30 && !sessionLockEngaged(); i++) Sleep(50);
	if (sessionLockEngaged()) Sleep(250); // first frame
}

bool gModernStandby = false; // NOLINT

ULONG CALLBACK suspendCallback(PVOID, ULONG type, PVOID) {
	if (type == PBT_APMSUSPEND && locksOn(Event::Suspend, gModernStandby)) lockAndWait("going to sleep");
	return 0;
}

// {6FE69556-704A-47A0-8F24-C28D936FDA47} GUID_CONSOLE_DISPLAY_STATE
constexpr GUID kConsoleDisplayState = {0x6fe69556, 0x704a, 0x47a0, {0x8f, 0x24, 0xc2, 0x8d, 0x93, 0x6f, 0xda, 0x47}};

ULONG CALLBACK displayCallback(PVOID, ULONG type, PVOID setting) {
	if (type != PBT_POWERSETTINGCHANGE || !setting) return 0;
	const auto* s = static_cast<const POWERBROADCAST_SETTING*>(setting);
	if (s->DataLength >= sizeof(DWORD) && *reinterpret_cast<const DWORD*>(s->Data) == 0 && locksOn(Event::DisplayOff, gModernStandby))
		lockAndWait("display off (Modern Standby)");
	return 0;
}

// Windows locked on its own while the shell's lock is up or on its way: end the shell's lock (it
// may still be engaging, so retry for a few seconds).
void endShellLockSoon() {
	auto* app = QCoreApplication::instance();
	if (!app) return;
	auto* timer = new QTimer(app);
	auto tries = std::make_shared<int>(0);
	timer->setInterval(200);
	QObject::connect(timer, &QTimer::timeout, timer, [timer, tries] {
		if (sessionLockEngaged()) {
			requestSessionUnlock("Windows locked the session itself");
			timer->deleteLater();
			return;
		}
		if (++*tries >= 25 && gPending.load() == 0) timer->deleteLater();
	});
	timer->start();
	if (sessionLockEngaged()) requestSessionUnlock("Windows locked the session itself");
}

LRESULT CALLBACK sessionProc(HWND w, UINT m, WPARAM wp, LPARAM lp) {
	if (m == WM_WTSSESSION_CHANGE) {
		Event e = Event::SessionUnlock;
		const char* why = "";
		switch (wp) {
		case WTS_CONSOLE_CONNECT: e = Event::ConsoleConnect; why = "console reconnected"; break;
		case WTS_CONSOLE_DISCONNECT: e = Event::ConsoleDisconnect; why = "console disconnected (user switch)"; break;
		case WTS_REMOTE_CONNECT: e = Event::RemoteConnect; why = "remote session connected"; break;
		case WTS_REMOTE_DISCONNECT: e = Event::RemoteDisconnect; why = "remote session disconnected"; break;
		case WTS_SESSION_LOCK: {
			gWindowsLocked = true;
			e = Event::SessionLock;
			auto sinceWinL = gLastWinL ? GetTickCount64() - gLastWinL : ~0ULL;
			bool shellUp = sessionLockEngaged() || gPending.load() > 0;
			qCInfo(logNativeLock).noquote() << "Windows locked the session anyway (policy, user switch or another app); its own sign-in applies"
			                                << (shellUp ? "- the shell's lock is ended (no second lock after Windows' sign-in)" : "");
			if (sinceWinL < 3000 && !gWinLIneffective) {
				// The hook took Win+L, yet Windows locked too: DisableLockWorkstation is not in
				// effect for Win+L (it was written after sign-in and Windows did not re-read it).
				gWinLIneffective = true;
				desktop::HotkeyManager::instance()->setLockChord({});
				qCWarning(logNativeLock).noquote()
				    << QString("Win+L locked Windows %1 ms after the hook took it although DisableLockWorkstation=1: Windows does not honour it "
				               "in this sign-in. Win+L is Windows' lock again until QmlHost restarts (the shell's lock is not shown on top).")
				           .arg(sinceWinL);
			}
			if (shellUp) endShellLockSoon();
			break;
		}
		case WTS_SESSION_UNLOCK:
			gWindowsLocked = false;
			if (sessionLockEngaged()) endShellLockSoon(); // engaged while Windows was locked
			break;
		default: break;
		}
		if (gTakeoverActive && locksOn(e, gModernStandby)) requestLock(why);
		return 0;
	}
	return DefWindowProcW(w, m, wp, lp);
}

class Controller: public QObject {
public:
	explicit Controller(QString shellDir): shellDir(std::move(shellDir)) {
		this->statePath = ls::defaultStatePath();
		this->backend = ls::defaultBackend();
		auto stale = ls::restoreStale(*this->backend, this->statePath);
		this->log("crash recovery", stale);
		this->poll.setInterval(3000);
		QObject::connect(&this->poll, &QTimer::timeout, this, &Controller::follow);
		this->poll.start();
		QObject::connect(QCoreApplication::instance(), &QCoreApplication::aboutToQuit, this, [this] { this->deactivate("host exiting"); });
		// Session notifications also without the takeover: a Windows lock ends the shell's lock
		// (no second lock after Windows' own sign-in).
		this->ensureSessionWindow();
		this->follow();
	}

private:
	void log(const char* what, const ls::Report& r) {
		for (const auto& l: r.lines) qCInfo(logNativeLock).noquote() << what << ":" << QString::fromStdWString(l);
	}

	bool wanted() const {
		QFile f(this->shellDir + "/shell.json");
		if (!f.open(QFile::ReadOnly)) return this->active; // unreadable: keep the current state
		return takeoverWanted(QJsonDocument::fromJson(f.readAll()).object());
	}

	void follow() {
		auto want = this->wanted();
		if (want && !this->active) this->activate();
		else if (!want && this->active) this->deactivate("turned off in shell.json");
	}

	void activate() {
		std::vector<ls::Knob> knobs(std::begin(ls::kAllKnobs), std::end(ls::kAllKnobs));
		auto r = ls::apply(*this->backend, this->statePath, GetCurrentProcessId(), ls::currentProcessCreated(), knobs);
		this->log("takeover", r);
		if (r.busy) return; // another host owns it; try again at the next poll
		this->active = true;
		gTakeoverActive = true;
		qCInfo(logNativeLock) << "Windows' own lock is off while the shell runs:" << r.applied << "setting(s) changed;"
		                      << "state file" << QDir::toNativeSeparators(QString::fromStdWString(this->statePath));
		for (const auto& w: policyWarnings()) qCWarning(logNativeLock).noquote() << w;
		if (r.applied > 0) this->startGuardian();
		gModernStandby = this->backend->modernStandby();

		// Win+L: only when Windows itself ignores it (otherwise Windows locks first).
		ls::Value dlw;
		bool winLFree = (this->backend->read(ls::Knob::DisableLockWorkstation, {}, dlw) && dlw.exists && dlw.dw == 1)
		             || (ls::readRegistry(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Policies\\System", L"DisableLockWorkstation", dlw)
		                 && dlw.exists && dlw.dw == 1);
		if (winLFree && gWinLIneffective) qCWarning(logNativeLock) << "Win+L stays Windows' lock (Windows locked on it earlier in this sign-in)";
		else if (winLFree) desktop::HotkeyManager::instance()->setLockChord([] { requestLock("Win+L"); });
		else qCWarning(logNativeLock) << "Win+L stays Windows' lock (DisableLockWorkstation could not be set)";

		this->registerNotifications();
	}

	void deactivate(const char* why) {
		if (!this->active) return;
		this->active = false;
		gTakeoverActive = false;
		desktop::HotkeyManager::instance()->setLockChord({});
		this->unregisterNotifications();
		auto r = ls::restoreOwnedBy(*this->backend, this->statePath, GetCurrentProcessId());
		this->log("restore", r);
		qCInfo(logNativeLock) << "Windows' own lock restored (" << why << "):" << r.restored << "restored," << r.kept << "kept (changed meanwhile),"
		                      << r.failed << "failed";
	}

	void ensureSessionWindow() {
		if (!this->sessionWindow) {
			WNDCLASSW wc {};
			wc.lpfnWndProc = sessionProc;
			wc.hInstance = GetModuleHandleW(nullptr);
			wc.lpszClassName = L"DesktopStudio.QmlHost.NativeLock";
			RegisterClassW(&wc);
			// A real (never shown) top-level window: session notifications go to it.
			this->sessionWindow = CreateWindowExW(WS_EX_TOOLWINDOW, wc.lpszClassName, L"", WS_POPUP, 0, 0, 0, 0, nullptr, nullptr, wc.hInstance, nullptr);
			if (this->sessionWindow) WTSRegisterSessionNotification(this->sessionWindow, NOTIFY_FOR_THIS_SESSION);
		}
	}

	void registerNotifications() {
		this->ensureSessionWindow();
		if (!this->suspendHandle) {
			static DEVICE_NOTIFY_SUBSCRIBE_PARAMETERS params {suspendCallback, nullptr};
			this->suspendHandle = RegisterSuspendResumeNotification(&params, DEVICE_NOTIFY_CALLBACK);
		}
		if (!this->displayHandle && gModernStandby) {
			static DEVICE_NOTIFY_SUBSCRIBE_PARAMETERS params {displayCallback, nullptr};
			HPOWERNOTIFY h = nullptr;
			if (PowerSettingRegisterNotification(&kConsoleDisplayState, DEVICE_NOTIFY_CALLBACK, &params, &h) == ERROR_SUCCESS) this->displayHandle = h;
		}
	}

	void unregisterNotifications() {
		// The session window stays (see ensureSessionWindow).
		if (this->suspendHandle) {
			UnregisterSuspendResumeNotification(this->suspendHandle);
			this->suspendHandle = nullptr;
		}
		if (this->displayHandle) {
			PowerSettingUnregisterNotification(this->displayHandle);
			this->displayHandle = nullptr;
		}
	}

	// QmlHost.exe --lock-guardian <pid>: outlives a TerminateProcess of the launcher and the core
	// (it is not in their kill-on-close job) and restores the settings when this process ends.
	void startGuardian() {
		if (this->guardianStarted) return;
		auto dir = QCoreApplication::applicationDirPath();
		auto exe = QFileInfo(dir + "/../QmlHost.exe").isFile() ? dir + "/../QmlHost.exe" : dir + "/QmlHost.exe";
		if (!QFileInfo(exe).isFile()) {
			qCWarning(logNativeLock) << "no QmlHost.exe for the crash guardian; a crash is repaired at the next start";
			return;
		}
		auto path = QDir::toNativeSeparators(QFileInfo(exe).absoluteFilePath()).toStdWString();
		auto cmd = L"\"" + path + L"\" --lock-guardian " + std::to_wstring(GetCurrentProcessId());
		STARTUPINFOW si {};
		si.cb = sizeof(si);
		PROCESS_INFORMATION pi {};
		DWORD flags = CREATE_NO_WINDOW | CREATE_BREAKAWAY_FROM_JOB | CREATE_UNICODE_ENVIRONMENT;
		BOOL ok = CreateProcessW(path.c_str(), cmd.data(), nullptr, nullptr, FALSE, flags, nullptr, nullptr, &si, &pi);
		if (!ok) {
			flags &= ~static_cast<DWORD>(CREATE_BREAKAWAY_FROM_JOB);
			ok = CreateProcessW(path.c_str(), cmd.data(), nullptr, nullptr, FALSE, flags, nullptr, nullptr, &si, &pi);
		}
		if (!ok) {
			qCWarning(logNativeLock) << "crash guardian could not start (error" << GetLastError() << ")";
			return;
		}
		CloseHandle(pi.hThread);
		CloseHandle(pi.hProcess);
		this->guardianStarted = true;
		qCInfo(logNativeLock) << "crash guardian started, pid" << pi.dwProcessId;
	}

	QString shellDir;
	std::wstring statePath;
	ls::Backend* backend = nullptr;
	QTimer poll;
	bool active = false;
	bool guardianStarted = false;
	HWND sessionWindow = nullptr;
	HPOWERNOTIFY suspendHandle = nullptr;
	HPOWERNOTIFY displayHandle = nullptr;
};

} // namespace

void start(const QString& shellDir) {
	if (!allowedHere() || shellDir.isEmpty()) return;
	if (ls::defaultStatePath().empty()) return;
	new Controller(shellDir); // lives until exit (child of nothing; aboutToQuit restores)
}

} // namespace qmlhost::nativelock
