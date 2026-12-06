#pragma once
// Shared helpers for QmlHost's Windows desktop backends (src/modules/desktop/*).
// The backends are process-wide and live on the GUI thread; the QML modules
// (Quickshell.Hyprland, Quickshell.Wayland, Quickshell.Services.SystemTray,
// Quickshell.Services.Notifications) wrap them in per-engine singletons.

#include <functional>

#include <qloggingcategory.h>
#include <qobject.h>
#include <qstring.h>

Q_DECLARE_LOGGING_CATEGORY(logDesktop);

namespace qmlhost::desktop {

// Info-level log line, written once per key per process.
void logOnce(const QString& key, const QString& message);
// Warning-level variant.
void warnOnce(const QString& key, const QString& message);

// --render --fake-data: deterministic sample data, no system access.
bool fakeData();
// --render: never change system state (no desktop switching, no hotkeys, no window actions).
bool renderMode();

// The shell's fake HOME (HOME env var set by the host), else the user's home.
QString homeDir();

// Windows build number (RtlGetVersion; not subject to manifest lies).
unsigned long windowsBuild();

// Hex window address in Hyprland style ("1a2b3c", no 0x) and back (accepts "0x..." too).
QString hwndAddress(quintptr hwnd);
quintptr parseAddress(QString text);

// Desktop Studio's own executables (Studio, Runtime, Panels, Media, ... in the DS bin folder or
// any path containing "DesktopStudio"); `hostDir` is QmlHost's folder (...\bin\qt).
bool isDesktopStudioExe(const QString& exePath, const QString& hostDir);

// Cross-module links set by the QML modules (Quickshell.Wayland <-> Quickshell.Hyprland).
// HWND -> the module's QML object for that window (nullptr when unknown or module unused).
std::function<QObject*(quintptr)>& waylandToplevelLookup();
std::function<QObject*(quintptr)>& hyprlandToplevelLookup();

// Tiling window manager (src/wm) links, set while it runs:
//  - tilingState: Hyprland `hyprctl clients` flags for a window it manages (false = not managed,
//    every window then floats as before);
//  - tilingDispatch: handles a classic dispatcher ("movefocus", "togglefloating", "layoutmsg", ...);
//    returns -1 when it does not handle `name`, else 0 (not done) / 1 (done).
struct TilingWindowState {
	bool floating = true;
	bool pseudo = false;
	int fullscreen = 0; // Hyprland fullscreen state: 0 none, 1 maximized, 2 fullscreen
};
std::function<bool(quintptr, TilingWindowState&)>& tilingState();
std::function<int(const QString& name, const QString& arg)>& tilingDispatch();

// Backend teardown (unhook, unregister, stop threads). Runs once, on aboutToQuit or, for hosts that
// never enter exec() (--self-test), from QCoreApplication's destructor before its children are deleted.
// `context` gates the call: nothing runs if it was destroyed first.
void onShutdown(QObject* context, std::function<void()> fn);

} // namespace qmlhost::desktop
