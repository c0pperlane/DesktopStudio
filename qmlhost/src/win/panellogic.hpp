#pragma once
// Pure decision for recovering a PanelWindow after a Windows virtual-desktop switch, and
// converting physical client cursor coordinates into logical input-mask coordinates.
//
// Pinned shell surfaces stay on every desktop, but Windows can still hide or DWM-cloak a
// layered/topmost window for a frame while the switch animation runs. QQuickWindow's own
// `visible` never changes, so QML will not re-show it. On currentWorkspaceChanged (and once
// more after the animation settles) the panel re-asserts visibility, pinning and a repaint.

#include <cmath>

#include <qpoint.h>

namespace qmlhost::win {

enum class PanelSurfaceFix {
	None,
	RepinAndRepaint,
	ShowRepinAndRepaint,
};

inline PanelSurfaceFix panelSurfaceFix(bool qmlWantsVisible, bool nativeVisible, bool cloaked, bool desktopSwitchRecent) {
	if (!qmlWantsVisible) return PanelSurfaceFix::None;
	if (desktopSwitchRecent && (!nativeVisible || cloaked)) return PanelSurfaceFix::ShowRepinAndRepaint;
	if (desktopSwitchRecent) return PanelSurfaceFix::RepinAndRepaint;
	// Not a desktop switch: only recover a surface Qt still wants shown but Windows hid.
	if (!nativeVisible || cloaked) return PanelSurfaceFix::ShowRepinAndRepaint;
	return PanelSurfaceFix::None;
}

// Converts physical HWND client coordinates (ScreenToClient) to Qt logical window coordinates
// so input-mask hit-testing stays exact across multi-monitor mixed-DPI layouts.
inline QPoint clientPixelToLogical(int physicalX, int physicalY, double dpr) {
	const double scale = dpr > 0.0 ? dpr : 1.0;
	return QPoint(static_cast<int>(std::floor(physicalX / scale)), static_cast<int>(std::floor(physicalY / scale)));
}

} // namespace qmlhost::win
