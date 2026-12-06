#include "mousehook.hpp"

namespace qmlhost::wm {

namespace {
constexpr UINT kApplyMsg = WM_APP + 0x70;
constexpr UINT kQuitMsg = WM_APP + 0x71;
constexpr UINT kReinstallMsg = WM_APP + 0x72;

std::atomic<HANDLE> gThreadReady {nullptr};

bool winHeld() { return (GetAsyncKeyState(VK_LWIN) & 0x8000) || (GetAsyncKeyState(VK_RWIN) & 0x8000); }
} // namespace

MouseDragHook& MouseDragHook::instance() {
	static MouseDragHook h;
	return h;
}

void MouseDragHook::ensureThread() {
	if (this->thread) return;
	HANDLE ready = CreateEventW(nullptr, TRUE, FALSE, nullptr);
	gThreadReady.store(ready, std::memory_order_release);
	this->thread = CreateThread(nullptr, 0, &MouseDragHook::threadMain, this, 0, &this->threadId);
	if (this->thread && ready) WaitForSingleObject(ready, INFINITE);
	gThreadReady.store(nullptr, std::memory_order_release);
	if (ready) CloseHandle(ready);
}

DWORD WINAPI MouseDragHook::threadMain(LPVOID raw) {
	auto* self = static_cast<MouseDragHook*>(raw);
	MSG msg;
	PeekMessageW(&msg, nullptr, 0, 0, PM_NOREMOVE); // create the queue
	self->apply(); // keep WH_MOUSE_LL stably installed for the lifetime of the hook thread
	if (HANDLE ready = gThreadReady.load(std::memory_order_acquire)) SetEvent(ready);
	while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
		if (msg.message == kApplyMsg) {
			self->apply();
			continue;
		}
		if (msg.message == kQuitMsg) break;
		if (msg.message == kReinstallMsg) {
			if (self->hook) UnhookWindowsHookEx(self->hook);
			self->hook = nullptr;
			self->apply();
			continue;
		}
		DispatchMessageW(&msg);
	}
	if (self->hook) UnhookWindowsHookEx(self->hook);
	self->hook = nullptr;
	self->installed.store(false);
	return 0;
}

void MouseDragHook::apply() {
	if (!this->hook) {
		this->hook = SetWindowsHookExW(WH_MOUSE_LL, &MouseDragHook::proc, GetModuleHandleW(nullptr), 0);
		this->lastEvent.store(GetTickCount());
	}
	this->installed.store(this->hook != nullptr);
}

void MouseDragHook::reinstall() {
	this->hoverPending.store(false);
	if (!this->thread) return;
	PostThreadMessageW(this->threadId, kReinstallMsg, 0, 0);
}

void MouseDragHook::setArmed(bool on) {
	this->armed.store(on, std::memory_order_release);
	if (on) this->ensureThread();
}

void MouseDragHook::setHover(bool on) {
	this->hover.store(on, std::memory_order_release);
	this->hoverPending.store(false, std::memory_order_release);
	if (on) this->ensureThread();
}

void MouseDragHook::shutdown() {
	this->armed.store(false, std::memory_order_release);
	this->hover.store(false, std::memory_order_release);
	this->dragButton.store(-1, std::memory_order_release);
	if (!this->thread) return;
	PostThreadMessageW(this->threadId, kQuitMsg, 0, 0);
	WaitForSingleObject(this->thread, 1000);
	CloseHandle(this->thread);
	this->thread = nullptr;
	this->threadId = 0;
}

POINT MouseDragHook::latest() const { return POINT {this->lastX.load(), this->lastY.load()}; }

LRESULT CALLBACK MouseDragHook::proc(int code, WPARAM wp, LPARAM lp) {
	auto& self = instance();
	if (code != HC_ACTION) return CallNextHookEx(nullptr, code, wp, lp);
	const bool isHover = self.hover.load(std::memory_order_acquire);
	const bool isArmed = self.armed.load(std::memory_order_acquire);
	int drag = self.dragButton.load(std::memory_order_acquire);
	if (!isHover && !isArmed && drag < 0) return CallNextHookEx(nullptr, code, wp, lp);

	const auto* m = reinterpret_cast<const MSLLHOOKSTRUCT*>(lp);
	HWND notify = self.notify.load();
	self.lastEvent.store(GetTickCount());
	if (wp == WM_MOUSEMOVE && isHover && notify && drag < 0 && !self.hoverPending.exchange(true)) {
		// A failed post would leave the flag set and hover reports off for good.
		if (!PostMessageW(notify, HoverMsg, 0, 0)) self.hoverPending.store(false);
	}
	if (m->flags & LLMHF_INJECTED) return CallNextHookEx(nullptr, code, wp, lp);
	auto pos = MAKELPARAM(static_cast<short>(m->pt.x), static_cast<short>(m->pt.y));
	if (drag < 0 && isArmed && (wp == WM_LBUTTONDOWN || wp == WM_RBUTTONDOWN) && notify && winHeld()) {
		HWND under = WindowFromPoint(m->pt);
		HWND root = under ? GetAncestor(under, GA_ROOT) : nullptr;
		if (root && self.isManaged && self.isManaged(root)) {
			int button = wp == WM_LBUTTONDOWN ? 0 : 1;
			self.dragButton.store(button);
			self.lastX.store(m->pt.x);
			self.lastY.store(m->pt.y);
			PostMessageW(notify, StartMsg, button, pos);
			return 1;
		}
	}
	if (drag >= 0) {
		if (wp == WM_MOUSEMOVE) {
			self.lastX.store(m->pt.x);
			self.lastY.store(m->pt.y);
			if (notify && !self.movePending.exchange(true)) PostMessageW(notify, MoveMsg, drag, pos);
			return CallNextHookEx(nullptr, code, wp, lp);
		}
		bool up = (drag == 0 && wp == WM_LBUTTONUP) || (drag == 1 && wp == WM_RBUTTONUP);
		if (up) {
			self.dragButton.store(-1);
			self.lastX.store(m->pt.x);
			self.lastY.store(m->pt.y);
			if (notify) PostMessageW(notify, EndMsg, drag, pos);
			return 1;
		}
		// The other button while dragging: swallow (no stray clicks into the app).
		if (wp == WM_LBUTTONDOWN || wp == WM_RBUTTONDOWN || wp == WM_LBUTTONUP || wp == WM_RBUTTONUP) return 1;
	}
	return CallNextHookEx(nullptr, code, wp, lp);
}

} // namespace qmlhost::wm
