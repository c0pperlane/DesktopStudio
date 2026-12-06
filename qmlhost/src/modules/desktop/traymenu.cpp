#include "traymenu.hpp"

#include <atomic>
#include <chrono>
#include <future>
#include <mutex>
#include <string>
#include <vector>

#include <qcoreapplication.h>
#include <qelapsedtimer.h>

#include <windows.h>
// windows.h first
#include <shellapi.h>
#include <tlhelp32.h>

#include "common.hpp"
#include "traymenu_uia.hpp"

namespace qmlhost::desktop {

bool trayNativeFallback() { return qEnvironmentVariable("QMLHOST_TRAY_NATIVE_FALLBACK").trimmed() == "1"; }

bool trayIconNeedsForeground(const QString& windowClass) {
	// Electron shell/browser/ui/win/notify_icon.cc PopUpContextMenu and Chromium's StatusIconWin:
	// "if (!SetForegroundWindow(window_)) return;" before the menu runner starts.
	return windowClass.compare("Electron_NotifyIconHostWindow", Qt::CaseInsensitive) == 0
	    || windowClass.compare("Chrome_StatusTrayWindow", Qt::CaseInsensitive) == 0;
}

// ---- pure helpers -----------------------------------------------------------------------------
QList<TrayCallbackMessage> trayCallbackMessages(quint32 version, quint32 uid, TrayButton button, QPoint at) {
	auto encode = [&](UINT event) {
		TrayCallbackMessage m;
		if (version >= 4) {
			m.wParam = static_cast<quint64>(MAKEWPARAM(static_cast<WORD>(static_cast<short>(at.x())), static_cast<WORD>(static_cast<short>(at.y()))));
			m.lParam = static_cast<qint64>(static_cast<LONG>(MAKELPARAM(static_cast<WORD>(event), static_cast<WORD>(uid))));
		} else {
			m.wParam = uid;
			m.lParam = static_cast<qint64>(event);
		}
		return m;
	};
	QList<TrayCallbackMessage> out {encode(WM_MOUSEMOVE)};
	switch (button) {
	case TrayButton::Right:
		out << encode(WM_RBUTTONDOWN) << encode(WM_RBUTTONUP);
		if (version >= 3) out << encode(WM_CONTEXTMENU);
		break;
	case TrayButton::Middle: out << encode(WM_MBUTTONDOWN) << encode(WM_MBUTTONUP); break;
	case TrayButton::Left:
	default:
		out << encode(WM_LBUTTONDOWN) << encode(WM_LBUTTONUP);
		if (version >= 3) out << encode(NIN_SELECT);
		break;
	}
	return out;
}

QString trayMenuText(const QString& raw) {
	auto text = raw;
	auto tab = text.indexOf('\t');
	if (tab >= 0) text.truncate(tab);
	QString out;
	out.reserve(text.size());
	for (qsizetype i = 0; i < text.size(); i++) {
		if (text[i] == '&') {
			if (i + 1 < text.size() && text[i + 1] == '&') {
				out += '&';
				i++;
			}
			continue;
		}
		out += text[i];
	}
	return out.trimmed();
}

int trayMenuLocate(const QList<TrayMenuNode>& level, int index, const QString& text) {
	if (index >= 0 && index < level.size() && !level[index].separator && (text.isEmpty() || level[index].text == text)) return index;
	if (text.isEmpty()) return -1;
	for (int i = 0; i < level.size(); i++)
		if (!level[i].separator && level[i].text == text) return i;
	return -1;
}

// ---- engine internals ---------------------------------------------------------------------------
namespace {

constexpr UINT kMnGetHMenu = 0x01E1;
constexpr UINT kMnOpenHierarchy = 0x01E3;
constexpr UINT kMnSelectItem = 0x01E5;
constexpr UINT kMnCancelMenus = 0x01E6;
constexpr UINT kMnButtonDown = 0x01ED;
constexpr UINT kMnButtonUp = 0x01EF;
constexpr UINT kMnDblClk = 0x01F1;
constexpr UINT kJobMessage = WM_APP + 0x51;
constexpr ULONG_PTR kInjectTag = 0x51484B44; // desktop/winkeys.hpp: ignored by our keyboard hook

struct MenuWin {
	HWND hwnd = nullptr;
	LONG_PTR exStyle = 0;
	bool hidden = false;
	bool done = false; // cancelled (lingering watch ignores it)
};

// A custom-drawn popup of the app (not #32768), kept off-screen at alpha 0 while it is open.
struct PopupWin {
	HWND hwnd = nullptr;
	RECT orig {};          // its last on-screen position (put back once it is closed)
	bool haveOrig = false;
	LONG_PTR exStyle = 0;
	bool layered = false; // we added WS_EX_LAYERED (alpha 0)
	bool hidden = false;
	bool done = false;
};

struct Session {
	DWORD pid = 0;
	std::vector<DWORD> menuPids; // processes whose windows count: the owner, its children, same exe
	bool hide = true;            // hide #32768 menus
	bool hideCustom = true;      // hide other new popups (off once an item runs: its windows are the app's)
	std::vector<MenuWin> menus;
	std::vector<PopupWin> popups;
	int hides = 0;            // windows hidden so far (lingering watch)
	std::vector<HWND> before; // visible top-level windows of the app at the start
	std::vector<HWND> others; // other (non-popup) windows of the app shown during the session
	std::shared_ptr<uia::Op> uiaOp;
};

Session* gSession = nullptr; // engine thread only

struct HiddenRec {
	HWND hwnd = nullptr;
	bool custom = false;
	RECT orig {};
	bool haveOrig = false;
	LONG_PTR exStyle = 0;
	bool layered = false;
};

std::mutex gHiddenLock;            // NOLINT
std::vector<HiddenRec> gHidden;    // NOLINT  hidden by us and not yet closed (watchdog)
std::atomic<qint64> gJobStart {0}; // NOLINT  steady ms of the running job, 0 = idle
std::atomic<int> gWatchdogFires {0};
std::atomic<bool> gStop {false};
constexpr qint64 kWatchdogMs = 5000;

qint64 nowMs() { return uia::nowMs(); }

void forgetHidden(HWND h) {
	std::lock_guard lock(gHiddenLock);
	std::erase_if(gHidden, [h](const HiddenRec& r) { return r.hwnd == h; });
}

bool isMenuWindow(HWND h) {
	wchar_t cls[16] {};
	return h && GetClassNameW(h, cls, 16) > 0 && wcscmp(cls, L"#32768") == 0;
}

DWORD pidOf(HWND h) {
	DWORD pid = 0;
	GetWindowThreadProcessId(h, &pid);
	return pid;
}

template <typename V, typename T>
bool contains(const V& v, const T& x) {
	for (const auto& i: v)
		if (i == x) return true;
	return false;
}

std::wstring imageOf(DWORD pid) {
	std::wstring out;
	if (HANDLE p = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid)) {
		wchar_t buf[MAX_PATH * 2];
		DWORD size = MAX_PATH * 2;
		if (QueryFullProcessImageNameW(p, 0, buf, &size)) out.assign(buf, size);
		CloseHandle(p);
	}
	return out;
}

// The icon's process plus the processes that may open its menu for it: its descendants (a helper
// that owns the menu) and other processes of the same exe (multi-process apps whose tray window
// lives in one process and the menu in another). Explorer never counts.
std::vector<DWORD> menuProcesses(DWORD pid) {
	std::vector<DWORD> out {pid};
	HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
	if (snap == INVALID_HANDLE_VALUE) return out;
	struct Proc {
		DWORD pid, parent;
	};
	std::vector<Proc> all;
	PROCESSENTRY32W e {};
	e.dwSize = sizeof(e);
	for (BOOL more = Process32FirstW(snap, &e); more; more = Process32NextW(snap, &e))
		all.push_back({e.th32ProcessID, e.th32ParentProcessID});
	CloseHandle(snap);
	DWORD shell = 0;
	if (HWND tray = FindWindowW(L"Shell_TrayWnd", nullptr)) GetWindowThreadProcessId(tray, &shell);
	for (size_t i = 0; i < out.size() && out.size() < 64; i++)
		for (const auto& p: all)
			if (p.parent == out[i] && p.pid != shell && p.pid != out[i] && !contains(out, p.pid)) out.push_back(p.pid);
	auto image = imageOf(pid);
	if (!image.empty()) {
		for (const auto& p: all) {
			if (out.size() >= 64) break;
			if (p.pid == shell || contains(out, p.pid)) continue;
			auto other = imageOf(p.pid);
			if (!other.empty() && _wcsicmp(other.c_str(), image.c_str()) == 0) out.push_back(p.pid);
		}
	}
	return out;
}

void hideMenu(MenuWin& m) {
	m.exStyle = GetWindowLongPtrW(m.hwnd, GWL_EXSTYLE);
	SetWindowLongPtrW(m.hwnd, GWL_EXSTYLE, m.exStyle | WS_EX_LAYERED | WS_EX_TRANSPARENT);
	SetLayeredWindowAttributes(m.hwnd, 0, 0, LWA_ALPHA);
	SetWindowPos(m.hwnd, nullptr, -32000, -32000, 0, 0,
	             SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOOWNERZORDER | SWP_ASYNCWINDOWPOS);
	m.hidden = true;
	HiddenRec rec;
	rec.hwnd = m.hwnd;
	std::lock_guard lock(gHiddenLock);
	gHidden.push_back(rec);
}

// Back to the window's own style (still off-screen) before it closes.
void unhideMenu(MenuWin& m) {
	if (!m.hidden) return;
	if (IsWindow(m.hwnd)) {
		SetLayeredWindowAttributes(m.hwnd, 0, 255, LWA_ALPHA);
		SetWindowLongPtrW(m.hwnd, GWL_EXSTYLE, m.exStyle);
	}
	m.hidden = false;
	forgetHidden(m.hwnd);
}

// A window that may be a custom-drawn menu: a top-level popup without a frame (menus, drop-downs,
// flyouts). App windows (caption or sizing frame) and IME windows are never touched.
bool isPopupCandidate(HWND h) {
	auto style = GetWindowLongPtrW(h, GWL_STYLE);
	if ((style & WS_CHILD) || !(style & WS_POPUP) || (style & WS_THICKFRAME) || (style & WS_CAPTION) == WS_CAPTION) return false;
	wchar_t cls[32] {};
	GetClassNameW(h, cls, 32);
	return wcscmp(cls, L"IME") != 0 && wcscmp(cls, L"MSCTFIME UI") != 0 && wcscmp(cls, L"#32768") != 0;
}

constexpr UINT kOffscreenFlags = SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOOWNERZORDER | SWP_NOSENDCHANGING | SWP_NOREDRAW | SWP_ASYNCWINDOWPOS;

// Off-screen first (works for every window), then alpha 0 where the window allows a layered
// style (not for windows that draw through UpdateLayeredWindow). Re-applied when the app moves it.
void hidePopup(PopupWin& p) {
	RECT r {};
	GetWindowRect(p.hwnd, &r);
	if (r.left > -30000) {
		SetWindowPos(p.hwnd, nullptr, -32000, -32000, 0, 0, kOffscreenFlags);
		p.orig = r;
		p.haveOrig = true;
	}
	if (!p.hidden) {
		p.exStyle = GetWindowLongPtrW(p.hwnd, GWL_EXSTYLE);
		p.layered = false;
		if (!(p.exStyle & WS_EX_LAYERED)) {
			SetWindowLongPtrW(p.hwnd, GWL_EXSTYLE, p.exStyle | WS_EX_LAYERED | WS_EX_TRANSPARENT);
			p.layered = SetLayeredWindowAttributes(p.hwnd, 0, 0, LWA_ALPHA) != FALSE;
			if (!p.layered) SetWindowLongPtrW(p.hwnd, GWL_EXSTYLE, p.exStyle);
		}
		p.hidden = true;
	}
	std::lock_guard lock(gHiddenLock);
	for (auto& rec: gHidden)
		if (rec.hwnd == p.hwnd) {
			rec.orig = p.orig;
			rec.haveOrig = p.haveOrig;
			return;
		}
	gHidden.push_back({p.hwnd, true, p.orig, p.haveOrig, p.exStyle, p.layered});
}

// The popup is closed: its own style and position back, so the app finds it as it left it.
void unhidePopup(PopupWin& p) {
	if (!p.hidden) return;
	if (IsWindow(p.hwnd) && !IsWindowVisible(p.hwnd)) {
		if (p.layered) {
			SetLayeredWindowAttributes(p.hwnd, 0, 255, LWA_ALPHA);
			SetWindowLongPtrW(p.hwnd, GWL_EXSTYLE, p.exStyle);
		}
		if (p.haveOrig) SetWindowPos(p.hwnd, nullptr, p.orig.left, p.orig.top, 0, 0, kOffscreenFlags & ~SWP_NOREDRAW);
	}
	// Still visible (it could not be closed): it stays off-screen at alpha 0.
	if (IsWindow(p.hwnd) && IsWindowVisible(p.hwnd)) return;
	p.hidden = false;
	forgetHidden(p.hwnd);
}

void noteWindow(HWND h) {
	auto* s = gSession;
	if (!s || !h || !IsWindow(h)) return;
	DWORD owner = pidOf(h);
	if (!contains(s->menuPids, owner)) return;
	if (isMenuWindow(h)) {
		for (const auto& m: s->menus)
			if (m.hwnd == h) return;
		MenuWin m;
		m.hwnd = h;
		if (s->hide) {
			hideMenu(m);
			s->hides++;
		}
		s->menus.push_back(m);
		return;
	}
	if (GetAncestor(h, GA_ROOT) != h || !IsWindowVisible(h)) return;
	if (contains(s->before, h)) return;
	bool hideNew = s->hideCustom && !(s->uiaOp && s->uiaOp->invoking);
	for (auto& p: s->popups) {
		if (p.hwnd != h) continue;
		if (hideNew || (p.hidden && !p.done)) {
			if (p.done) s->hides++; // shown again after it closed
			p.done = false;
			hidePopup(p);
		}
		return;
	}
	if (hideNew && isPopupCandidate(h)) {
		PopupWin p;
		p.hwnd = h;
		hidePopup(p);
		s->popups.push_back(p);
		s->hides++;
		uia::addPopup(h);
		return;
	}
	if (owner == s->pid && !contains(s->others, h)) s->others.push_back(h);
}

void CALLBACK winEventProc(HWINEVENTHOOK, DWORD event, HWND hwnd, LONG idObject, LONG idChild, DWORD, DWORD) {
	if (!hwnd) return;
	if (event == EVENT_SYSTEM_MENUPOPUPSTART
	    || ((event == EVENT_OBJECT_CREATE || event == EVENT_OBJECT_SHOW || event == EVENT_OBJECT_LOCATIONCHANGE) && idObject == OBJID_WINDOW
	        && idChild == CHILDID_SELF))
		noteWindow(hwnd);
}

// Hooks on every process that may open the menu, installed before the click. More than 8
// processes: one global hook each (noteWindow filters).
std::vector<HWINEVENTHOOK> installHooks(const Session& s) {
	std::vector<HWINEVENTHOOK> out;
	auto add = [&](DWORD lo, DWORD hi, DWORD pid) {
		if (auto* h = SetWinEventHook(lo, hi, nullptr, winEventProc, pid, 0, WINEVENT_OUTOFCONTEXT)) out.push_back(h);
	};
	std::vector<DWORD> pids = s.menuPids.size() <= 8 ? s.menuPids : std::vector<DWORD> {0};
	for (DWORD pid: pids) {
		add(EVENT_SYSTEM_MENUPOPUPSTART, EVENT_SYSTEM_MENUPOPUPSTART, pid);
		add(EVENT_OBJECT_CREATE, EVENT_OBJECT_SHOW, pid);
		add(EVENT_OBJECT_LOCATIONCHANGE, EVENT_OBJECT_LOCATIONCHANGE, pid);
	}
	return out;
}

BOOL CALLBACK scanProc(HWND h, LPARAM) {
	if (IsWindowVisible(h)) noteWindow(h);
	return TRUE;
}

void scan() { EnumWindows(scanProc, 0); }

struct BeforeScan {
	DWORD pid;
	std::vector<HWND>* windows;
	const std::vector<DWORD>* menuPids = nullptr;
	bool menuOpen = false;
};

BOOL CALLBACK beforeProc(HWND h, LPARAM lp) {
	auto* b = reinterpret_cast<BeforeScan*>(lp);
	if (!IsWindowVisible(h)) return TRUE;
	DWORD owner = pidOf(h);
	bool ours = owner == b->pid || (b->menuPids && contains(*b->menuPids, owner));
	if (isMenuWindow(h)) {
		if (ours) b->menuOpen = true;
	} else if (ours && GetAncestor(h, GA_ROOT) == h) {
		b->windows->push_back(h);
	}
	return TRUE;
}

std::vector<MSG> gDeferred; // NOLINT  jobs queued while a session runs (engine thread only)

void pumpOnce(int waitMs) {
	MsgWaitForMultipleObjectsEx(0, nullptr, static_cast<DWORD>(waitMs), QS_ALLINPUT, MWMO_INPUTAVAILABLE);
	MSG msg;
	while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
		if (msg.message == kJobMessage) {
			gDeferred.push_back(msg); // runs after this session
			continue;
		}
		if (msg.message == WM_QUIT) {
			gStop = true;
			PostQuitMessage(static_cast<int>(msg.wParam));
			break;
		}
		DispatchMessageW(&msg);
	}
}

