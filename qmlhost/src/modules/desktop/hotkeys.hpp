#pragma once
// Global hotkeys for Quickshell.Hyprland GlobalShortcut on Windows: RegisterHotKey on a hidden
// message-only window owned by the GUI thread. WM_HOTKEY gives the press; the release is detected
// by polling the key state every 25 ms until the key is up.
//
// Chord syntax (shortcuts.json values): modifiers Win|Super|Meta|Mod4, Ctrl|Control, Alt|Mod1,
// Shift joined with '+', then one key: A-Z, 0-9, F1-F24, Space, Enter, Tab, Escape, Backspace,
// Delete, Insert, Home, End, PageUp, PageDown, Up, Down, Left, Right, Print, Pause, Comma, Period,
// Slash, Semicolon, Minus, Equal, Grave, BracketLeft, BracketRight, Backslash, Apostrophe,
// Numpad0-9, VolumeUp, VolumeDown, VolumeMute, MediaPlayPause, MediaNext, MediaPrev
// (XF86Audio* aliases accepted). Example: "Win+Alt+K".
//
// Special chords (keyboard hook, desktop/winkeys.hpp): "Win" = tap the Win key alone (Start menu
// suppressed; off when shell.json "winKeyOpensShell" is false), "Win:hold" = pressed while Win is
// held (transparent). A Win+chord RegisterHotKey refuses (Explorer owns Win+N, Win+K, Win+Tab, ...)
// falls back to the hook, which swallows it. Win+L and Ctrl+Alt+Delete always stay Windows' own.

#include <functional>

#include <qhash.h>
#include <qpoint.h>
#include <qset.h>
#include <qobject.h>
#include <qstring.h>
#include <qtimer.h>

namespace qmlhost::desktop {

struct Chord {
	enum Special : unsigned char { Normal = 0, WinTap = 1, WinHold = 2 };
	unsigned int mods = 0; // MOD_* without MOD_NOREPEAT
	unsigned int vk = 0;
	Special special = Normal;
	[[nodiscard]] bool valid() const { return this->vk != 0 || this->special != Normal; }
	[[nodiscard]] bool operator==(const Chord& o) const { return mods == o.mods && vk == o.vk && special == o.special; }
};

class HotkeyManager: public QObject {
	Q_OBJECT;

public:
	static HotkeyManager* instance();

	static Chord parseChord(const QString& text, QString* error = nullptr);
	static QString chordText(const Chord& chord);

	// Why a chord is never taken from Windows ("" when it may be bound).
	static QString reservedReason(const Chord& chord);

	// True when an input event of InputHook::Kind `kind` must not be dispatched because the
	// shell's session lock is engaged (presses dropped, releases kept). The two-argument form
	// is the pure rule (self-tested); the other reads qmlhost::sessionLockEngaged().
	static bool suppressedByLock(unsigned kind, bool locked);
	static bool suppressedByLock(unsigned kind);

	// Game mode (host/gamemode.hpp): presses are dropped as while locked (Win+L still locks), the
	// keyboard hook passes every key, RegisterHotKey chords are unregistered so the full-screen app
	// gets them (registered again on resume) and the Start guard is off.
	void setGamePaused(bool paused);
	[[nodiscard]] bool gamePaused() const { return this->mGamePaused; }

	// Registers (or shares an existing registration of) a chord. Returns an id > 0, or 0 with
	// `error` set (invalid chord, reserved, or already taken by another program). `how` says
	// "RegisterHotKey", "keyboard hook" or "Win tap"/"Win hold".
	int acquire(const QString& chordText, QString* error, QString* how = nullptr);
	void release(int id);

	// Win+L -> `handler` through the keyboard hook (native-lock takeover, host/nativelock.hpp); only
	// while Windows itself ignores Win+L (DisableLockWorkstation). An empty handler turns it off.
	void setLockChord(std::function<void()> handler);

	// Button presses anywhere (WH_MOUSE_LL) while at least one watcher is registered.
	void watchMouse(const void* owner, bool on);
	// Last time a shortcut fired (ms since epoch); also stored as qApp property "_dsInputIntent".
	[[nodiscard]] qint64 lastFired() const { return this->mLastFired; }

	[[nodiscard]] quintptr windowHandle() const { return this->hwnd; }

signals:
	void pressed(int id);
	void released(int id);
	// Physical screen position of a button press (only while watchMouse is on).
	void mousePressed(QPoint physicalPos, int button);

private:
	explicit HotkeyManager(QObject* parent = nullptr);

public:
	// Window procedure entries (GUI thread).
	void onHotkey(int id);
	void onHookKey(unsigned kind, int id);
	void onHookMouse(QPoint pos, int button);

private:
	enum class Kind : unsigned char { Registered, Hooked, Tap, Hold };
	struct Entry {
		Chord chord;
		Kind kind = Kind::Registered;
		int refs = 0;
		bool down = false;
	};
	void pushHookConfig();
	void markFired();
	void fireTap();
	std::function<void()> lockHandler;
	bool mGamePaused = false;
	quintptr hwnd = 0;
	int nextId = 1;
	qint64 mLastFired = 0;
	QHash<int, Entry> entries;
	QSet<const void*> mouseWatchers;
	QTimer releasePoll;
};

} // namespace qmlhost::desktop
