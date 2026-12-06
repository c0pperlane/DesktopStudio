#include "winkeys.hpp"

#include <cwchar>
#include <mutex>

#include <qcoreapplication.h>
#include <qstringlist.h>

#include <windows.h>

#include "common.hpp"
#include "startguardlogic.hpp"

namespace qmlhost {
bool sessionLockEngaged(); // modules/support/sessionlock.hpp (thread-safe)
} // namespace qmlhost

namespace qmlhost::desktop {

// ---- state machine --------------------------------------------------------------------------

namespace {
bool isWinVk(unsigned vk) { return vk == VK_LWIN || vk == VK_RWIN; }
} // namespace

unsigned WinKeyStateMachine::mods() const {
	unsigned m = 0;
	auto d = [this](unsigned vk) { return this->down[vk]; };
	if (d(VK_LCONTROL) || d(VK_RCONTROL) || d(VK_CONTROL)) m |= KmCtrl;
	if (d(VK_LMENU) || d(VK_RMENU) || d(VK_MENU)) m |= KmAlt;
	if (d(VK_LSHIFT) || d(VK_RSHIFT) || d(VK_SHIFT)) m |= KmShift;
	if (d(VK_LWIN) || d(VK_RWIN)) m |= KmWin;
	return m;
}

bool WinKeyStateMachine::swallowStillHeld(unsigned vk) const {
	auto id = this->swallowed[vk];
	auto m = this->mods();
	if (id == -1) return (m & KmCtrl) != 0;  // Ctrl+Esc
	if (id == -2) return (m & KmWin) != 0;   // Win+L
	for (const auto& c: this->chords)
		if (c.id == id) return (m & c.mods) == c.mods;
	return m != 0;
}

void WinKeyStateMachine::mouseButton() {
	if (!this->winSession) return;
	this->dirty = true;
	this->maskNeeded = true;
}

void WinKeyStateMachine::resync(bool winHeld) {
	this->reset();
	if (winHeld) {
		this->winSession = true;
		this->dirty = true; // its press was not seen: never a tap
		this->maskNeeded = true;
	}
}

void WinKeyStateMachine::reset() {
	this->down.fill(false);
	this->swallowed.fill(0);
	this->winSession = false;
	this->dirty = false;
	this->maskNeeded = false;
	this->pausedMask = false;
}

WinKeyDecision WinKeyStateMachine::feed(unsigned vk, bool isDown, bool ours, bool locked, bool paused) {
	WinKeyDecision d;
	if (ours || vk == 0 || vk >= 256) return d;
	auto wasDown = this->down[vk];
	this->down[vk] = isDown;

	if (locked) {
		// Transparent while the shell lock is engaged; only report releases of what was pressed
		// before it, never swallowing them (the lock's filter passes releases it did not see go
		// down, so a pre-lock key cannot get stuck either way).
		if (this->winSession) {
			this->winSession = false;
			d.holdUp = this->holdEnabled;
		}
		this->dirty = false;
		this->maskNeeded = false;
		if (!isDown && this->swallowed[vk] > 0) d.chordUp = this->swallowed[vk];
		if (!isDown) this->swallowed[vk] = 0;
		return d;
	}

	if (paused) {
		// Game mode: transparent, except the lock chord. A Win press here starts no session, so the
		// release is never a tap; a session from before the pause still reports its hold release.
		if (isWinVk(vk)) {
			if (isDown || this->down[VK_LWIN] || this->down[VK_RWIN]) return d;
			if (this->winSession) {
				this->winSession = false;
				d.holdUp = this->holdEnabled;
			}
			if (this->pausedMask || this->maskNeeded) {
				d.swallow = true;
				d.injectMask = true;
				d.winVk = vk;
			}
			this->pausedMask = false;
			this->dirty = false;
			this->maskNeeded = false;
			return d;
		}
		if (isDown) {
			if (this->swallowed[vk] && !this->swallowStillHeld(vk)) {
				// Its key-up was lost (secure desktop): this is a new press.
				if (this->swallowed[vk] > 0) d.chordUp = this->swallowed[vk];
				this->swallowed[vk] = 0;
			}
			if (this->swallowed[vk]) { // auto-repeat of a key swallowed on its press
				d.swallow = true;
				return d;
			}
			if (vk == 'L' && this->lockChord && this->mods() == KmWin) {
				this->swallowed[vk] = -2;
				d.swallow = true;
				d.lock = true;
				this->pausedMask = true;
			}
			return d;
		}
		if (this->swallowed[vk]) {
			d.swallow = true;
			if (this->swallowed[vk] > 0) d.chordUp = this->swallowed[vk];
			this->swallowed[vk] = 0;
		}
		return d;
	}

	if (isWinVk(vk)) {
		if (isDown) {
			if (this->winSession) return d; // auto-repeat or the other Win key
			this->winSession = true;
			this->dirty = (this->mods() & ~unsigned(KmWin)) != 0; // Ctrl/Alt/Shift already held
			this->maskNeeded = false;
			d.holdDown = this->holdEnabled;
			return d;
		}
		if (!this->winSession || this->down[VK_LWIN] || this->down[VK_RWIN]) return d;
		this->winSession = false;
		d.holdUp = this->holdEnabled;
		auto clean = !this->dirty && (this->mods() & ~unsigned(KmWin)) == 0;
		if (this->tapEnabled && clean) d.tap = true;
		if (d.tap || this->maskNeeded) {
			d.swallow = true;
			d.injectMask = true;
			d.winVk = vk;
		}
		this->maskNeeded = false;
		return d;
	}

	if (isDown) {
		if (this->swallowed[vk] && !this->swallowStillHeld(vk)) {
			// Its key-up was lost (secure desktop, e.g. Win+L locked Windows): a new press.
			if (this->swallowed[vk] > 0) d.chordUp = this->swallowed[vk];
			this->swallowed[vk] = 0;
		}
		if (this->swallowed[vk]) { // auto-repeat of a hooked chord
			d.swallow = true;
			return d;
		}
		auto m = this->mods();
		// Ctrl+Esc opens Start: the shell's tap instead (Ctrl+Shift+Esc stays Task Manager's).
		if (vk == VK_ESCAPE && this->ctrlEscTap && !this->winSession && m == KmCtrl) {
			this->swallowed[vk] = -1;
			d.swallow = true;
			d.tap = true;
			return d;
		}
		// Win+L: Windows ignores it while DisableLockWorkstation is set; the shell's lock instead.
		if (vk == 'L' && this->lockChord && this->winSession && m == KmWin) {
			this->swallowed[vk] = -2;
			d.swallow = true;
			d.lock = true;
			this->dirty = true;
			this->maskNeeded = true;
			return d;
		}
		for (const auto& c: this->chords) {
			if (c.vk != vk || c.mods != m) continue;
			this->swallowed[vk] = c.id;
			d.swallow = true;
			d.chordDown = c.id;
			if (this->winSession) {
				this->dirty = true;
				this->maskNeeded = true;
			}
			return d;
		}
		if (this->winSession) this->dirty = true;
		(void) wasDown;
		return d;
	}

	if (this->swallowed[vk]) {
		d.swallow = true;
		if (this->swallowed[vk] > 0) d.chordUp = this->swallowed[vk];
		this->swallowed[vk] = 0;
	}
	return d;
}

// ---- hook thread ----------------------------------------------------------------------------

namespace {

enum : UINT { ApplyConfig = WM_APP + 1 };

struct Pending {
	std::mutex lock;
	HWND keyWindow = nullptr;
	HWND mouseWindow = nullptr;
	bool tap = false;
	bool hold = false;
	bool lockChord = false;
	QList<HookChord> chords;
	bool keyboard = false;
	bool mouse = false;
} gPending; // NOLINT

bool gForbidden = false; // NOLINT
std::atomic<bool> gGamePaused {false}; // NOLINT: game mode (read on the hook thread)

// Hook-thread state (only touched on the hook thread).
HHOOK gKbHook = nullptr;            // NOLINT
HHOOK gMouseHook = nullptr;         // NOLINT
HWND gKeyWindow = nullptr;          // NOLINT
HWND gMouseWindow = nullptr;        // NOLINT
WinKeyStateMachine gMachine;        // NOLINT
bool gHoldReport = false;           // NOLINT: Win:hold bound (a dropped Win reports its release)
bool gMouseWanted = false;          // NOLINT: focus grab wants presses posted
std::atomic<DWORD> gLastHookTick {0}; // NOLINT: GetTickCount of the newest event either hook saw
DWORD gLastReinstall = 0;           // NOLINT
UINT_PTR gHealthTimer = 0;          // NOLINT
InputHook::Activity gActivity;      // NOLINT

bool physicallyDown(unsigned vk) { return (GetAsyncKeyState(static_cast<int>(vk)) & 0x8000) != 0; }

std::atomic<int> gStaleLogs {0}; // NOLINT: INFO lines about lost key-ups (first few only)

void logStale(const WinKeyStateMachine::Reconciled& rc, const char* when) {
	if (gStaleLogs.fetch_add(1) >= 8) return;
	QStringList mods;
	if (rc.clearedMods & KmWin) mods << "Win";
	if (rc.clearedMods & KmCtrl) mods << "Ctrl";
	if (rc.clearedMods & KmAlt) mods << "Alt";
	if (rc.clearedMods & KmShift) mods << "Shift";
	qCInfo(logDesktop).noquote() << "input hook: key-up of" << mods.join('+') << "was never seen (secure desktop?); cleared at" << when
	                             << (rc.winSessionEnded ? "(Win session ended: no tap, no mask)" : "");
}

void sendMask(unsigned winVk) {
	INPUT in[3] {};
	for (auto& i: in) {
		i.type = INPUT_KEYBOARD;
		i.ki.dwExtraInfo = kInjectTag;
	}
	in[0].ki.wVk = static_cast<WORD>(kMaskVk);
	in[1].ki.wVk = static_cast<WORD>(kMaskVk);
	in[1].ki.dwFlags = KEYEVENTF_KEYUP;
	in[2].ki.wVk = static_cast<WORD>(winVk);
	in[2].ki.dwFlags = KEYEVENTF_KEYUP | KEYEVENTF_EXTENDEDKEY;
	SendInput(3, in, sizeof(INPUT));
}

LRESULT CALLBACK keyboardProc(int code, WPARAM wp, LPARAM lp) {
	if (code == HC_ACTION) {
		const auto* k = reinterpret_cast<const KBDLLHOOKSTRUCT*>(lp);
		bool isDown = wp == WM_KEYDOWN || wp == WM_SYSKEYDOWN;
		bool ours = (k->flags & LLKHF_INJECTED) && k->dwExtraInfo == kInjectTag;
		// While the shell lock is engaged the lock's own hook decides (it may be installed before
		// or after this one; LL hooks run newest first), so this one never swallows or fires.
		gLastHookTick = GetTickCount();
		// A modifier whose key-up never reached us (Win+L / Ctrl+Alt+Del / UAC switch to the
		// secure desktop, which hooks do not see) would stay "held" and turn the next N into
		// Win+N: cross-check with the physical state first (it still shows the state before this
		// event, so the event's own key is skipped).
		WinKeyStateMachine::Reconciled rc;
		if (!ours) rc = gMachine.reconcile(physicallyDown, k->vkCode);
		if (rc.clearedMods) logStale(rc, "a key event");
		if (rc.holdUp && gKeyWindow) PostMessageW(gKeyWindow, InputHook::KeyMessage, InputHook::KindHoldUp, 0);
		auto d = gMachine.feed(k->vkCode, isDown, ours, qmlhost::sessionLockEngaged(), gGamePaused.load());
		if (!ours) {
			auto now = GetTickCount64();
			auto vk = k->vkCode;
			if (!isDown && (vk == VK_LWIN || vk == VK_RWIN)) gActivity.winUp = now;
			else if (isDown && (vk == VK_LMENU || vk == VK_RMENU || vk == VK_MENU)) gActivity.altDown = now;
			else if (isDown && vk != VK_LWIN && vk != VK_RWIN) gActivity.keyDown = now;
			if (d.tap) gActivity.tap = now;
		}
		auto notify = [](unsigned kind, int id) {
			if (gKeyWindow) PostMessageW(gKeyWindow, InputHook::KeyMessage, kind, id);
		};
		if (d.holdDown) notify(InputHook::KindHoldDown, 0);
		if (d.chordDown) notify(InputHook::KindChordDown, d.chordDown);
		if (d.chordUp) notify(InputHook::KindChordUp, d.chordUp);
		if (d.injectMask) sendMask(d.winVk);
		if (d.holdUp) notify(InputHook::KindHoldUp, 0);
		if (d.tap) notify(InputHook::KindTap, 0);
		if (d.lock) notify(InputHook::KindLock, 0);
		if (d.swallow) return 1;
	}
	return CallNextHookEx(nullptr, code, wp, lp);
}

LRESULT CALLBACK mouseProc(int code, WPARAM wp, LPARAM lp) {
	if (code == HC_ACTION) {
		gLastHookTick = GetTickCount();
		if (wp == WM_LBUTTONDOWN || wp == WM_RBUTTONDOWN || wp == WM_MBUTTONDOWN || wp == WM_XBUTTONDOWN) {
			const auto* m = reinterpret_cast<const MSLLHOOKSTRUCT*>(lp);
			gActivity.mouseDown = GetTickCount64();
			gMachine.mouseButton(); // same thread as the keyboard hook
			if (gMouseWanted && gMouseWindow)
				PostMessageW(gMouseWindow, InputHook::MouseMessage, wp, MAKELPARAM(static_cast<short>(m->pt.x), static_cast<short>(m->pt.y)));
		}
	}
	return CallNextHookEx(nullptr, code, wp, lp);
}

bool foregroundElevated() {
	HWND fg = GetForegroundWindow();
	if (!fg) return false;
	DWORD pid = 0;
	GetWindowThreadProcessId(fg, &pid);
	if (pid == 0 || pid == GetCurrentProcessId()) return false;
	HANDLE proc = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
	if (!proc) return true; // cannot even look: treat as elevated (hooks may not see its input)
	HANDLE token = nullptr;
	bool elevated = true;
	if (OpenProcessToken(proc, TOKEN_QUERY, &token)) {
		BYTE buf[64] {};
		DWORD len = 0;
		if (GetTokenInformation(token, TokenIntegrityLevel, buf, sizeof(buf), &len)) {
			auto* label = reinterpret_cast<TOKEN_MANDATORY_LABEL*>(buf);
			auto rid = *GetSidSubAuthority(label->Label.Sid, *GetSidSubAuthorityCount(label->Label.Sid) - 1);
			elevated = rid > SECURITY_MANDATORY_MEDIUM_RID;
		}
		CloseHandle(token);
	}
	CloseHandle(proc);
	return elevated;
}

bool otherInputDesktop() {
	HDESK d = OpenInputDesktop(0, FALSE, DESKTOP_READOBJECTS);
	if (!d) return true; // the secure desktop (UAC, Ctrl+Alt+Del) is not ours to open
	wchar_t name[64] {};
	DWORD len = 0;
	bool other = !GetUserObjectInformationW(d, UOI_NAME, name, sizeof(name), &len) || _wcsicmp(name, L"Default") != 0;
	CloseDesktop(d);
	return other;
}

void installHooks(bool keyboard, bool mouse);

// Hook thread, every second while the keyboard hook is installed.
void healthCheck() {
	if (!gKbHook) return;
	auto now = GetTickCount();
	bool other = otherInputDesktop();
	static bool wasOther = false; // NOLINT: hook thread only
	if (other != wasOther) {
		// Lock screen / UAC / Ctrl+Alt+Del came or went: key-ups typed there never reached us.
		wasOther = other;
		bool win = physicallyDown(VK_LWIN) || physicallyDown(VK_RWIN);
		bool hadWin = gMachine.winSessionActive();
		gMachine.resync(!other && win);
		if (hadWin && gHoldReport && gKeyWindow) PostMessageW(gKeyWindow, InputHook::KeyMessage, InputHook::KindHoldUp, 0);
		qCInfo(logDesktop) << "input hook: input desktop" << (other ? "left (lock screen, UAC or Ctrl+Alt+Del)" : "is back")
		                   << "- key state reset" << (hadWin ? "(a held Win was dropped)" : "");
	} else if (!other && now - gLastHookTick.load() > 250) {
		// Timeout path: nothing in flight, compare what we think is held with the keyboard.
		auto rc = gMachine.reconcile(physicallyDown);
		if (rc.clearedMods) logStale(rc, "the 1 s check");
		if (rc.holdUp && gKeyWindow) PostMessageW(gKeyWindow, InputHook::KeyMessage, InputHook::KindHoldUp, 0);
	}
	LASTINPUTINFO lii {sizeof(lii)};
	if (!GetLastInputInfo(&lii)) return;
	if (!startguard::hookLooksDead(lii.dwTime, gLastHookTick.load(), now, foregroundElevated(), other)) return;
	if (gLastReinstall && now - gLastReinstall < 3000) return;
	gLastReinstall = now;
	gActivity.reinstalls++;
	qCWarning(logDesktop) << "input hook: input reached Windows but not the hooks (removed after a timeout?); reinstalling";
	if (gKbHook) UnhookWindowsHookEx(gKbHook);
	if (gMouseHook) UnhookWindowsHookEx(gMouseHook);
	gKbHook = gMouseHook = nullptr;
	gMachine.resync((GetAsyncKeyState(VK_LWIN) | GetAsyncKeyState(VK_RWIN)) & 0x8000);
	installHooks(true, true);
}

void installHooks(bool keyboard, bool mouse) {
	auto* module = GetModuleHandleW(nullptr);
	if (keyboard && !gKbHook) {
		gKbHook = SetWindowsHookExW(WH_KEYBOARD_LL, keyboardProc, module, 0);
		gLastHookTick = GetTickCount();
	} else if (!keyboard && gKbHook) {
		UnhookWindowsHookEx(gKbHook);
		gKbHook = nullptr;
	}
	if (mouse && !gMouseHook) gMouseHook = SetWindowsHookExW(WH_MOUSE_LL, mouseProc, module, 0);
	else if (!mouse && gMouseHook) {
		UnhookWindowsHookEx(gMouseHook);
		gMouseHook = nullptr;
	}
	if (gKbHook && !gHealthTimer) gHealthTimer = SetTimer(nullptr, 0, 1000, nullptr);
	else if (!gKbHook && gHealthTimer) {
		KillTimer(nullptr, gHealthTimer);
		gHealthTimer = 0;
	}
}

void applyConfig() {
	bool keyboard = false;
	bool mouse = false;
	{
		std::lock_guard guard(gPending.lock);
		gKeyWindow = gPending.keyWindow;
		gMouseWindow = gPending.mouseWindow;
		gMachine.tapEnabled = gPending.tap;
		gMachine.ctrlEscTap = gPending.tap;
		gMachine.holdEnabled = gPending.hold;
		gHoldReport = gPending.hold;
		gMachine.lockChord = gPending.lockChord;
		gMachine.chords = gPending.chords;
		keyboard = gPending.keyboard;
		mouse = gPending.mouse;
	}
	gMouseWanted = mouse;
	if (keyboard && !gKbHook) gMachine.reset();
	// The mouse hook also runs with the keyboard hook: Win+click, and the health check.
	installHooks(keyboard, mouse || keyboard);
}

struct ThreadStart {
	HANDLE ready = nullptr;
};

DWORD WINAPI hookThread(void* raw) {
	MSG msg;
	PeekMessageW(&msg, nullptr, WM_USER, WM_USER, PM_NOREMOVE); // create the queue
	SetEvent(static_cast<ThreadStart*>(raw)->ready);
	SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_TIME_CRITICAL);
	while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
		if (msg.hwnd == nullptr && msg.message == ApplyConfig) {
			applyConfig();
			continue;
		}
		if (msg.hwnd == nullptr && msg.message == WM_TIMER && msg.wParam == gHealthTimer) {
			healthCheck();
			continue;
		}
		DispatchMessageW(&msg);
	}
	if (gKbHook) UnhookWindowsHookEx(gKbHook);
	if (gMouseHook) UnhookWindowsHookEx(gMouseHook);
	gKbHook = gMouseHook = nullptr;
	return 0;
}

} // namespace