// Pumps (WinEvent callbacks arrive here) until `cond` or `ms` elapsed; rescans every 15 ms.
template <typename F>
bool pumpUntil(F cond, int ms) {
	auto deadline = nowMs() + ms;
	auto nextScan = 0LL;
	while (true) {
		if (cond()) return true;
		auto now = nowMs();
		if (now >= deadline) return cond();
		if (now >= nextScan && gSession) {
			scan();
			nextScan = now + 15;
			if (cond()) return true;
		}
		pumpOnce(static_cast<int>(std::min<qint64>(5, deadline - now)));
	}
}

std::vector<MenuWin*> liveMenus(Session& s) {
	std::vector<MenuWin*> out;
	for (auto& m: s.menus)
		if (!m.done && IsWindow(m.hwnd) && IsWindowVisible(m.hwnd)) out.push_back(&m);
	return out;
}

bool threadInMenu(DWORD tid) {
	GUITHREADINFO gti {};
	gti.cbSize = sizeof(gti);
	return tid && GetGUIThreadInfo(tid, &gti) && (gti.flags & (GUI_INMENUMODE | GUI_POPUPMENUMODE));
}

HWND menuOwnerOf(HWND menuWindow) {
	GUITHREADINFO gti {};
	gti.cbSize = sizeof(gti);
	DWORD tid = GetWindowThreadProcessId(menuWindow, nullptr);
	if (tid && GetGUIThreadInfo(tid, &gti)) return gti.hwndMenuOwner;
	return nullptr;
}

