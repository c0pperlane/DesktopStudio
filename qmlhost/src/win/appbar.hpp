#pragma once
// Shell AppBar registration for PanelWindow.exclusiveZone. Every registered HWND is tracked
// so ABM_REMOVE is guaranteed: explicit removal on hide/zone change/destroy, plus removeAll()
// from aboutToQuit, atexit, the console control handler, std::terminate and the unhandled
// exception filter.

#include <windows.h>

namespace qmlhost::appbar {

UINT callbackMessage();

// Reserve `thickness` physical pixels on `edge` (ABE_*) of `monitor`. Returns the rect the
// shell granted (it may be shifted by other appbars, e.g. the taskbar or Desktop Studio's bar).
bool reserve(HWND hwnd, UINT edge, const RECT& monitor, int thickness, RECT* granted);
bool queryPos(UINT edge, const RECT& monitor, int thickness, RECT* queried);
bool rectIntersectsMonitor(const RECT& rect, const RECT& monitor);
void remove(HWND hwnd);
bool isRegistered(HWND hwnd);
void removeAll();
int count();

void installSafetyNets();

// Diagnosis of a granted rect that stops short of the monitor edge. Desktop Studio's runtime hides
// Windows' taskbar (SW_HIDE) and marks it with the window property below (NativeTaskbarLease); a
// hidden taskbar that is not auto-hide still holds its app bar, so the shell stacks new bars above
// it. The runtime switches the taskbar to auto-hide while a QML shell runs, which removes that gap.
inline constexpr wchar_t kStudioTaskbarProp[] = L"DesktopStudio.NativeTaskbar.Owner.1";
struct OtherBar {
	RECT rect {};
	bool visible = false;
	bool hiddenByStudio = false; // carries kStudioTaskbarProp
};
struct GrantCheck {
	int gap = 0;            // physical px between the monitor edge and the granted rect's outer edge
	int hiddenTaskbar = 0;  // of that, px covered by invisible taskbars Desktop Studio hid
	bool explained() const { return gap > 0 && hiddenTaskbar == gap; }
};
GrantCheck checkGranted(UINT edge, const RECT& monitor, const RECT& granted, const OtherBar* bars, int count);
// Live: checkGranted against Explorer's taskbars (Shell_TrayWnd / Shell_SecondaryTrayWnd).
GrantCheck checkGrantedLive(UINT edge, const RECT& monitor, const RECT& granted);
// Pure checks for --self-test; returns failure descriptions (empty: all passed).
const char* grantSelfTest();

} // namespace qmlhost::appbar