InputHook::Activity& InputHook::activity() { return gActivity; }

InputHook& InputHook::instance() {
	static InputHook hook; // NOLINT
	return hook;
}

bool InputHook::allowed() {
	if (gForbidden || renderMode()) return false;
	return qEnvironmentVariable("QMLHOST_NO_INPUT_HOOK") != "1";
}

void InputHook::setGamePaused(bool paused) { gGamePaused = paused; }
bool InputHook::gamePaused() { return gGamePaused.load(); }

void InputHook::forbid() {
	gForbidden = true;
	instance().setKeyboard(0, false, false, {});
	instance().setMouse(0, false);
}

bool InputHook::ensureThread() {
	if (this->threadId) return true;
	ThreadStart start;
	start.ready = CreateEventW(nullptr, TRUE, FALSE, nullptr);
	DWORD tid = 0;
	HANDLE thread = CreateThread(nullptr, 0, hookThread, &start, 0, &tid);
	if (thread) {
		WaitForSingleObject(start.ready, 3000);
		CloseHandle(thread); // runs until WM_QUIT
		this->threadId = tid;
	}
	CloseHandle(start.ready);
	if (this->threadId && QCoreApplication::instance()) {
		onShutdown(QCoreApplication::instance(), [] { InputHook::instance().shutdown(); });
	}
	return this->threadId != 0;
}