void postKey(HWND h, UINT vk) {
	auto scan = MapVirtualKeyW(vk, MAPVK_VK_TO_VSC);
	PostMessageW(h, WM_KEYDOWN, vk, static_cast<LPARAM>(1 | (scan << 16)));
	PostMessageW(h, WM_KEYUP, vk, static_cast<LPARAM>(0xC0000001u | (scan << 16)));
}

// Closes every menu of the session; true when none is left.
bool cancelMenus(Session& s) {
	DWORD tid = 0;
	for (auto& m: s.menus)
		if (!tid && IsWindow(m.hwnd)) tid = GetWindowThreadProcessId(m.hwnd, nullptr);
	for (int attempt = 0; attempt < 6; attempt++) {
		auto live = liveMenus(s);
		if (live.empty() && !threadInMenu(tid)) break;
		if (!live.empty()) {
			HWND deepest = live.back()->hwnd;
			if (attempt == 0) {
				for (size_t i = 0; i < live.size(); i++) postKey(deepest, VK_ESCAPE);
			} else if (attempt == 1) {
				if (HWND owner = menuOwnerOf(deepest)) PostMessageW(owner, WM_CANCELMODE, 0, 0);
				postKey(deepest, VK_ESCAPE);
			} else {
				DWORD_PTR r = 0;
				SendMessageTimeoutW(live.front()->hwnd, kMnCancelMenus, 0, 0, SMTO_ABORTIFHUNG, 100, &r);
				postKey(deepest, VK_ESCAPE);
			}
		} else if (tid) {
			// In menu mode without a visible window of ours (closing): nudge the owner once.
			GUITHREADINFO gti {};
			gti.cbSize = sizeof(gti);
			if (GetGUIThreadInfo(tid, &gti) && gti.hwndMenuOwner) PostMessageW(gti.hwndMenuOwner, WM_CANCELMODE, 0, 0);
		}
		pumpUntil([&] { return liveMenus(s).empty() && !threadInMenu(tid); }, 60);
	}
	for (auto& m: s.menus) {
		unhideMenu(m);
		m.done = true;
	}
	return liveMenus(s).empty();
}

