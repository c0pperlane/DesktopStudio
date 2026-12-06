#pragma once
// Low-level input hooks for GlobalShortcut (Win-key tap, Win+chords Explorer already owns) and
// HyprlandFocusGrab (button presses anywhere on screen).
//
// WinKeyStateMachine is the pure decision logic of the keyboard hook (self-tested with synthetic
// events). InputHook owns one dedicated thread with a message loop that installs WH_KEYBOARD_LL /
// WH_MOUSE_LL only while something needs them. The callbacks never block: they run the state
// machine and PostMessage the result to a GUI-thread window (HotkeyManager's message window).
//
// Win tap ("Win" chord, caelestia's SUPER + SUPER_L release bind): Win down passes through, so every
// Windows chord (Win+L, Win+D, ...) keeps working. A clean release (no other key, no other modifier
// held) is swallowed and replaced by an injected mask key (VK 0xE8, unassigned) down/up followed by
// the Win up, so Windows does not see a lone Win press and the Start menu stays closed; then the tap
// fires. A Win+chord swallowed by the hook gets the same mask on the Win release.
// "Win:hold" fires press on Win down and release on Win up and is transparent (end_4's
// workspaceNumber). Our own injected events carry dwExtraInfo = kInjectTag and are ignored.
//
// Hardening (the Start menu must never open or flash while the shell binds the Win tap):
//   - Ctrl+Esc (Windows' other Start shortcut) is swallowed and fires the tap too.
//   - A mouse button pressed while Win is held (caelestia's Super+drag) makes the release a chord:
//     no tap, but the release is still masked. The mouse hook runs whenever the keyboard hook does.
//   - Win+L (lockChord, only while the native-lock takeover set DisableLockWorkstation) is swallowed
//     and reported as KindLock: the shell's lock instead of Windows'.
//   - The callbacks only run the state machine, PostMessage and (for the mask) SendInput: they never
//     block, so LowLevelHooksTimeout is never hit. Windows still removes a hook silently after a
//     timeout (e.g. the whole machine stalled): every second the hook thread compares
//     GetLastInputInfo with the last event the hooks saw and reinstalls both when input went
//     missing (startguardlogic.hpp hookLooksDead; not while an elevated window is in front or
//     another desktop has the input, where hooks see nothing by design).
//   - What the hook cannot see (UIPI: keys typed into an elevated window never reach it) is caught
//     by the Start guard (startguard.hpp), which closes Start when it opens anyway.
// Hook activity timestamps (activity()) feed the Start guard.
//
// Nothing is installed under --render, with QMLHOST_NO_INPUT_HOOK=1, or after forbid() (self-test).

#include <array>
#include <atomic>
#include <cstdint>

#include <qlist.h>

namespace qmlhost::desktop {

// MOD_* values (winuser.h) so chords compare directly with RegisterHotKey modifiers.
enum : unsigned { KmAlt = 0x1, KmCtrl = 0x2, KmShift = 0x4, KmWin = 0x8 };

constexpr std::uintptr_t kInjectTag = 0x51484B44; // "QHKD"
constexpr unsigned kMaskVk = 0xE8;                // unassigned virtual key

struct HookChord {
	unsigned mods = 0;
	unsigned vk = 0;
	int id = 0;
};

struct WinKeyDecision {
	bool swallow = false;    // do not pass this event on
	bool injectMask = false; // (Win up) inject mask down/up + this Win up, tagged as ours
	unsigned winVk = 0;      // the Win key to release when injecting
	bool tap = false;
	bool holdDown = false;
	bool holdUp = false;
	int chordDown = 0; // hook chord id pressed
	int chordUp = 0;   // hook chord id released
	bool lock = false; // Win+L with lockChord: show the shell's lock
};

class WinKeyStateMachine {
public:
	bool tapEnabled = false;
	bool holdEnabled = false;
	bool ctrlEscTap = false; // Ctrl+Esc fires the tap (on with tapEnabled)
	bool lockChord = false;  // Win+L -> lock (native-lock takeover)
	QList<HookChord> chords;