void InputHook::post() {
	auto want = this->kbWanted || this->mouseOn;
	if (!this->threadId && !want) return;
	if (!this->ensureThread()) return;
	PostThreadMessageW(this->threadId, ApplyConfig, 0, 0);
}

void InputHook::setKeyboard(quintptr notifyWindow, bool tap, bool hold, const QList<HookChord>& chords, bool lockChord) {
	auto want = !gForbidden && InputHook::allowed() && (tap || hold || lockChord || !chords.isEmpty());
	{
		std::lock_guard guard(gPending.lock);
		gPending.keyWindow = reinterpret_cast<HWND>(notifyWindow);
		gPending.tap = tap;
		gPending.hold = hold;
		gPending.lockChord = lockChord;
		gPending.chords = chords;
		gPending.keyboard = want;
	}
	if (want != this->kbWanted)
		qCInfo(logDesktop).noquote() << (want ? "input hook: keyboard hook on" : "input hook: keyboard hook off")
		                             << QString("(tap %1, hold %2, Win+L lock %3, %4 chord(s))").arg(tap).arg(hold).arg(lockChord).arg(chords.size());
	this->kbWanted = want;
	this->post();
}

void InputHook::setMouse(quintptr notifyWindow, bool on) {
	auto want = !gForbidden && InputHook::allowed() && on;
	{
		std::lock_guard guard(gPending.lock);
		gPending.mouseWindow = reinterpret_cast<HWND>(notifyWindow);
		gPending.mouse = want;
	}
	this->mouseOn = want;
	this->post();
}

void InputHook::shutdown() {
	if (this->threadId) PostThreadMessageW(this->threadId, WM_QUIT, 0, 0);
	this->threadId = 0;
	this->kbWanted = false;
	this->mouseOn = false;
}

} // namespace qmlhost::desktop