std::vector<PopupWin*> livePopups(Session& s) {
	std::vector<PopupWin*> out;
	for (auto& p: s.popups)
		if (!p.done && IsWindow(p.hwnd) && IsWindowVisible(p.hwnd)) out.push_back(&p);
	return out;
}

// Closes every custom popup of the session (they stay invisible meanwhile): Escape (one per
// open level), then WM_CANCELMODE to it and its owner (capture lost closes Chromium and ToolStrip
// menus), then WM_ACTIVATE inactive, then SW_HIDE. Then styles and positions go back.
bool dismissPopups(Session& s) {
	for (int attempt = 0; attempt < 4; attempt++) {
		auto live = livePopups(s);
		if (live.empty()) break;
		for (auto it = live.rbegin(); it != live.rend(); ++it) {
			HWND h = (*it)->hwnd;
			switch (attempt) {
			case 0: postKey(h, VK_ESCAPE); break;
			case 1:
				PostMessageW(h, WM_CANCELMODE, 0, 0);
				if (HWND owner = GetWindow(h, GW_OWNER)) PostMessageW(owner, WM_CANCELMODE, 0, 0);
				postKey(h, VK_ESCAPE);
				break;
			case 2: PostMessageW(h, WM_ACTIVATE, MAKEWPARAM(WA_INACTIVE, 0), 0); break;
			default: ShowWindowAsync(h, SW_HIDE); break;
			}
		}
		pumpUntil([&] { return livePopups(s).empty(); }, attempt == 0 ? 150 : 120);
	}
	bool clean = livePopups(s).empty();
	for (auto& p: s.popups) {
		unhidePopup(p);
		p.done = true;
	}
	return clean;
}

// A late menu or popup (after the timeout or a second one opened by a duplicate message): hide
// and close.
bool lingerWatch(Session& s, int ms) {
	bool caught = false;
	auto deadline = nowMs() + ms;
	while (nowMs() < deadline) {
		int known = s.hides;
		pumpUntil([&] { return s.hides > known; }, static_cast<int>(deadline - nowMs()));
		if (s.hides > known) {
			caught = true;
			if (!s.menus.empty()) cancelMenus(s);
			dismissPopups(s);
		}
	}
	return caught;
}

// A lone tagged Alt release (no press, so no menu bar opens; our keyboard hook ignores it) makes
// this process the last input provider, which lifts the foreground lock for it.
void liftForegroundLock() {
	INPUT in {};
	in.type = INPUT_KEYBOARD;
	in.ki.wVk = VK_MENU;
	in.ki.dwFlags = KEYEVENTF_KEYUP;
	in.ki.dwExtraInfo = kInjectTag;
	SendInput(1, &in, sizeof(in));
}

