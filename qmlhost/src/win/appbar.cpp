#include "appbar.hpp"

#include <cstdlib>
#include <exception>
#include <mutex>
#include <set>

#include <shellapi.h>

namespace qmlhost::appbar {

namespace {
std::mutex gMutex;   // NOLINT
std::set<HWND> gBars; // NOLINT
std::terminate_handler gPrevTerminate = nullptr; // NOLINT
LPTOP_LEVEL_EXCEPTION_FILTER gPrevFilter = nullptr; // NOLINT

BOOL WINAPI consoleHandler(DWORD) {
	removeAll();
	return FALSE;
}

LONG WINAPI exceptionFilter(EXCEPTION_POINTERS* info) {
	removeAll();
	return gPrevFilter ? gPrevFilter(info) : EXCEPTION_CONTINUE_SEARCH;
}

void terminateHandler() {
	removeAll();
	if (gPrevTerminate) gPrevTerminate();
	std::abort();
}
} // namespace

UINT callbackMessage() {
	static UINT msg = RegisterWindowMessageW(L"DesktopStudio.QmlHost.AppBar");
	return msg;
}

bool rectIntersectsMonitor(const RECT& rect, const RECT& monitor) {
	return rect.left < monitor.right && rect.right > monitor.left
	    && rect.top < monitor.bottom && rect.bottom > monitor.top;
}

namespace {
bool setEdgeRect(RECT& rc, UINT edge, const RECT& monitor, int thickness) {
	rc = monitor;
	switch (edge) {
	case ABE_TOP: rc.bottom = monitor.top + thickness; return true;
	case ABE_BOTTOM: rc.top = monitor.bottom - thickness; return true;
	case ABE_LEFT: rc.right = monitor.left + thickness; return true;
	case ABE_RIGHT: rc.left = monitor.right - thickness; return true;
	default: return false;
	}
}
} // namespace

bool queryPos(UINT edge, const RECT& monitor, int thickness, RECT* queried) {
	if (monitor.right <= monitor.left || monitor.bottom <= monitor.top || thickness <= 0) return false;
	APPBARDATA abd {};
	abd.cbSize = sizeof(abd);
	abd.uEdge = edge;
	if (!setEdgeRect(abd.rc, edge, monitor, thickness)) return false;

	SHAppBarMessage(ABM_QUERYPOS, &abd);
	if (!rectIntersectsMonitor(abd.rc, monitor)) {
		setEdgeRect(abd.rc, edge, monitor, thickness);
	} else {
		switch (edge) {
		case ABE_TOP: abd.rc.bottom = abd.rc.top + thickness; break;
		case ABE_BOTTOM: abd.rc.top = abd.rc.bottom - thickness; break;
		case ABE_LEFT: abd.rc.right = abd.rc.left + thickness; break;
		case ABE_RIGHT: abd.rc.left = abd.rc.right - thickness; break;
		default: break;
		}
	}
	if (queried) *queried = abd.rc;
	return true;
}

bool reserve(HWND hwnd, UINT edge, const RECT& monitor, int thickness, RECT* granted) {
	if (monitor.right <= monitor.left || monitor.bottom <= monitor.top || thickness <= 0) return false;

	APPBARDATA abd {};
	abd.cbSize = sizeof(abd);
	abd.hWnd = hwnd;

	{
		std::lock_guard lock(gMutex);
		if (!gBars.contains(hwnd)) {
			abd.uCallbackMessage = callbackMessage();
			if (!SHAppBarMessage(ABM_NEW, &abd)) return false;
			gBars.insert(hwnd);
		}
	}

	abd.uEdge = edge;
	if (!queryPos(edge, monitor, thickness, &abd.rc)) return false;

	SHAppBarMessage(ABM_SETPOS, &abd);
	if (!rectIntersectsMonitor(abd.rc, monitor)) {
		remove(hwnd);
		return false;
	}
	if (granted) *granted = abd.rc;
	return true;
}

void remove(HWND hwnd) {
	{
		std::lock_guard lock(gMutex);
		if (!gBars.erase(hwnd)) return;
	}
	APPBARDATA abd {};
	abd.cbSize = sizeof(abd);
	abd.hWnd = hwnd;
	SHAppBarMessage(ABM_REMOVE, &abd);
}

bool isRegistered(HWND hwnd) {
	std::lock_guard lock(gMutex);
	return gBars.contains(hwnd);
}

void removeAll() {
	std::set<HWND> bars;
	{
		std::lock_guard lock(gMutex);
		bars.swap(gBars);
	}
	for (auto hwnd: bars) {
		APPBARDATA abd {};
		abd.cbSize = sizeof(abd);
		abd.hWnd = hwnd;
		SHAppBarMessage(ABM_REMOVE, &abd);
	}
}

int count() {
	std::lock_guard lock(gMutex);
	return static_cast<int>(gBars.size());
}

GrantCheck checkGranted(UINT edge, const RECT& monitor, const RECT& granted, const OtherBar* bars, int count) {
	GrantCheck out;
	switch (edge) {
	case ABE_TOP: out.gap = granted.top - monitor.top; break;
	case ABE_BOTTOM: out.gap = monitor.bottom - granted.bottom; break;
	case ABE_LEFT: out.gap = granted.left - monitor.left; break;
	case ABE_RIGHT: out.gap = monitor.right - granted.right; break;
	default: return out;
	}
	if (out.gap <= 0) return out;
	for (int i = 0; i < count; ++i) {
		const auto& b = bars[i];
		const auto& r = b.rect;
		if (b.visible || !b.hiddenByStudio) continue;
		// The bar must lie along this edge of this monitor, flush with the edge.
		const bool side = edge == ABE_LEFT || edge == ABE_RIGHT;
		const bool along = side ? (r.top < monitor.bottom && r.bottom > monitor.top) : (r.left < monitor.right && r.right > monitor.left);
		if (!along) continue;
		int depth = 0;
		switch (edge) {
		case ABE_TOP: depth = r.top <= monitor.top ? r.bottom - monitor.top : 0; break;
		case ABE_BOTTOM: depth = r.bottom >= monitor.bottom ? monitor.bottom - r.top : 0; break;
		case ABE_LEFT: depth = r.left <= monitor.left ? r.right - monitor.left : 0; break;
		case ABE_RIGHT: depth = r.right >= monitor.right ? monitor.right - r.left : 0; break;
		default: break;
		}
		if (depth > out.hiddenTaskbar) out.hiddenTaskbar = depth < out.gap ? depth : out.gap;
	}
	return out;
}

GrantCheck checkGrantedLive(UINT edge, const RECT& monitor, const RECT& granted) {
	OtherBar bars[16];
	int count = 0;
	for (auto cls: {L"Shell_TrayWnd", L"Shell_SecondaryTrayWnd"}) {
		HWND w = nullptr;
		while (count < 16 && (w = FindWindowExW(nullptr, w, cls, nullptr)) != nullptr) {
			OtherBar b;
			if (!GetWindowRect(w, &b.rect)) continue;
			b.visible = IsWindowVisible(w) != FALSE;
			b.hiddenByStudio = GetPropW(w, kStudioTaskbarProp) != nullptr;
			bars[count++] = b;
		}
	}
	return checkGranted(edge, monitor, granted, bars, count);
}

const char* grantSelfTest() {
	const RECT mon {0, 0, 2560, 1600};
	// The live case: the 10 px bottom bar granted 1542..1552 above a hidden 48 px taskbar.
	OtherBar tray {{0, 1552, 2560, 1600}, false, true};
	auto c = checkGranted(ABE_BOTTOM, mon, {0, 1542, 2560, 1552}, &tray, 1);
	if (c.gap != 48 || !c.explained()) return "hidden Desktop Studio taskbar explains a 48 px bottom gap";
	// Flush with the edge (auto-hide taskbar): nothing to explain.
	c = checkGranted(ABE_BOTTOM, mon, {0, 1590, 2560, 1600}, &tray, 1);
	if (c.gap != 0 || c.explained()) return "granted rect at the monitor edge has no gap";
	// A visible taskbar, or one Desktop Studio did not hide, is an ordinary reservation.
	OtherBar visible {{0, 1552, 2560, 1600}, true, true}, foreign {{0, 1552, 2560, 1600}, false, false};
	if (checkGranted(ABE_BOTTOM, mon, {0, 1542, 2560, 1552}, &visible, 1).explained() ||
	    checkGranted(ABE_BOTTOM, mon, {0, 1542, 2560, 1552}, &foreign, 1).explained())
		return "visible or unmarked taskbars are not reported as hidden";
	// Another app bar shares the edge: the hidden taskbar explains only part of the gap.
	c = checkGranted(ABE_BOTTOM, mon, {0, 1522, 2560, 1532}, &tray, 1);
	if (c.gap != 68 || c.hiddenTaskbar != 48 || c.explained()) return "a larger gap is only partly the hidden taskbar";
	// Another edge or another monitor: no match.
	if (checkGranted(ABE_TOP, mon, {0, 30, 2560, 40}, &tray, 1).explained()) return "bottom taskbar does not explain a top gap";
	const RECT right {2560, 0, 4480, 1080};
	if (checkGranted(ABE_BOTTOM, right, {2560, 1022, 4480, 1032}, &tray, 1).explained())
		return "a taskbar on another monitor does not explain the gap";
	// A secondary taskbar on the left edge of a second monitor.
	OtherBar side {{2560, 0, 2608, 1080}, false, true};
	c = checkGranted(ABE_LEFT, right, {2608, 0, 2618, 1080}, &side, 1);
	if (c.gap != 48 || !c.explained()) return "hidden left taskbar on a second monitor explains its gap";
	return nullptr;
}

void installSafetyNets() {
	static bool installed = false;
	if (installed) return;
	installed = true;
	std::atexit(removeAll);
	SetConsoleCtrlHandler(consoleHandler, TRUE);
	gPrevFilter = SetUnhandledExceptionFilter(exceptionFilter);
	gPrevTerminate = std::set_terminate(terminateHandler);
}

} // namespace qmlhost::appbar
