#pragma once
// Tiling window manager for QmlHost --run (Hyprland-compatible, see README "Tiling").
//
// Active only while a shell runs with shell.json "tiling" true (default true for imported
// Hyprland dotfiles: an imported config that uses Quickshell.Hyprland). It follows
// shell.json live, so the Studio toggle applies without a restart.
//
//  - windows/workspaces/monitors come from desktop::DesktopModel (virtual desktops = workspaces);
//  - layouts: layout.hpp (dwindle / master per workspace + monitor), work area = monitor minus
//    the AppBars the shell's bars reserve;
//  - borders: DWMWA_BORDER_COLOR / DWMWA_WINDOW_CORNER_PREFERENCE, colours from the shell's live
//    scheme; reset to DWMWA_COLOR_DEFAULT on stop, on a crash (unhandled exception filter) and,
//    after a hard kill, at the next start (home\.cache\qmlhost\tiling-touched.txt);
//  - animations: timed SetWindowPos(SWP_ASYNCWINDOWPOS) interpolation at the monitor refresh,
//    off when Windows' "Animation effects" is off; resize frames capped at 60 Hz, frames skipped
//    while an app has not caught up, slow apps jump straight to the final size;
//  - dispatchers: desktop::tilingDispatch() (Hyprland.dispatch, hyprctl dispatch, keybinds);
//  - keybinds: Hyprland-style defaults (tiling.json "binds" overrides), chords the shell's
//    GlobalShortcuts already use are left to the shell;
//  - mouse: Win+left drag moves (floating) / swaps (tiled), Win+right drag resizes, through a
//    WH_MOUSE_LL hook installed only while Win is held.

#include <qjsonobject.h>
#include <qstring.h>

namespace qmlhost::wm {

struct ShellContext {
	QString shellDir;  // CONTRACT shell folder (shell.json); may be empty for bare configs
	QString configDir;
	QString homeDir;
};

// shell.json "tiling" if set, else true for imported (zip/folder) shells whose config imports
// Quickshell.Hyprland.
bool tilingWanted(const QJsonObject& manifest, const QString& configDir);

// --run: starts the manager (and watches shell.json to start/stop it later). No-op under
// --render, QMLHOST_NO_TILING=1 or when another QmlHost already tiles.
void startForShell(const ShellContext& ctx);
// Restores borders and stops (also runs on aboutToQuit).
void stop();

} // namespace qmlhost::wm