// Lets `pid` take the foreground itself (AllowSetForegroundWindow only works while we may set
// it ourselves: the foreground lock is lifted once when it is refused).
bool grantForeground(DWORD pid, bool mayLift) {
	if (AllowSetForegroundWindow(pid)) return true;
	if (!mayLift) return false;
	liftForegroundLock();
	return AllowSetForegroundWindow(pid) != FALSE;
}

// The foreground back to where the user was, when the app took it during the session.
void restoreForeground(Session& s, HWND prev) {
	HWND fg = GetForegroundWindow();
	if (!prev || !IsWindow(prev) || fg == prev) return;
	if (fg && !contains(s.menuPids, pidOf(fg))) return; // the user moved on: leave it
	if (SetForegroundWindow(prev) && GetForegroundWindow() == prev) return;
	DWORD fgThread = fg ? GetWindowThreadProcessId(fg, nullptr) : 0;
	DWORD self = GetCurrentThreadId();
	bool attached = fgThread && fgThread != self && AttachThreadInput(self, fgThread, TRUE);
	SetForegroundWindow(prev);
	if (attached) AttachThreadInput(self, fgThread, FALSE);
	if (GetForegroundWindow() == prev) return;
	liftForegroundLock();
	SetForegroundWindow(prev);
}

void closeOthers(Session& s) {
	for (HWND h: s.others)
		if (IsWindow(h) && IsWindowVisible(h)) postKey(h, VK_ESCAPE);
}

// The app's window in front, as Explorer does before a right click (TrackPopupMenu menus need a
// foreground owner to close properly), then the app may take the foreground itself.
void giveForeground(HWND target, DWORD pid) {
	HWND root = GetAncestor(target, GA_ROOT);
	bool topLevel = root == target && GetAncestor(target, GA_PARENT) == GetDesktopWindow();
	if (topLevel && GetForegroundWindow() != target) {
		if (!SetForegroundWindow(target) || GetForegroundWindow() != target) {
			HWND fg = GetForegroundWindow();
			DWORD fgThread = fg ? GetWindowThreadProcessId(fg, nullptr) : 0;
			DWORD self = GetCurrentThreadId();
			bool attached = fgThread && fgThread != self && AttachThreadInput(fgThread, self, TRUE);
			SetForegroundWindow(target);
			if (attached) AttachThreadInput(fgThread, self, FALSE);
			if (GetForegroundWindow() != target) {
				liftForegroundLock();
				SetForegroundWindow(target);
			}
		}
	}
	grantForeground(pid ? pid : ASFW_ANY, true);
}

QString classOf(HWND h) {
	wchar_t cls[64] {};
	int n = GetClassNameW(h, cls, 64);
	return n > 0 ? QString::fromWCharArray(cls, n) : QString();
}

QList<TrayMenuNode> readMenu(HMENU menu, int depth) {
	QList<TrayMenuNode> out;
	int count = GetMenuItemCount(menu);
	if (count <= 0) return out;
	count = std::min(count, 128);
	for (int i = 0; i < count; i++) {
		TrayMenuNode node;
		MENUITEMINFOW mii {};
		mii.cbSize = sizeof(mii);
		mii.fMask = MIIM_FTYPE | MIIM_STATE | MIIM_ID | MIIM_SUBMENU | MIIM_STRING;
		if (!GetMenuItemInfoW(menu, static_cast<UINT>(i), TRUE, &mii)) {
			node.ownerDraw = true; // keep positions aligned with the live menu
			node.enabled = false;
			out << node;
			continue;
		}
		node.separator = (mii.fType & MFT_SEPARATOR) != 0;
		node.ownerDraw = (mii.fType & (MFT_OWNERDRAW | MFT_BITMAP)) != 0;
		node.enabled = (mii.fState & (MFS_DISABLED | MFS_GRAYED)) == 0;
		node.checked = (mii.fState & MFS_CHECKED) != 0;
		node.radio = (mii.fType & MFT_RADIOCHECK) != 0;
		node.id = mii.wID;
		if (!node.separator && mii.cch > 0) {
			std::wstring buf(mii.cch + 1, L'\0');
			MENUITEMINFOW text {};
			text.cbSize = sizeof(text);
			text.fMask = MIIM_STRING;
			text.dwTypeData = buf.data();
			text.cch = mii.cch + 1;
			if (GetMenuItemInfoW(menu, static_cast<UINT>(i), TRUE, &text))
				node.text = trayMenuText(QString::fromWCharArray(buf.c_str(), static_cast<qsizetype>(text.cch)));
		}
		if (mii.hSubMenu) {
			node.submenu = true;
			if (depth < 4) node.children = readMenu(mii.hSubMenu, depth + 1);
		}
		out << node;
	}
	return out;
}

HMENU menuOf(HWND menuWindow) {
	DWORD_PTR r = 0;
	if (!SendMessageTimeoutW(menuWindow, kMnGetHMenu, 0, 0, SMTO_ABORTIFHUNG, 200, &r)) return nullptr;
	auto* h = reinterpret_cast<HMENU>(r);
	return IsMenu(h) ? h : nullptr;
}

int hilited(HMENU menu) {
	int count = GetMenuItemCount(menu);
	for (int i = 0; i < count; i++)
		if (GetMenuState(menu, static_cast<UINT>(i), MF_BYPOSITION) & MF_HILITE) return i;
	return -1;
}

