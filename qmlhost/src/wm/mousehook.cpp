#include "mousehook.hpp"

namespace qmlhost::wm {

namespace {
constexpr UINT kApplyMsg = WM_APP + 0x70;
constexpr UINT kQuitMsg = WM_APP + 0x71;
constexpr UINT kReinstallMsg = WM_APP + 0x72;

bool winHeld() { return (GetAsyncKeyState(VK_LWIN) & 0x8000) || (GetAsyncKeyState(VK_RWIN) & 0x8000); }
} // namespace

MouseDragHook& MouseDragHook::instance() {
	static MouseDragHook h;
	return h;
}

void MouseDragHook::ensureThread() {
	if (this->thread) return;
	this->thread = CreateThread(nullptr, 0, &MouseDragHook::threadMain, this, 0, &this->threadId);
}

DWORD WINAPI MouseDragHook::threadMain(LPVOID raw) {
	auto* self = static_cast<MouseDragHook*>(raw);
	MSG msg;
	PeekMessageW(&msg, nullptr, 0, 0, PM_NOREMOVE); // create the queue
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
	bool want = this->armed.load() || this->dragButton.load() >= 0 || this->hover.load();
	if (want && !this->hook) {
		this->hook = SetWindowsHookExW(WH_MOUSE_LL, &MouseDragHook::proc, GetModuleHandleW(nullptr), 0);
		this->lastEvent.store(GetTickCount());
	} else if (!want && this->hook) {
		UnhookWindowsHookEx(this->hook);
		this->hook = nullptr;
	}
	this->installed.store(this->hook != nullptr);
}

void MouseDragHook::reinstall() {
	this->hoverPending.store(false);
	if (!this->thread) return;
	PostThreadMessageW(this->threadId, kReinstallMsg, 0, 0);
}

void MouseDragHook::setArmed(bool on) {
	this->armed.store(on);
	this->ensureThread();
	// The thread's queue may not exist yet right after CreateThread: retry briefly.
	for (int i = 0; i < 50 && !PostThreadMessageW(this->threadId, kApplyMsg, 0, 0); i++) Sleep(1);
}

void MouseDragHook::setHover(bool on) {
	this->hover.store(on);
	this->hoverPending.store(false);
	this->ensureThread();
	for (int i = 0; i < 50 && !PostThreadMessageW(this->threadId, kApplyMsg, 0, 0); i++) Sleep(1);
}

void MouseDragHook::shutdown() {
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
	const auto* m = reinterpret_cast<const MSLLHOOKSTRUCT*>(lp);
	HWND notify = self.notify.load();
	self.lastEvent.store(GetTickCount());
	if (wp == WM_MOUSEMOVE && self.hover.load() && notify && self.dragButton.load() < 0 && !self.hoverPending.exchange(true)) {
		// A failed post would leave the flag set and hover reports off for good.
		if (!PostMessageW(notify, HoverMsg, 0, 0)) self.hoverPending.store(false);
	}
	if (m->flags & LLMHF_INJECTED) return CallNextHookEx(nullptr, code, wp, lp);
	int drag = self.dragButton.load();
	auto pos = MAKELPARAM(static_cast<short>(m->pt.x), static_cast<short>(m->pt.y));
	if (drag < 0 && (wp == WM_LBUTTONDOWN || wp == WM_RBUTTONDOWN) && notify && winHeld()) {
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
			if (!self.armed.load() && !self.hover.load()) PostThreadMessageW(GetCurrentThreadId(), kApplyMsg, 0, 0);
			return 1;
		}
		// The other button while dragging: swallow (no stray clicks into the app).
		if (wp == WM_LBUTTONDOWN || wp == WM_RBUTTONDOWN || wp == WM_LBUTTONUP || wp == WM_RBUTTONUP) return 1;
	}
	return CallNextHookEx(nullptr, code, wp, lp);
}

} // namespace qmlhost::wm
