#pragma once
// Pure decisions behind Quickshell.Hyprland.HyprlandFocusGrab on Windows (self-tested).
//
// Hyprland clears a focus grab when the pointer is pressed on a surface outside the grab's windows
// or keyboard focus moves to a window outside them. On Windows the press comes from WH_MOUSE_LL and
// the focus change from EVENT_SYSTEM_FOREGROUND; "inside" honours the panel's input mask (a press on
// a masked-out, click-through area of a full-screen panel is outside, as on Wayland).

#include <qlist.h>
#include <qrect.h>
#include <qregion.h>

namespace qmlhost::desktop::focusgrab {

struct WindowShape {
	quintptr hwnd = 0;
	QRect physical;          // window rectangle, physical screen px
	qreal dpr = 1.0;         // device pixel ratio (physical / logical)
	QRegion logicalMask;     // input mask in logical window coordinates (empty = whole window)
	bool visible = true;
	bool inputTransparent = false;
};

inline bool hits(const WindowShape& w, QPoint physicalPos) {
	if (!w.visible || w.inputTransparent || !w.physical.contains(physicalPos)) return false;
	if (w.logicalMask.isEmpty()) return true;
	auto local = physicalPos - w.physical.topLeft();
	auto dpr = w.dpr > 0 ? w.dpr : 1.0;
	return w.logicalMask.contains(QPoint(static_cast<int>(local.x() / dpr), static_cast<int>(local.y() / dpr)));
}

// A button press at `physicalPos` clears the grab when it misses every grab window.
inline bool clearOnPress(const QList<WindowShape>& windows, QPoint physicalPos) {
	for (const auto& w: windows)
		if (hits(w, physicalPos)) return false;
	return true;
}

// The foreground window changed to `fg`. Events for the window that was already in front when
// the grab started are ignored for `graceMs` (a late event, or an activation Windows refused).
// A virtual-desktop switch is not an outside click: Windows hands the foreground to a window on
// the other desktop, and clearing the grab there closes caelestia's sidebar/drawers mid-switch.
inline bool clearOnForeground(quintptr fg, const QList<quintptr>& grabWindows, quintptr fgAtStart, qint64 msSinceStart,
                              bool desktopSwitchRecent = false, qint64 graceMs = 400) {
	if (desktopSwitchRecent) return false;
	if (fg == 0 || grabWindows.contains(fg)) return false;
	if (fg == fgAtStart && msSinceStart < graceMs) return false;
	return true;
}

} // namespace qmlhost::desktop::focusgrab