// Highlights item `index` of the live menu: MN_SELECTITEM, else arrow keys, verified via MF_HILITE.
bool selectItem(HWND menuWindow, HMENU menu, int index, QString* how) {
	DWORD_PTR r = 0;
	SendMessageTimeoutW(menuWindow, kMnSelectItem, static_cast<WPARAM>(index), 0, SMTO_ABORTIFHUNG, 150, &r);
	if (pumpUntil([&] { return hilited(menu) == index; }, 80)) {
		*how = "MN_SELECTITEM";
		return true;
	}
	int count = GetMenuItemCount(menu);
	int prev = hilited(menu);
	for (int step = 0; step < count + 2; step++) {
		postKey(menuWindow, VK_DOWN);
		pumpUntil([&] { return hilited(menu) != prev; }, 100);
		prev = hilited(menu);
		if (prev == index) {
			*how = QString("%1 x Down").arg(step + 1);
			return true;
		}
	}
	return false;
}

bool navigate(Session& s, const TrayMenuJob& job, HWND menuWindow, QString* detail, bool* refused) {
	HMENU menu = menuOf(menuWindow);
	QStringList hows;
	for (qsizetype depth = 0; depth < job.path.size(); depth++) {
		if (!menu) {
			*detail = "no HMENU at level " + QString::number(depth);
			return false;
		}
		auto level = readMenu(menu, 4); // this level only (depth 4 skips the children)
		int index = trayMenuLocate(level, job.path[depth], job.texts.value(depth));
		if (index < 0) {
			*detail = QString("\"%1\" not found at level %2").arg(job.texts.value(depth)).arg(depth);
			return false;
		}
		if (!level[index].enabled) {
			*refused = true;
			*detail = QString("\"%1\" is disabled").arg(level[index].text);
			return false;
		}
		QString how;
		if (!selectItem(menuWindow, menu, index, &how)) {
			*detail = QString("could not select \"%1\"").arg(level[index].text);
			return false;
		}
		hows << how;
		bool last = depth == job.path.size() - 1;
		if (last) {
			if (level[index].submenu) {
				*detail = "target is a submenu";
				return false;
			}
			s.hideCustom = false; // what the item opens is the app's, not the menu
			postKey(menuWindow, VK_RETURN);
			if (!pumpUntil([&] { return liveMenus(s).empty(); }, 180)) {
				DWORD_PTR r = 0;
				SendMessageTimeoutW(menuWindow, kMnSelectItem, static_cast<WPARAM>(index), 0, SMTO_ABORTIFHUNG, 100, &r);
				PostMessageW(menuWindow, kMnButtonDown, static_cast<WPARAM>(index), 0);
				PostMessageW(menuWindow, kMnButtonUp, static_cast<WPARAM>(index), 0);
				if (!pumpUntil([&] { return liveMenus(s).empty(); }, 180)) {
					PostMessageW(menuWindow, kMnDblClk, static_cast<WPARAM>(index), 0);
				}
			}
			*detail = "selected via " + hows.join(", ");
			return true;
		}
		if (!level[index].submenu) {
			*detail = QString("\"%1\" has no submenu").arg(level[index].text);
			return false;
		}
		size_t known = s.menus.size();
		postKey(menuWindow, VK_RIGHT);
		if (!pumpUntil([&] { return s.menus.size() > known; }, 250)) {
			DWORD_PTR r = 0;
			SendMessageTimeoutW(menuWindow, kMnOpenHierarchy, 0, 0, SMTO_ABORTIFHUNG, 150, &r);
			if (!pumpUntil([&] { return s.menus.size() > known; }, 250)) {
				*detail = QString("submenu \"%1\" did not open").arg(level[index].text);
				return false;
			}
		}
		menuWindow = s.menus.back().hwnd;
		menu = menuOf(menuWindow);
	}
	*detail = "empty path";
	return false;
}

