#pragma once
// WH_MOUSE_LL for Win+drag on its own thread, installed only while Win is held (or a drag is
// still in progress). Button presses with Win held on a managed window are swallowed and
// reported to `notifyWindow` (GUI thread): WM_APP+0x61 start (wParam 0 = left, 1 = right,
// lParam = MAKELPARAM(x, y)), +0x62 move (position in latest()), +0x63 end.
// With setHover(true) (focus follows mouse) the hook stays installed and every pointer movement
// posts +0x64 (coalesced until hoverHandled()); it never swallows anything for that.

#include <atomic>
#include <functional>

#include <windows.h>

namespace qmlhost::wm {

class MouseDragHook {
public:
	enum : UINT { StartMsg = WM_APP + 0x61, MoveMsg = WM_APP + 0x62, EndMsg = WM_APP + 0x63, HoverMsg = WM_APP + 0x64 };

	static MouseDragHook& instance();

	// Thread-safe: called on the hook thread to decide whether a press starts a drag.
	std::function<bool(HWND root)> isManaged;

	void setNotifyWindow(HWND hwnd) { this->notify.store(hwnd); }
	// Win held (true) / released (false). The hook stays until a running drag ends.
	void setArmed(bool armed);
	// Report pointer movement (focus follows mouse).
	void setHover(bool on);
	void hoverHandled() { this->hoverPending.store(false); }
	// Windows removes a low-level hook silently after a callback timeout (a stalled machine):
	// reinstall it (hook thread), and forget a pending hover report that may never arrive.
	void reinstall();
	[[nodiscard]] bool hookInstalled() const { return this->installed.load(); }
	[[nodiscard]] DWORD lastEventTick() const { return this->lastEvent.load(); }
	void shutdown();
	POINT latest() const;
	void moveHandled() { this->movePending.store(false); }

private:
	MouseDragHook() = default;
	void ensureThread();
	static DWORD WINAPI threadMain(LPVOID);
	static LRESULT CALLBACK proc(int code, WPARAM wp, LPARAM lp);
	void apply();

	std::atomic<HWND> notify {nullptr};
	std::atomic<bool> armed {false};
	std::atomic<int> dragButton {-1};
	std::atomic<bool> movePending {false};
	std::atomic<bool> hover {false};
	std::atomic<bool> hoverPending {false};
	std::atomic<long> lastX {0}, lastY {0};
	std::atomic<bool> installed {false};
	std::atomic<DWORD> lastEvent {0}; // GetTickCount of the newest event the hook saw
	HANDLE thread = nullptr;
	DWORD threadId = 0;
	HHOOK hook = nullptr; // hook thread only
};

} // namespace qmlhost::wm
