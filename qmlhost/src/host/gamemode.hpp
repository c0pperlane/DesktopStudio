#pragma once
// Game mode (shell.json "gameMode", default true; Studio: "Game mode: hide bars and pause
// shortcuts while a fullscreen game is in front").
//
// While a full-screen app is the foreground window (a borderless window covering its monitor, an
// exclusive D3D full-screen app, an F11 browser), like Hyprland with a fullscreen window:
//   - the shell's topmost PanelWindows on that monitor drop to the bottom of the z-order (no
//     longer above the game, so it gets independent flip); their AppBar reservations are kept, so
//     the work area does not change and no window (the game included) is resized;
//   - GlobalShortcuts and the tiler's binds are paused: the keyboard hook passes every key (no
//     Win tap, no swallowed Win+chord, no mask), RegisterHotKey chords are unregistered so the game
//     gets those keys, and the Start guard is off. Win+L (the shell's lock with lockTakeover) and
//     the Ctrl+Alt+Shift+Q failsafe keep working;
//   - the idle governor treats every QmlHost window on that monitor as unseen (paused endless
//     animations), as it already does for exclusive full-screen apps.
// Everything comes back when the full-screen window leaves the foreground (Alt+Tab, minimised,
// windowed again, closed) or moves to another monitor. Reacts to EVENT_SYSTEM_FOREGROUND and the
// foreground window's EVENT_OBJECT_LOCATIONCHANGE (debounced 150 ms), plus a 2 s poll for
// exclusive mode. Transitions are logged (qmlhost.gamemode, so they land in logs\qml.log) and
// published as the qApp property `_dsGameMode` (bool). QML already sees the full-screen window
// through Quickshell.Hyprland (the active toplevel's fullscreen state and the "fullscreen" event).
//
// Not under --render / --self-test (start() is only called in run mode); QMLHOST_NO_GAME_MODE=1
// turns it off.

#include <qjsonobject.h>
#include <qstring.h>

#include <windows.h>

namespace qmlhost::gamemode {

// ---- pure classification ----------------------------------------------------------------------

struct Rect {
	int left = 0, top = 0, right = 0, bottom = 0;
};

// SHQueryUserNotificationState values that matter here.
enum Quns : int { QunsOther = 0, QunsBusy = 2, QunsD3DFullScreen = 3, QunsPresentation = 4 };

struct WindowDesc {
	bool exists = false;
	bool visible = true;
	bool minimized = false;
	bool maximized = false;
	bool cloaked = false;
	bool ownProcess = false;    // a QmlHost window (bars, launcher, lock surfaces)
	bool desktopStudio = false; // Studio, Runtime, Panels, ...
	QString winClass;
	QString exeBase; // lower-case file name without extension
	unsigned style = 0;
	unsigned exStyle = 0;
	Rect rect;    // GetWindowRect
	Rect monitor; // its monitor's rcMonitor
	int quns = QunsOther;
};

enum class Kind { None, Borderless, Exclusive };

// Is this foreground window a full-screen app? `why` gets a short reason (for the log).
Kind classify(const WindowDesc& w, QString* why = nullptr);
const char* kindName(Kind k);

// ---- pure state machine -----------------------------------------------------------------------

class Machine {
public:
	struct Change {
		bool changed = false;
		bool entered = false;        // game mode started
		bool left = false;           // game mode ended
		unsigned long long oldMonitor = 0; // monitor that was in game mode (left, or moved)
	};

	// One debounced evaluation of the foreground window.
	Change feed(Kind kind, unsigned long long window, unsigned long long monitor);
	// shell.json "gameMode" changed (false leaves game mode at once).
	Change setEnabled(bool on);

	[[nodiscard]] bool enabled() const { return this->mEnabled; }
	[[nodiscard]] bool active() const { return this->mActive; }
	[[nodiscard]] unsigned long long monitor() const { return this->mActive ? this->mMonitor : 0; }
	[[nodiscard]] unsigned long long window() const { return this->mActive ? this->mWindow : 0; }
	[[nodiscard]] Kind kind() const { return this->mActive ? this->mKind : Kind::None; }
	// Shortcuts (hook, RegisterHotKey, Start guard) are paused.
	[[nodiscard]] bool shortcutsPaused() const { return this->mActive; }

private:
	Change apply(bool active, Kind kind, unsigned long long window, unsigned long long monitor);
	bool mEnabled = true;
	bool mActive = false;
	Kind mKind = Kind::None;
	unsigned long long mWindow = 0;
	unsigned long long mMonitor = 0;
	Kind lastSeen = Kind::None; // what the last feed saw (re-applied when re-enabled)
	unsigned long long lastWindow = 0;
	unsigned long long lastMonitor = 0;
};

// shell.json "gameMode" (missing or not a bool: true).
bool readEnabled(const QJsonObject& manifest);

// ---- process-wide state (thread-safe reads) ---------------------------------------------------

// Strictly per monitor: game mode lowers a topmost bar only when the bar's own monitor (its
// HMONITOR, MonitorFromWindow of the bar) is the full-screen window's monitor; bars on every other
// monitor stay on top. The full-screen window itself (a QmlHost surface never is one) is skipped.
inline bool lowersBar(unsigned long long barMonitor, unsigned long long fullscreenMonitor, bool barAbove, bool barIsFullscreenWindow) {
	return fullscreenMonitor != 0 && barMonitor != 0 && barAbove && !barIsFullscreenWindow && barMonitor == fullscreenMonitor;
}

// HMONITOR in game mode (0: none).
unsigned long long fullscreenMonitor();
// Per-monitor fullscreen check (supports spanned and non-foreground fullscreen windows).
bool isMonitorFullscreen(HMONITOR mon);
bool shortcutsPaused();

// Run mode: installs the watcher. `shellDir` holds shell.json (re-read every 3 s).
void start(const QString& shellDir);

} // namespace qmlhost::gamemode