TrayMenuResult runJob(const TrayMenuJob& job) {
	TrayMenuResult r;
	QElapsedTimer timer;
	timer.start();
	auto finish = [&](bool ok, const QString& detail) {
		r.ok = ok;
		if (r.detail.isEmpty()) r.detail = detail;
		else if (!detail.isEmpty()) r.detail = detail + "; " + r.detail;
		r.elapsedMs = static_cast<int>(timer.elapsed());
		return r;
	};
	HWND target = reinterpret_cast<HWND>(job.target.hwnd);
	if (!job.target.callback || !IsWindow(target)) return finish(false, "icon window is gone");
	DWORD pid = pidOf(target);
	if (!pid) return finish(false, "icon window has no process");

	Session s;
	s.pid = pid;
	s.menuPids = menuProcesses(pid);
	s.hide = job.mode != TrayMenuJob::Show;
	s.hideCustom = s.hide;
	BeforeScan before {pid, &s.before, &s.menuPids};
	EnumWindows(beforeProc, reinterpret_cast<LPARAM>(&before));
	if (before.menuOpen && job.mode != TrayMenuJob::Show) return finish(false, "a menu of the app is already open");

	if (job.delayMs > 0) pumpUntil([] { return false; }, job.delayMs);

	// Hooks first: whatever the click opens is caught (and hidden) from its first event.
	uia::clearPopups();
	gSession = &s;
	auto hooks = installHooks(s);
	auto unhook = [&] {
		for (auto* h: hooks) UnhookWinEvent(h);
		hooks.clear();
		gSession = nullptr;
		uia::clearPopups();
	};
	HWND prevForeground = GetForegroundWindow();
	if (job.mode != TrayMenuJob::Parse && job.foreground) giveForeground(target, pid);
	// Parse: an app that opens its menu only once its own SetForegroundWindow succeeded (Electron,
	// Chromium) is allowed to take the foreground; it is put back afterwards. The grant is renewed
	// while we wait (user input in between may drop it before the app's UI thread gets there).
	bool grant = job.mode == TrayMenuJob::Parse && (job.grantForeground || trayIconNeedsForeground(classOf(target)));
	if (grant) r.foregroundGranted = grantForeground(pid, true);

	bool posted = true;
	for (const auto& m: trayCallbackMessages(job.target.version, job.target.uid, TrayButton::Right, job.target.at))
		posted = PostMessageW(target, job.target.callback, static_cast<WPARAM>(m.wParam), static_cast<LPARAM>(m.lParam)) && posted;
	if (!posted) {
		unhook();
		return finish(false, "could not post the callback message");
	}

	auto nextGrant = nowMs() + 100;
	int lifts = 0;
	bool found = pumpUntil(
	    [&] {
		    if (grant && nowMs() >= nextGrant) {
			    nextGrant = nowMs() + 100;
			    if (!grantForeground(pid, lifts < 2)) lifts++;
			    else r.foregroundGranted = true;
		    }
		    return !s.menus.empty() || !livePopups(s).empty();
	    },
	    job.timeoutMs);
	if (grant) {
		auto note = r.foregroundGranted ? QString("foreground granted") : QString("foreground refused by Windows");
		r.detail = r.detail.isEmpty() ? note : r.detail + "; " + note;
	}
	// A popup first (a tooltip, a shadow window) may precede a real #32768 menu.
	if (found && s.menus.empty()) pumpUntil([&] { return !s.menus.empty(); }, 60);
	if (job.mode == TrayMenuJob::Show) {
		r.nativeMenu = !s.menus.empty();
		r.customWindow = s.menus.empty() && !s.others.empty();
		unhook();
		return finish(true, r.nativeMenu ? "native menu shown" : (r.customWindow ? "app window shown" : "no menu window seen"));
	}
	if (!found) {
		// Nothing at all, or slow: watch a little longer so a late menu never stays open
		// invisibly (it is hidden and closed like any other).
		r.late = lingerWatch(s, 300);
		r.nativeMenu = r.late && !s.menus.empty();
		r.customWindow = !s.popups.empty();
		if (!s.others.empty() && job.mode == TrayMenuJob::Parse) closeOthers(s);
		dismissPopups(s);
		if (job.mode == TrayMenuJob::Parse) restoreForeground(s, prevForeground);
		unhook();
		return finish(false, r.late ? "menu appeared after the timeout (cancelled)" : "no menu opened");
	}

	bool ok = false;
	bool refused = false;
	QString detail;
	if (s.menus.empty()) {
		// ---- custom-drawn menu: UI Automation on the invisible popup --------------------------
		r.customWindow = true;
		auto op = std::make_shared<uia::Op>();
		op->kind = job.mode == TrayMenuJob::Parse ? uia::Op::Parse : uia::Op::Activate;
		op->path = job.path;
		op->texts = job.texts;
		op->deadline = nowMs() + job.uiaBudgetMs;
		s.uiaOp = op;
		uia::start(op);
		bool done = pumpUntil([&] { return op->done.load(); }, job.uiaBudgetMs + 400);
		if (!done) op->cancel = true;
		if (job.mode == TrayMenuJob::Parse) {
			if (done) r.items = op->items;
			bool readable = false;
			for (const auto& n: r.items) readable = readable || (!n.separator && !n.text.isEmpty());
			ok = done && op->ok && readable;
			detail = done ? op->detail : "UI Automation timed out";
		} else {
			// An item that ran but whose handler is still busy (a modal dialog) counts as run.
			ok = done ? op->ok : op->invoking.load();
			refused = done && op->refused;
			detail = done ? op->detail : (ok ? "ran via UI Automation (the app is still busy)" : "UI Automation timed out");
			if (op->invoking) pumpUntil([&] { return livePopups(s).empty(); }, 400); // closes itself after the item ran
		}
		r.viaUia = ok;
		if (!dismissPopups(s)) detail += "; WARNING popup still open after dismiss (hidden)";
		if (!s.menus.empty()) cancelMenus(s);
		if (job.mode == TrayMenuJob::Parse) lingerWatch(s, 200);
		if (job.mode == TrayMenuJob::Parse || !ok) restoreForeground(s, prevForeground);
		unhook();
		return finish(ok, detail);
	}

	// ---- #32768 menu ------------------------------------------------------------------------
	r.nativeMenu = true;
	HWND menuWindow = s.menus.front().hwnd;
	HWND owner = menuOwnerOf(menuWindow);
	HMENU menu = menuOf(menuWindow);
	if (!menu) {
		detail = "MN_GETHMENU failed";
	} else if (job.mode == TrayMenuJob::Parse) {
		r.items = readMenu(menu, 0);
		bool readable = false;
		for (const auto& n: r.items) readable = readable || (!n.separator && !n.text.isEmpty());
		ok = readable;
		detail = readable ? QString("%1 item(s)").arg(r.items.size()) : "owner-drawn menu (no readable text)";
	} else if (job.testForceCommand) {
		detail = "forced WM_COMMAND fallback";
	} else {
		ok = navigate(s, job, menuWindow, &detail, &refused);
		if (ok) {
			bool closed = pumpUntil([&] { return liveMenus(s).empty(); }, 500);
			if (!closed) {
				ok = false;
				detail += "; menu stayed open after Enter";
			}
		}
	}
	bool clean = cancelMenus(s);
	if (!clean) detail += "; WARNING menu still open after cancel";
	if (job.mode == TrayMenuJob::Activate && !ok && !refused && job.commandId) {
		HWND to = owner && IsWindow(owner) ? owner : target;
		s.hideCustom = false;
		if (PostMessageW(to, WM_COMMAND, MAKEWPARAM(job.commandId, 0), 0)) {
			r.viaCommand = true;
			detail += QString("; WM_COMMAND %1 posted").arg(job.commandId);
			ok = true;
		}
	}
	// A duplicate message (WM_RBUTTONUP and WM_CONTEXTMENU both handled) can open a second menu.
	if (job.mode == TrayMenuJob::Parse || !r.viaCommand) lingerWatch(s, job.mode == TrayMenuJob::Parse ? 200 : 120);
	dismissPopups(s);
	if (job.mode == TrayMenuJob::Parse) restoreForeground(s, prevForeground);
	unhook();
	return finish(ok, detail);
}

struct Pending {
	TrayMenuJob job;
	std::function<void(TrayMenuResult)> done;
};

