#pragma once
// Fallback tray menu entries (systemtray.cpp) and the process control behind them, so a tray app
// can always be closed from the shell even when its own menu cannot be read:
//   "Close window"          WM_CLOSE to the app's visible top-level windows (never hidden ones);
//   "Quit <App>"            asks the app to exit: WM_CLOSE to its visible top-level windows and
//                           the Restart Manager's request (WM_QUERYENDSESSION, then WM_ENDSESSION,
//                           lParam ENDSESSION_CLOSEAPP) to its hidden ones (the tray owner window:
//                           WM_CLOSE there would destroy it and leave the app running iconless);
//   "Force quit <App>"      offered in place of Quit once Quit was asked >= 3 s ago and the same
//                           process (pid + creation time) still runs: terminates the app's tree
//                           (the icon's process, its same-exe processes and descendants whose exe
//                           sits in the app's folder; never a protected process);
//   "Show app's own menu"   only when the menu could not be read (or QMLHOST_TRAY_NATIVE_FALLBACK=1).
// Protected (never closed, quit or killed): unknown images, anything under %SystemRoot%, Explorer,
// session-critical processes, pid 0/4, this process and Desktop Studio's own folders.

#include <functional>

#include <qlist.h>
#include <qstring.h>
#include <qstringlist.h>

namespace qmlhost::desktop {

enum class TrayFallbackKind : quint8 { Label, Separator, Open, CloseWindow, Quit, ForceQuit, AppMenu };

struct TrayFallbackEntry {
	TrayFallbackKind kind = TrayFallbackKind::Label;
	QString text;
	bool operator==(const TrayFallbackEntry&) const = default;
};

struct TrayFallbackState {
	QStringList lines;         // tooltip lines (labels)
	QString title;             // app name ("Open <title>", "Quit <title>")
	bool readOk = false;       // the app's own entries were read (they are shown instead)
	bool unreadable = false;   // reading failed for good (after the retries)
	bool hasWindows = false;   // the app has visible top-level windows
	bool protectedApp = false; // never closed / quit / killed
	bool quitPending = false;  // Quit was asked >= 3 s ago and the app still runs
	bool nativeFallbackEnv = false; // QMLHOST_TRAY_NATIVE_FALLBACK=1
};

// The shell's entries for an icon (pure; self-tested). readOk: only what follows the app's own
// entries (a separator + "Force quit" while a quit is pending, else nothing).
QList<TrayFallbackEntry> trayFallbackEntries(const TrayFallbackState& state);

// Whether an image path is protected (pure; self-tested). Paths compare case-insensitively with
// either slash; `windowsDir` and `ownDirs` are folders.
bool trayProtectedImage(const QString& exePath, const QString& windowsDir, const QStringList& ownDirs);

// ---- live (Win32) -----------------------------------------------------------------------------
struct TrayAppInfo {
	bool running = false;
	bool protectedApp = true;
	int visibleWindows = 0; // visible, unowned, non-tool top-level windows of the process
	quint64 created = 0;    // process creation time (FILETIME), identifies it against pid reuse
};
TrayAppInfo trayAppInfo(quint32 pid);
// pid + creation time still the same running process.
bool trayProcessAlive(quint32 pid, quint64 created);
// pid-level protection: 0/4, this process, Explorer's shell, critical processes, protected image.
bool trayProtectedProcess(quint32 pid);
// The processes Quit / Force quit act on (protected ones left out; empty when the root is).
QList<quint32> trayAppProcesses(quint32 pid);
// WM_CLOSE to the app's visible top-level windows; returns how many. Refused for protected apps.
int trayCloseWindows(quint32 pid);
// Graceful quit request (blocks up to ~1 s per hidden window: call it off the GUI thread).
QString trayQuitApp(quint32 pid);
// Terminates the app's tree when (pid, created) is still the same process. Off the GUI thread.
QString trayForceQuit(quint32 pid, quint64 created);

// --self-test checks (pure entry logic and protection; nothing is closed or killed).
void runTrayQuitSelfTests(const std::function<void(const QString&, bool, const QString&)>& check);

} // namespace qmlhost::desktop
