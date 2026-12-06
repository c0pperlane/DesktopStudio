#pragma once
// Which windows tile (pure; the manager fills WindowTraits from Win32, the self-test from fakes).
//
// Policy: every top-level app window tiles, except genuine popups and modals.
//   Ignore: not managed at all (no border colour, never moved): our own QmlHost windows and
//           Desktop Studio's, the Windows shell (taskbar, Start, search, IME), tool / no-activate
//           windows, minimized, cloaked by the app, exclusive/borderless full-screen games,
//           elevated windows while the elevated helper is not available.
//   Float:  managed (border colours, Win+drag, togglefloating) but not tiled: owned windows,
//           modal dialogs (#32770 owned / modal / fixed-size), frameless WS_POPUP windows
//           (splash screens), small fixed-size windows, small always-on-top windows (PiP),
//           Hyprland windowrule floats and tiling.json floats.
//   Tile:   everything else (Task Manager, Settings, Steam, UWP frame windows, ...).

#include <qlist.h>
#include <qrect.h>
#include <qstring.h>

#include "config.hpp"

namespace qmlhost::wm {

struct WindowTraits {
	quint32 style = 0;
	quint32 exStyle = 0;
	QString winClass;
	QString appClass; // exe base name, lowercase
	QString exePath;
	QString title;
	bool owned = false;          // GW_OWNER is a visible window (hidden owners do not count)
	bool cloakedByApp = false;
	bool minimized = false;
	bool maximized = false;
	bool ownProcess = false;     // QmlHost itself
	bool desktopStudio = false;  // Studio / Runtime / Panels / ... (see isDesktopStudioExe)
	bool elevated = false;       // its process is elevated while we are not
	bool elevatedInaccessible = false; // elevated and the elevated helper is not connected (UIPI blocks moves)
	bool coversMonitor = false;  // window rect >= its monitor rect
	bool exclusiveFullscreen = false; // SHQueryUserNotificationState D3D full screen for this window's app
	QSize minTrackSize;          // WM_GETMINMAXINFO-ish minimum (0 = unknown)
	QSize size;                  // visible frame size (0 = unknown)
	QSize workArea;              // its monitor's work area (0 = unknown)
};

enum class TileDecision : unsigned char { Ignore, Float, Tile };

struct Classification {
	TileDecision decision = TileDecision::Ignore;
	QString reason;
};

// Built-in float list: genuine popups only (Picture-in-Picture, UAC / credential prompts, file
// pickers, Explorer's progress dialog). Normal apps (Task Manager, Settings, ...) are not on it.
QList<WindowRule> defaultFloatRules();

// "Small" for the fixed-size and PiP rules: both sides at most `fraction` of the work area
// (900x700 when the work area is unknown).
bool smallWindow(const WindowTraits& t, double fraction);

// `rules` = config rules (later ones win), checked after the built-in structural checks.
Classification classifyWindow(const WindowTraits& t, const QList<WindowRule>& rules);

// Desktop Studio's own executables (Studio, Runtime, Panels, Media, ... in the DS bin folder or
// any path containing "DesktopStudio"); `hostDir` is QmlHost's folder (…\bin\qt).
bool isDesktopStudioExe(const QString& exePath, const QString& hostDir);

} // namespace qmlhost::wm