DWORD WINAPI engineThread(void* ready) {
	MSG msg;
	PeekMessageW(&msg, nullptr, WM_USER, WM_USER, PM_NOREMOVE); // create the queue
	SetEvent(static_cast<HANDLE>(ready));
	while (true) {
		if (!gDeferred.empty()) {
			msg = gDeferred.front();
			gDeferred.erase(gDeferred.begin());
		} else if (GetMessageW(&msg, nullptr, 0, 0) <= 0) {
			break;
		}
		if (msg.message == kJobMessage) {
			auto* p = reinterpret_cast<Pending*>(msg.lParam);
			TrayMenuResult result;
			if (gStop) {
				result.detail = "engine stopping";
			} else {
				gJobStart = nowMs();
				result = runJob(p->job);
				gJobStart = 0;
			}
			if (p->done) p->done(std::move(result));
			delete p;
			continue;
		}
		DispatchMessageW(&msg);
	}
	// Drain jobs queued behind the quit.
	for (const auto& m: gDeferred) PostThreadMessageW(GetCurrentThreadId(), m.message, m.wParam, m.lParam);
	gDeferred.clear();
	while (PeekMessageW(&msg, nullptr, kJobMessage, kJobMessage, PM_REMOVE)) {
		auto* p = reinterpret_cast<Pending*>(msg.lParam);
		if (p->done) p->done(TrayMenuResult {});
		delete p;
	}
	return 0;
}

// Independent of the engine thread: if a session runs too long, close every window it hid.
DWORD WINAPI watchdogThread(void*) {
	while (!gStop) {
		Sleep(250);
		auto start = gJobStart.load();
		if (!start || nowMs() - start < kWatchdogMs) continue;
		std::vector<HiddenRec> hidden;
		{
			std::lock_guard lock(gHiddenLock);
			hidden = gHidden;
		}
		if (hidden.empty()) continue;
		gWatchdogFires++;
		for (const auto& rec: hidden) {
			HWND h = rec.hwnd;
			if (!IsWindow(h)) {
				forgetHidden(h);
				continue;
			}
			if (!rec.custom) {
				SetLayeredWindowAttributes(h, 0, 255, LWA_ALPHA); // still off-screen
				postKey(h, VK_ESCAPE);
				DWORD_PTR r = 0;
				SendMessageTimeoutW(h, kMnCancelMenus, 0, 0, SMTO_ABORTIFHUNG, 100, &r);
				continue;
			}
			// A custom popup: closed for good, then its style and position back.
			postKey(h, VK_ESCAPE);
			PostMessageW(h, WM_CANCELMODE, 0, 0);
			ShowWindowAsync(h, SW_HIDE);
			for (int i = 0; i < 20 && IsWindowVisible(h); i++) Sleep(10);
			if (IsWindowVisible(h)) continue;
			if (rec.layered) {
				SetLayeredWindowAttributes(h, 0, 255, LWA_ALPHA);
				SetWindowLongPtrW(h, GWL_EXSTYLE, rec.exStyle);
			}
			if (rec.haveOrig) SetWindowPos(h, nullptr, rec.orig.left, rec.orig.top, 0, 0, kOffscreenFlags & ~SWP_NOREDRAW);
			forgetHidden(h);
		}
		qCWarning(logDesktop) << "systemtray: menu watchdog closed" << hidden.size() << "hidden menu window(s)";
	}
	return 0;
}

TrayMenuEngine* gEngine = nullptr; // NOLINT

} // namespace

// ---- engine -----------------------------------------------------------------------------------
TrayMenuEngine& TrayMenuEngine::instance() {
	if (!gEngine) {
		gEngine = new TrayMenuEngine();
		gEngine->start();
	}
	return *gEngine;
}

TrayMenuEngine::TrayMenuEngine() = default;

void TrayMenuEngine::start() {
	HANDLE ready = CreateEventW(nullptr, TRUE, FALSE, nullptr);
	DWORD tid = 0;
	HANDLE thread = CreateThread(nullptr, 0, engineThread, ready, 0, &tid);
	if (thread) {
		WaitForSingleObject(ready, 3000);
		CloseHandle(thread);
		this->threadId = tid;
	}
	CloseHandle(ready);
	if (HANDLE dog = CreateThread(nullptr, 0, watchdogThread, nullptr, 0, nullptr)) CloseHandle(dog);
	if (QCoreApplication::instance()) onShutdown(QCoreApplication::instance(), [] { TrayMenuEngine::instance().shutdown(); });
}

void TrayMenuEngine::submit(TrayMenuJob job, std::function<void(TrayMenuResult)> done) {
	if (renderMode() || gStop || !this->threadId) {
		if (done) {
			TrayMenuResult r;
			r.detail = renderMode() ? "tray menus are not opened in --render mode" : "engine not running";
			done(r);
		}
		return;
	}
	auto* p = new Pending {std::move(job), std::move(done)};
	if (!PostThreadMessageW(this->threadId, kJobMessage, 0, reinterpret_cast<LPARAM>(p))) {
		if (p->done) p->done(TrayMenuResult {});
		delete p;
	}
}

TrayMenuResult TrayMenuEngine::run(const TrayMenuJob& job, int waitMs) {
	auto promise = std::make_shared<std::promise<TrayMenuResult>>();
	auto future = promise->get_future();
	this->submit(job, [promise](TrayMenuResult r) { promise->set_value(std::move(r)); });
	if (future.wait_for(std::chrono::milliseconds(waitMs)) != std::future_status::ready) {
		TrayMenuResult r;
		r.detail = "timed out waiting for the engine";
		return r;
	}
	return future.get();
}

int TrayMenuEngine::hiddenMenus() const {
	std::lock_guard lock(gHiddenLock);
	return static_cast<int>(gHidden.size());
}

int TrayMenuEngine::watchdogFires() const { return gWatchdogFires; }

void TrayMenuEngine::shutdown() {
	if (gStop.exchange(true)) return;
	if (this->threadId) PostThreadMessageW(this->threadId, WM_QUIT, 0, 0);
}

} // namespace qmlhost::desktop