	// One keyboard event. `ours` = injected by us (kInjectTag); such events are never interpreted.
	// `locked` = the shell's session lock is engaged (qmlhost::sessionLockEngaged()): nothing is
	// swallowed, no tap / hold / chord press fires and no mask is injected, so every key reaches
	// the lock's own hook (SessionLockHost) and the lock UI. Pending releases (a hold or a hooked
	// chord pressed before the lock) are still reported so nothing stays "pressed".
	// `paused` = game mode (host/gamemode.hpp, a full-screen app is in front): every key reaches the
	// game (no tap, hold, chord, mask or Ctrl+Esc), except Win+L with lockChord (the shell's lock;
	// the Win release after it is masked so Start stays closed). Releases of what was pressed before
	// the pause are still reported.
	WinKeyDecision feed(unsigned vk, bool down, bool ours, bool locked = false, bool paused = false);
	// A mouse button went down (mouse hook): a held Win becomes a chord (masked, no tap).
	void mouseButton();
	[[nodiscard]] unsigned mods() const;
	void reset();
	// After a hook reinstall: forget the past, but a Win key still held is not a clean tap.
	void resync(bool winHeld);
	// Cross-check with the physical key state (GetAsyncKeyState, before the current event is
	// applied): a modifier still marked down that is not physically down lost its key-up (the
	// secure desktop of Win+L / Ctrl+Alt+Del / UAC eats it), so it is cleared; when that ends the
	// Win session it ends silently (no tap, no mask; a hold release is reported in holdUp).
	// `exceptVk` (the key of the event being processed) is skipped. Returns what changed.
	struct Reconciled {
		unsigned clearedMods = 0; // Km* bits that were stale
		bool winSessionEnded = false;
		bool holdUp = false;
	};
	template <typename PhysDown> Reconciled reconcile(PhysDown physicallyDown, unsigned exceptVk = 0) {
		Reconciled r;
		for (unsigned vk: kModifierVks) {
			if (vk == exceptVk || !this->down[vk] || physicallyDown(vk)) continue;
			this->down[vk] = false;
			r.clearedMods |= modBit(vk);
		}
		if (this->winSession && !this->down[0x5B] && !this->down[0x5C] && (r.clearedMods & KmWin)) {
			this->winSession = false;
			this->dirty = false;
			this->maskNeeded = false;
			this->pausedMask = false;
			r.winSessionEnded = true;
			r.holdUp = this->holdEnabled;
		}
		return r;
	}
	// VK_LWIN, VK_RWIN, VK_(L|R)CONTROL, VK_(L|R)MENU, VK_(L|R)SHIFT and the generic three.
	static constexpr unsigned kModifierVks[] = {0x5B, 0x5C, 0xA2, 0xA3, 0x11, 0xA4, 0xA5, 0x12, 0xA0, 0xA1, 0x10};
	static unsigned modBit(unsigned vk) {
		switch (vk) {
		case 0x5B: case 0x5C: return KmWin;
		case 0xA2: case 0xA3: case 0x11: return KmCtrl;
		case 0xA4: case 0xA5: case 0x12: return KmAlt;
		case 0xA0: case 0xA1: case 0x10: return KmShift;
		default: return 0;
		}
	}
	[[nodiscard]] bool winSessionActive() const { return this->winSession; }
	[[nodiscard]] bool isDown(unsigned vk) const { return vk < 256 && this->down[vk]; }

private:
	// A key swallowed on its press keeps swallowing (auto-repeat) only while the modifiers of what
	// it triggered are still held; otherwise its key-up was lost (secure desktop) and the press is new.
	bool swallowStillHeld(unsigned vk) const;

	std::array<bool, 256> down {};
	std::array<int, 256> swallowed {};
	bool winSession = false;
	bool dirty = false;
	bool maskNeeded = false;
	bool pausedMask = false; // game mode: Win+L was taken, mask the Win release
};

class InputHook {
public:
	enum Message : unsigned {
		// To the notify window: wParam = kind, lParam = id.
		KeyMessage = 0x8000 + 0x51, // WM_APP + 0x51
		// To the notify window: wParam = WM_xBUTTONDOWN, lParam = MAKELPARAM(x, y) physical px.
		MouseMessage = 0x8000 + 0x52,
	};
	enum Kind : unsigned { KindTap = 1, KindHoldDown = 2, KindHoldUp = 3, KindChordDown = 4, KindChordUp = 5, KindLock = 6 };

	// GetTickCount64 of the last events the hooks saw (0 = never). Written on the hook thread.
	struct Activity {
		std::atomic<quint64> tap {0};       // tap fired (Win or Ctrl+Esc)
		std::atomic<quint64> winUp {0};     // any Win release
		std::atomic<quint64> keyDown {0};   // any other key press
		std::atomic<quint64> altDown {0};
		std::atomic<quint64> mouseDown {0}; // any button press
		std::atomic<unsigned> reinstalls {0};
	};
	static Activity& activity();

	static InputHook& instance();
	// False under --render, with QMLHOST_NO_INPUT_HOOK=1 or after forbid().
	static bool allowed();
	static void forbid();
	// Game mode: the keyboard hook passes every key (see WinKeyStateMachine::feed `paused`).
	static void setGamePaused(bool paused);
	static bool gamePaused();

	// Keyboard hook installed while tap || hold || !chords.isEmpty().
	void setKeyboard(quintptr notifyWindow, bool tap, bool hold, const QList<HookChord>& chords, bool lockChord = false);
	// Mouse hook (button presses only, never swallowed).
	void setMouse(quintptr notifyWindow, bool on);
	[[nodiscard]] bool keyboardWanted() const { return this->kbWanted; }
	[[nodiscard]] bool mouseWanted() const { return this->mouseOn; }
	void shutdown();

private:
	InputHook() = default;
	bool ensureThread();
	void post();

	unsigned long threadId = 0;
	bool kbWanted = false;
	bool mouseOn = false;
};

} // namespace qmlhost::desktop
