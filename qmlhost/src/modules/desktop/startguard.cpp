#include "startguard.hpp"

#include <qcoreapplication.h>
#include <qfileinfo.h>
#include <qhash.h>
#include <qtimer.h>

#include <windows.h>

#include "common.hpp"
#include "winkeys.hpp"

namespace qmlhost {
bool sessionLockEngaged(); // modules/support/sessionlock.hpp (thread-safe)
} // namespace qmlhost

namespace qmlhost::desktop {

namespace {

StartGuard* gGuard = nullptr; // NOLINT

void CALLBACK foregroundProc(HWINEVENTHOOK, DWORD event, HWND hwnd, LONG idObject, LONG, DWORD, DWORD) {
	if (event != EVENT_SYSTEM_FOREGROUND || idObject != OBJID_WINDOW || !gGuard) return;
	gGuard->onForeground(reinterpret_cast<quintptr>(hwnd));
}

qint64 since(quint64 tick) {
	if (tick == 0) return startguard::kNever;
	return static_cast<qint64>(GetTickCount64() - tick);
}

QString exeOf(HWND hwnd, DWORD* pidOut) {
	DWORD pid = 0;
	GetWindowThreadProcessId(hwnd, &pid);
	if (pidOut) *pidOut = pid;
	if (pid == 0) return {};
	auto* proc = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
	if (!proc) return {};
	wchar_t path[MAX_PATH] {};
	DWORD size = MAX_PATH;
	QString name;
	if (QueryFullProcessImageNameW(proc, 0, path, &size)) name = QFileInfo(QString::fromWCharArray(path, size)).fileName().toLower();
	CloseHandle(proc);
	return name;
}

// Like panelwindow's handoff: join the foreground thread's input, then a lone tagged Alt release.
void takeForeground(HWND h) {
	if (!h || !IsWindow(h) || GetForegroundWindow() == h) return;
	if (SetForegroundWindow(h) && GetForegroundWindow() == h) return;
	HWND fg = GetForegroundWindow();
	DWORD fgThread = fg ? GetWindowThreadProcessId(fg, nullptr) : 0;
	DWORD self = GetCurrentThreadId();
	bool attached = fgThread && fgThread != self && AttachThreadInput(fgThread, self, TRUE);
	BringWindowToTop(h);
	SetForegroundWindow(h);
	if (attached) {
		SetFocus(h);
		AttachThreadInput(fgThread, self, FALSE);
	}
	if (GetForegroundWindow() == h) return;
	INPUT in {};
	in.type = INPUT_KEYBOARD;
	in.ki.wVk = VK_MENU;
	in.ki.dwFlags = KEYEVENTF_KEYUP;
	in.ki.dwExtraInfo = kInjectTag;
	SendInput(1, &in, sizeof(in));
	SetForegroundWindow(h);
}

} // namespace

StartGuard* StartGuard::instance() {
	if (!gGuard) gGuard = new StartGuard(QCoreApplication::instance());
	return gGuard;
}

StartGuard::StartGuard(QObject* parent): QObject(parent) {
	if (QCoreApplication::instance()) onShutdown(this, [this] { this->setActive(false); });
}

void StartGuard::setActive(bool on) {
	on = on && InputHook::allowed();
	if (on && !this->hook) {
		this->hook = SetWinEventHook(EVENT_SYSTEM_FOREGROUND, EVENT_SYSTEM_FOREGROUND, nullptr, foregroundProc, 0, 0, WINEVENT_OUTOFCONTEXT);
		qCInfo(logDesktop) << "start guard: on";
	} else if (!on && this->hook) {
		UnhookWinEvent(static_cast<HWINEVENTHOOK>(this->hook));
		this->hook = nullptr;
		qCInfo(logDesktop) << "start guard: off";
	}
}

void StartGuard::noteTap() {
	this->tapAt = static_cast<qint64>(GetTickCount64());
	this->preTapFg = reinterpret_cast<quintptr>(GetForegroundWindow());
	if (kindOf(this->preTapFg) == startguard::WindowKind::Ours) this->preTapFg = 0;
	this->ourFocus = 0;
	this->ourFocusAt = 0;
	this->reclaims = 0;
}

startguard::WindowKind StartGuard::kindOf(quintptr hwndIn) {
	static QHash<quintptr, startguard::WindowKind> cache; // NOLINT (GUI thread)
	auto* hwnd = reinterpret_cast<HWND>(hwndIn);
	if (!hwnd) return startguard::WindowKind::Other;
	if (auto it = cache.constFind(hwndIn); it != cache.constEnd() && IsWindow(hwnd)) return *it;
	DWORD pid = 0;
	auto exe = exeOf(hwnd, &pid);
	wchar_t cls[128] {};
	GetClassNameW(hwnd, cls, 128);
	auto kind = startguard::classify(exe, QString::fromWCharArray(cls), pid == GetCurrentProcessId());
	if (cache.size() > 512) cache.clear();
	cache.insert(hwndIn, kind);
	return kind;
}

startguard::Input StartGuard::inputFor(quintptr hwnd) const {
	const auto& a = InputHook::activity();
	startguard::Input in;
	in.kind = kindOf(hwnd);
	in.sinceMouse = since(a.mouseDown.load());
	in.sinceHookTap = since(a.tap.load());
	in.sinceHookWinUp = since(a.winUp.load());
	in.locked = qmlhost::sessionLockEngaged();
	auto now = static_cast<qint64>(GetTickCount64());
	if (this->ourFocus && this->reclaims < 3 && now - this->tapAt < 1500 && IsWindowVisible(reinterpret_cast<HWND>(this->ourFocus))) {
		// Nothing the user did since our window got the foreground.
		auto quietSince = [&](quint64 t) { return t == 0 || static_cast<qint64>(t) < this->ourFocusAt; };
		in.keeping = quietSince(a.mouseDown.load()) && quietSince(a.keyDown.load()) && quietSince(a.altDown.load());
	}
	in.isPreTapForeground = hwnd != 0 && hwnd == this->preTapFg;
	return in;
}

bool StartGuard::transientForeground(quintptr hwnd) {
	if (!gGuard || !gGuard->hook) return false;
	return startguard::decide(gGuard->inputFor(hwnd)) != startguard::Action::None;
}

void StartGuard::onForeground(quintptr hwnd) {
	if (!this->hook) return;
	auto kind = kindOf(hwnd);
	auto now = static_cast<qint64>(GetTickCount64());
	if (kind == startguard::WindowKind::Ours) {
		if (this->tapAt && now - this->tapAt < 1500) {
			this->ourFocus = hwnd;
			if (!this->ourFocusAt) this->ourFocusAt = now;
		}
		return;
	}
	auto action = startguard::decide(this->inputFor(hwnd));
	switch (action) {
	case startguard::Action::None: return;
	case startguard::Action::Reclaim:
		qCInfo(logDesktop) << "start guard: foreground handoff to" << (kind == startguard::WindowKind::Start ? "Start" : "another window")
		                   << "right after the shortcut; taking it back";
		this->reclaim();
		return;
	case startguard::Action::Dismiss:
		qCInfo(logDesktop) << "start guard:" << (kind == startguard::WindowKind::Start ? "Start" : "Search") << "opened; closing it";
		this->dismiss(hwnd);
		return;
	case startguard::Action::DismissAndTap:
		qCInfo(logDesktop) << "start guard: Start opened from the keyboard without the hook seeing it (elevated window in front?); "
		                      "closing it and opening the shell instead";
		this->dismiss(hwnd);
		QTimer::singleShot(60, this, [this] {
			this->noteTap();
			if (this->tapHandler) this->tapHandler();
		});
		return;
	}
}

void StartGuard::dismiss(quintptr hwnd) {
	// Escape while Start / Search is really in front; never into another window.
	QTimer::singleShot(0, this, [hwnd] {
		if (reinterpret_cast<quintptr>(GetForegroundWindow()) != hwnd) return;
		INPUT in[2] {};
		for (auto& i: in) {
			i.type = INPUT_KEYBOARD;
			i.ki.wVk = VK_ESCAPE;
			i.ki.dwExtraInfo = kInjectTag;
		}
		in[1].ki.dwFlags = KEYEVENTF_KEYUP;
		SendInput(2, in, sizeof(INPUT));
	});
}

void StartGuard::reclaim() {
	this->reclaims++;
	auto target = this->ourFocus;
	// Start closes itself when it loses the foreground, so taking it back is enough.
	QTimer::singleShot(0, this, [target] { takeForeground(reinterpret_cast<HWND>(target)); });
}

} // namespace qmlhost::desktop
