// --self-test checks for traymenu.* (see runTrayMenuSelfTests in traymenu.hpp). The menus belong to
// a hidden test window on a private thread of this process; no other app's tray icon is touched.
// Custom-drawn menus are modelled by a frameless popup window whose items are exposed through
// MSAA (IAccessible: ROLE_SYSTEM_MENUITEM), which UI Automation maps to Menu/MenuItem elements,
// as it does for WinForms, Chromium and Qt menus.
#include <atomic>
#include <chrono>
#include <vector>

#include <qelapsedtimer.h>

#include <windows.h>
// windows.h first
#include <shellapi.h>
#include <oleacc.h>
#include <windowsx.h>

#include "traymenu.hpp"

namespace qmlhost::desktop {

namespace {

constexpr UINT kTestCallback = WM_APP + 77;
constexpr UINT kPopupClose = WM_APP + 78;
constexpr UINT_PTR kLateTimer = 7;

qint64 steadyMs() {
	return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

struct TestApp {
	HWND hwnd = nullptr;
	DWORD tid = 0;
	HMENU menu = nullptr;
	std::atomic<UINT> version {4};
	std::atomic<bool> returnCmd {false};
	std::atomic<bool> noMenu {false};
	std::atomic<int> lateMs {0};
	std::atomic<bool> rbuttonOnly {false}; // a v3/v4 app that opens on WM_RBUTTONUP (Spotify), not WM_CONTEXTMENU
	std::atomic<int> opens {0};
	std::atomic<int> command {0};  // WM_COMMAND id received
	std::atomic<int> returned {0}; // TPM_RETURNCMD result
	std::atomic<int> tracks {0};   // TrackPopupMenu calls that returned
	POINT at {200, 200};
	// Custom-drawn menu: 0 = TrackPopupMenu, 1 = a reused popup window (WinForms ToolStrip-like),
	// 2 = a popup created per open and destroyed on close (Chromium-like).
	std::atomic<int> custom {0};
	std::atomic<bool> stubborn {false}; // the popup ignores Escape (closed only by SW_HIDE)
	std::atomic<HWND> popup {nullptr};  // the current popup window
	std::atomic<qint64> shownAt {0};
	std::atomic<qint64> offAt {0};      // first moved off-screen after it was shown
	std::atomic<int> invoked {0};       // accDoDefaultAction id
	std::atomic<int> popupOpens {0};
};

TestApp* gApp = nullptr; // NOLINT

// ---- MSAA model of the custom popup -----------------------------------------------------------
struct AccEntry {
	const wchar_t* name;
	long role;
	long state;
	int id;
};

class TestAcc final: public IAccessible {
public:
	TestAcc(const wchar_t* name, long role, long state, int id, std::vector<AccEntry> items)
	    : name(name), role(role), state(state), id(id), items(std::move(items)), objects(this->items.size(), nullptr) {}

	HWND hwnd = nullptr;
	TestAcc* parent = nullptr;
	const wchar_t* name;
	long role;
	long state;
	int id;
	std::vector<AccEntry> items;
	std::vector<TestAcc*> objects; // child objects (submenus); null = simple element

	// IUnknown
	HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** out) override {
		if (riid == IID_IUnknown || riid == IID_IDispatch || riid == IID_IAccessible) {
			*out = static_cast<IAccessible*>(this);
			this->AddRef();
			return S_OK;
		}
		*out = nullptr;
		return E_NOINTERFACE;
	}
	ULONG STDMETHODCALLTYPE AddRef() override { return ++this->refs; }
	ULONG STDMETHODCALLTYPE Release() override {
		auto n = --this->refs;
		if (n == 0) delete this;
		return n;
	}
	// IDispatch
	HRESULT STDMETHODCALLTYPE GetTypeInfoCount(UINT* n) override {
		*n = 0;
		return S_OK;
	}
	HRESULT STDMETHODCALLTYPE GetTypeInfo(UINT, LCID, ITypeInfo**) override { return E_NOTIMPL; }
	HRESULT STDMETHODCALLTYPE GetIDsOfNames(REFIID, LPOLESTR*, UINT, LCID, DISPID*) override { return E_NOTIMPL; }
	HRESULT STDMETHODCALLTYPE Invoke(DISPID, REFIID, LCID, WORD, DISPPARAMS*, VARIANT*, EXCEPINFO*, UINT*) override { return E_NOTIMPL; }
	// IAccessible
	HRESULT STDMETHODCALLTYPE get_accParent(IDispatch** out) override {
		*out = nullptr;
		if (this->parent) return this->parent->QueryInterface(IID_IDispatch, reinterpret_cast<void**>(out));
		return AccessibleObjectFromWindow(this->hwnd, static_cast<DWORD>(OBJID_WINDOW), IID_IDispatch, reinterpret_cast<void**>(out));
	}
	HRESULT STDMETHODCALLTYPE get_accChildCount(long* n) override {
		*n = static_cast<long>(this->items.size());
		return S_OK;
	}
	HRESULT STDMETHODCALLTYPE get_accChild(VARIANT child, IDispatch** out) override {
		*out = nullptr;
		if (!this->entry(child)) return E_INVALIDARG;
		if (auto* o = this->objects[static_cast<size_t>(child.lVal - 1)]) return o->QueryInterface(IID_IDispatch, reinterpret_cast<void**>(out));
		return S_FALSE;
	}
	HRESULT STDMETHODCALLTYPE get_accName(VARIANT child, BSTR* out) override {
		*out = nullptr;
		const wchar_t* n = self(child) ? this->name : (this->entry(child) ? this->entry(child)->name : nullptr);
		if (!n) return S_FALSE;
		*out = SysAllocString(n);
		return S_OK;
	}
	HRESULT STDMETHODCALLTYPE get_accValue(VARIANT, BSTR* out) override {
		*out = nullptr;
		return S_FALSE;
	}
	HRESULT STDMETHODCALLTYPE get_accDescription(VARIANT, BSTR* out) override {
		*out = nullptr;
		return S_FALSE;
	}
	HRESULT STDMETHODCALLTYPE get_accRole(VARIANT child, VARIANT* out) override {
		out->vt = VT_I4;
		if (self(child)) out->lVal = this->role;
		else if (auto* e = this->entry(child)) out->lVal = e->role;
		else return E_INVALIDARG;
		return S_OK;
	}
	HRESULT STDMETHODCALLTYPE get_accState(VARIANT child, VARIANT* out) override {
		out->vt = VT_I4;
		if (self(child)) out->lVal = this->state;
		else if (auto* e = this->entry(child)) out->lVal = e->state | STATE_SYSTEM_FOCUSABLE;
		else return E_INVALIDARG;
		return S_OK;
	}
	HRESULT STDMETHODCALLTYPE get_accHelp(VARIANT, BSTR* out) override {
		*out = nullptr;
		return S_FALSE;
	}
	HRESULT STDMETHODCALLTYPE get_accHelpTopic(BSTR* file, VARIANT, long* topic) override {
		*file = nullptr;
		*topic = 0;
		return S_FALSE;
	}
	HRESULT STDMETHODCALLTYPE get_accKeyboardShortcut(VARIANT, BSTR* out) override {
		*out = nullptr;
		return S_FALSE;
	}
	HRESULT STDMETHODCALLTYPE get_accFocus(VARIANT* out) override {
		out->vt = VT_EMPTY;
		return S_FALSE;
	}
	HRESULT STDMETHODCALLTYPE get_accSelection(VARIANT* out) override {
		out->vt = VT_EMPTY;
		return S_FALSE;
	}
	HRESULT STDMETHODCALLTYPE get_accDefaultAction(VARIANT child, BSTR* out) override {
		*out = nullptr;
		long r = self(child) ? this->role : (this->entry(child) ? this->entry(child)->role : 0);
		if (r != ROLE_SYSTEM_MENUITEM) return S_FALSE;
		*out = SysAllocString(L"Execute");
		return S_OK;
	}
	HRESULT STDMETHODCALLTYPE accSelect(long, VARIANT) override { return E_NOTIMPL; }
	HRESULT STDMETHODCALLTYPE accLocation(long* x, long* y, long* w, long* h, VARIANT child) override {
		RECT r {};
		GetWindowRect(this->window(), &r);
		int row = !self(child) && child.vt == VT_I4 ? child.lVal - 1 : 0;
		bool whole = self(child) && !this->parent;
		*x = r.left;
		*y = r.top + row * 18;
		*w = r.right - r.left;
		*h = whole ? r.bottom - r.top : 18;
		return S_OK;
	}
	HRESULT STDMETHODCALLTYPE accNavigate(long, VARIANT, VARIANT* out) override {
		out->vt = VT_EMPTY;
		return E_NOTIMPL;
	}
	HRESULT STDMETHODCALLTYPE accHitTest(long, long, VARIANT* out) override {
		out->vt = VT_I4;
		out->lVal = CHILDID_SELF;
		return S_OK;
	}
	HRESULT STDMETHODCALLTYPE accDoDefaultAction(VARIANT child) override {
		int what = 0;
		if (self(child)) {
			what = this->id;
		} else if (auto* e = this->entry(child)) {
			if (e->role != ROLE_SYSTEM_MENUITEM || (e->state & STATE_SYSTEM_UNAVAILABLE)) return DISP_E_MEMBERNOTFOUND;
			what = e->id;
		} else {
			return E_INVALIDARG;
		}
		if (gApp) gApp->invoked = what;
		PostMessageW(this->window(), kPopupClose, 0, 0); // a menu closes after its item ran
		return S_OK;
	}
	HRESULT STDMETHODCALLTYPE put_accName(VARIANT, BSTR) override { return E_NOTIMPL; }
	HRESULT STDMETHODCALLTYPE put_accValue(VARIANT, BSTR) override { return E_NOTIMPL; }

private:
	std::atomic<ULONG> refs {1};
	static bool self(const VARIANT& child) { return child.vt == VT_I4 && child.lVal == CHILDID_SELF; }
	[[nodiscard]] HWND window() const { return this->parent ? this->parent->window() : this->hwnd; }
	const AccEntry* entry(const VARIANT& child) const {
		if (child.vt != VT_I4 || child.lVal < 1 || child.lVal > static_cast<long>(this->items.size())) return nullptr;
		return &this->items[static_cast<size_t>(child.lVal - 1)];
	}
};

TestAcc* gAcc = nullptr; // NOLINT  root of the popup (lives on the test thread)

TestAcc* buildAcc() {
	auto* root = new TestAcc(L"Test menu", ROLE_SYSTEM_MENUPOPUP, 0, 0,
	                         {{L"Play", ROLE_SYSTEM_MENUITEM, 0, 1},
	                          {nullptr, ROLE_SYSTEM_SEPARATOR, 0, 2},
	                          {L"Shuffle", ROLE_SYSTEM_MENUITEM, STATE_SYSTEM_CHECKED, 3},
	                          {L"Disabled thing", ROLE_SYSTEM_MENUITEM, STATE_SYSTEM_UNAVAILABLE, 4},
	                          {L"More", ROLE_SYSTEM_MENUITEM, STATE_SYSTEM_HASPOPUP, 5},
	                          {L"Quit\tCtrl+Q", ROLE_SYSTEM_MENUITEM, 0, 6}});
	auto* more = new TestAcc(L"More", ROLE_SYSTEM_MENUITEM, STATE_SYSTEM_HASPOPUP | STATE_SYSTEM_FOCUSABLE, 5,
	                         {{L"Alpha", ROLE_SYSTEM_MENUITEM, 0, 51}, {L"Beta", ROLE_SYSTEM_MENUITEM, 0, 52}});
	more->parent = root;
	root->objects[4] = more;
	return root;
}

constexpr wchar_t kPopupClass[] = L"QmlHost.TrayMenuTest.Popup";

HWND createPopup() {
	return CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_TOPMOST | WS_EX_NOACTIVATE, kPopupClass, L"", WS_POPUP | WS_BORDER, 300, 300, 160, 120, nullptr,
	                       nullptr, GetModuleHandleW(nullptr), nullptr);
}

LRESULT CALLBACK popupProc(HWND w, UINT m, WPARAM wp, LPARAM lp) {
	auto close = [w] {
		if (gApp && gApp->custom == 2) DestroyWindow(w);
		else ShowWindow(w, SW_HIDE);
	};
	switch (m) {
	case WM_GETOBJECT:
		if (static_cast<LONG>(lp) == OBJID_CLIENT && gAcc) return LresultFromObject(IID_IAccessible, wp, static_cast<IAccessible*>(gAcc));
		break;
	case WM_WINDOWPOSCHANGED: {
		auto* pos = reinterpret_cast<WINDOWPOS*>(lp);
		if (gApp && IsWindowVisible(w) && !(pos->flags & SWP_NOMOVE) && pos->x <= -30000 && gApp->offAt == 0) gApp->offAt = steadyMs();
		break;
	}
	case WM_KEYDOWN:
		if (wp == VK_ESCAPE && gApp && !gApp->stubborn) close();
		return 0;
	case WM_MOUSEACTIVATE: return MA_NOACTIVATE;
	default:
		if (m == kPopupClose) {
			close();
			return 0;
		}
		break;
	}
	return DefWindowProcW(w, m, wp, lp);
}

// Shown where a menu would be, without activation (like ToolStrip / Chromium menus).
void showPopup() {
	HWND p = gApp->popup;
	if (gApp->custom == 2 || !p || !IsWindow(p)) p = createPopup();
	if (!p) return;
	gApp->popup = p;
	if (gAcc) gAcc->hwnd = p;
	gApp->popupOpens++;
	gApp->offAt = 0;
	gApp->shownAt = steadyMs();
	SetWindowPos(p, HWND_TOPMOST, 300, 300, 160, 120, SWP_NOACTIVATE | SWP_SHOWWINDOW);
}

void showMenu(HWND w) {
	if (gApp->custom) {
		showPopup();
		return;
	}
	UINT flags = TPM_RIGHTBUTTON | (gApp->returnCmd ? TPM_RETURNCMD | TPM_NONOTIFY : 0);
	int cmd = static_cast<int>(TrackPopupMenuEx(gApp->menu, flags, gApp->at.x, gApp->at.y, w, nullptr));
	if (gApp->returnCmd && cmd) gApp->returned = cmd;
	gApp->tracks++;
}

LRESULT CALLBACK testProc(HWND w, UINT m, WPARAM wp, LPARAM lp) {
	if (m == kTestCallback && gApp) {
		UINT version = gApp->version;
		UINT event = version >= 4 ? LOWORD(lp) : static_cast<UINT>(lp);
		if (version >= 4) gApp->at = {GET_X_LPARAM(wp), GET_Y_LPARAM(wp)};
		UINT trigger = version >= 3 && !gApp->rbuttonOnly ? WM_CONTEXTMENU : WM_RBUTTONUP;
		if (event != trigger) return 0;
		gApp->opens++;
		if (gApp->noMenu) return 0;
		if (gApp->lateMs > 0) {
			SetTimer(w, kLateTimer, static_cast<UINT>(gApp->lateMs.load()), nullptr);
			return 0;
		}
		showMenu(w);
		return 0;
	}
	if (m == WM_TIMER && wp == kLateTimer) {
		KillTimer(w, kLateTimer);
		showMenu(w);
		return 0;
	}
	if (m == WM_COMMAND && gApp) {
		gApp->command = LOWORD(wp);
		return 0;
	}
	return DefWindowProcW(w, m, wp, lp);
}

HMENU buildMenu() {
	HMENU deeper = CreatePopupMenu();
	AppendMenuW(deeper, MF_STRING, 301, L"Deep item");
	HMENU more = CreatePopupMenu();
	AppendMenuW(more, MF_STRING, 201, L"Sub &one");
	AppendMenuW(more, MF_STRING, 202, L"Sub two");
	AppendMenuW(more, MF_POPUP, reinterpret_cast<UINT_PTR>(deeper), L"Deeper");
	HMENU menu = CreatePopupMenu();
	AppendMenuW(menu, MF_STRING, 101, L"&Open window");
	AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
	AppendMenuW(menu, MF_STRING | MF_CHECKED, 102, L"Checked item");
	AppendMenuW(menu, MF_STRING | MF_GRAYED, 103, L"Disabled item");
	MENUITEMINFOW radio {};
	radio.cbSize = sizeof(radio);
	radio.fMask = MIIM_FTYPE | MIIM_STATE | MIIM_ID | MIIM_STRING;
	radio.fType = MFT_STRING | MFT_RADIOCHECK;
	radio.fState = MFS_CHECKED;
	radio.wID = 104;
	wchar_t radioText[] = L"Radio";
	radio.dwTypeData = radioText;
	InsertMenuItemW(menu, 4, TRUE, &radio);
	AppendMenuW(menu, MF_POPUP, reinterpret_cast<UINT_PTR>(more), L"&More");
	AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
	AppendMenuW(menu, MF_STRING, 105, L"E&xit\tAlt+F4");
	return menu;
}

DWORD WINAPI testThread(void* ready) {
	CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED); // the IAccessible is called through COM
	WNDCLASSW wc {};
	wc.lpfnWndProc = testProc;
	wc.hInstance = GetModuleHandleW(nullptr);
	wc.lpszClassName = L"QmlHost.TrayMenuTest";
	RegisterClassW(&wc);
	WNDCLASSW pc {};
	pc.lpfnWndProc = popupProc;
	pc.hInstance = wc.hInstance;
	pc.hbrBackground = GetSysColorBrush(COLOR_MENU);
	pc.lpszClassName = kPopupClass;
	RegisterClassW(&pc);
	gApp->hwnd = CreateWindowExW(WS_EX_TOOLWINDOW, wc.lpszClassName, L"QmlHost tray menu test", WS_POPUP, 0, 0, 1, 1, nullptr, nullptr, wc.hInstance, nullptr);
	gApp->popup = createPopup();
	gApp->menu = buildMenu();
	gAcc = buildAcc();
	gAcc->hwnd = gApp->popup;
	SetEvent(static_cast<HANDLE>(ready));
	MSG msg;
	while (GetMessageW(&msg, nullptr, 0, 0) > 0) DispatchMessageW(&msg);
	if (HWND p = gApp->popup; p && IsWindow(p)) DestroyWindow(p);
	if (gApp->hwnd) DestroyWindow(gApp->hwnd);
	DestroyMenu(gApp->menu);
	CoDisconnectObject(static_cast<IAccessible*>(gAcc), 0);
	gAcc->Release();
	gAcc = nullptr;
	CoUninitialize();
	return 0;
}

struct MenuScan {
	DWORD pid;
	int visible = 0;
};

BOOL CALLBACK countMenus(HWND h, LPARAM lp) {
	auto* s = reinterpret_cast<MenuScan*>(lp);
	wchar_t cls[16] {};
	DWORD pid = 0;
	GetWindowThreadProcessId(h, &pid);
	if (pid == s->pid && IsWindowVisible(h) && GetClassNameW(h, cls, 16) && wcscmp(cls, L"#32768") == 0) s->visible++;
	return TRUE;
}

// No menu window of ours is visible, nothing is hidden, the test thread left menu mode.
bool nothingOpen(QString* why) {
	MenuScan scan {GetCurrentProcessId()};
	// Menus close asynchronously after the last key; give them a moment.
	for (int i = 0; i < 40; i++) {
		scan.visible = 0;
		EnumWindows(countMenus, reinterpret_cast<LPARAM>(&scan));
		GUITHREADINFO gti {};
		gti.cbSize = sizeof(gti);
		bool inMenu = GetGUIThreadInfo(gApp->tid, &gti) && (gti.flags & (GUI_INMENUMODE | GUI_POPUPMENUMODE));
		if (scan.visible == 0 && !inMenu && TrayMenuEngine::instance().hiddenMenus() == 0) return true;
		Sleep(10);
		if (i == 39) *why = QString("visible menus %1, in menu mode %2, hidden %3").arg(scan.visible).arg(inMenu).arg(TrayMenuEngine::instance().hiddenMenus());
	}
	return false;
}

QString describe(const QList<TrayMenuNode>& items) {
	QStringList parts;
	for (const auto& n: items) {
		if (n.separator) {
			parts << "-";
			continue;
		}
		QString p = n.text;
		if (!n.enabled) p += "[off]";
		if (n.checked) p += "[x]";
		if (n.radio) p += "[radio]";
		if (n.submenu) p += "{" + describe(n.children) + "}";
		parts << p;
	}
	return parts.join(", ");
}

} // namespace

void runTrayMenuSelfTests(const std::function<void(const QString&, bool, const QString&)>& check) {
	// ---- pure ---------------------------------------------------------------------------------
	{
		using M = TrayCallbackMessage;
		auto v0 = trayCallbackMessages(0, 9, TrayButton::Right, {1, 2});
		auto v3 = trayCallbackMessages(3, 9, TrayButton::Right, {1, 2});
		auto v4 = trayCallbackMessages(4, 7, TrayButton::Right, {100, -5});
		auto l4 = trayCallbackMessages(4, 7, TrayButton::Left, {100, 50});
		auto l0 = trayCallbackMessages(0, 7, TrayButton::Left, {100, 50});
		bool ok = v0 == QList<M> {{9, WM_MOUSEMOVE}, {9, WM_RBUTTONDOWN}, {9, WM_RBUTTONUP}}
		       && v3 == QList<M> {{9, WM_MOUSEMOVE}, {9, WM_RBUTTONDOWN}, {9, WM_RBUTTONUP}, {9, WM_CONTEXTMENU}}
		       && v4.size() == 4 && v4.last().wParam == 0xFFFB0064ull && v4.last().lParam == 0x0007007B
		       && v4[2].lParam == 0x00070205 && l4.last().lParam == 0x00070400 && l4.last().wParam == 0x00320064ull
		       && l0.size() == 3 && l0.last().lParam == WM_LBUTTONUP && l0.last().wParam == 7;
		check("tray callback encoding (v0-3: wParam uID / lParam message; v4: MAKEWPARAM(x,y) / MAKELPARAM(message,uID); WM_CONTEXTMENU / NIN_SELECT for v3+)",
		      ok, QString("v4 right last %1/%2").arg(v4.last().wParam, 0, 16).arg(v4.last().lParam, 0, 16));
	}
	check("tray icons that need the foreground to open their menu (Electron / Chromium)",
	      trayIconNeedsForeground("Electron_NotifyIconHostWindow") && trayIconNeedsForeground("Chrome_StatusTrayWindow")
	          && !trayIconNeedsForeground("Chrome_WidgetWin_1") && !trayIconNeedsForeground("TrayiconMessageWindow") && !trayIconNeedsForeground(""),
	      QString());
	check("tray menu text (mnemonics, && and accelerator column)",
	      trayMenuText("&Open\tCtrl+O") == "Open" && trayMenuText("Save && e&xit") == "Save & exit" && trayMenuText(" E&xit ") == "Exit"
	          && trayMenuText("&") == "",
	      trayMenuText("Save && e&xit"));
	{
		QList<TrayMenuNode> level(3);
		level[0].text = "New";
		level[1].separator = true;
		level[2].text = "Open";
		check("tray menu item re-located by position + text",
		      trayMenuLocate(level, 2, "Open") == 2 && trayMenuLocate(level, 0, "Open") == 2 && trayMenuLocate(level, 1, "New") == 0
		          && trayMenuLocate(level, 2, "Gone") == -1 && trayMenuLocate(level, 1, "") == -1,
		      QString());
	}

	// ---- live, against an in-process TrackPopupMenu window ------------------------------------
	TestApp app;
	gApp = &app;
	HANDLE ready = CreateEventW(nullptr, TRUE, FALSE, nullptr);
	HANDLE thread = CreateThread(nullptr, 0, testThread, ready, 0, &app.tid);
	WaitForSingleObject(ready, 3000);
	CloseHandle(ready);
	if (!thread || !app.hwnd) {
		check("tray menu test window", false, "could not create the test window");
		gApp = nullptr;
		return;
	}
	auto& engine = TrayMenuEngine::instance();
	auto target = [&](quint32 version) {
		TrayMenuTarget t;
		t.hwnd = reinterpret_cast<quintptr>(app.hwnd);
		t.uid = 1;
		t.callback = kTestCallback;
		t.version = version;
		t.at = QPoint(200, 200);
		return t;
	};
	auto reset = [&](quint32 version, bool returnCmd) {
		app.version = version;
		app.returnCmd = returnCmd;
		app.noMenu = false;
		app.lateMs = 0;
		app.rbuttonOnly = false;
		app.command = 0;
		app.returned = 0;
		app.opens = 0;
		app.custom = 0;
		app.stubborn = false;
		app.invoked = 0;
		app.popupOpens = 0;
	};
	// The custom popup is closed and got its own position and style back; nothing is hidden.
	auto popupDone = [&](QString* why) {
		for (int i = 0; i < 40; i++) {
			HWND p = app.popup;
			bool gone = !IsWindow(p);
			RECT r {};
			if (!gone) GetWindowRect(p, &r);
			bool layered = !gone && (GetWindowLongPtrW(p, GWL_EXSTYLE) & WS_EX_LAYERED);
			bool restored = gone || (!IsWindowVisible(p) && r.left == 300 && r.top == 300 && !layered);
			if (restored && engine.hiddenMenus() == 0) return true;
			Sleep(10);
			if (i == 39)
				*why = QString("visible %1, at %2,%3, layered %4, hidden %5")
				           .arg(!gone && IsWindowVisible(p))
				           .arg(r.left)
				           .arg(r.top)
				           .arg(layered)
				           .arg(engine.hiddenMenus());
		}
		return false;
	};
	auto hideDelay = [&] { return app.offAt ? static_cast<int>(app.offAt - app.shownAt) : -1; };
	auto parse = [&](quint32 version) {
		TrayMenuJob job;
		job.mode = TrayMenuJob::Parse;
		job.target = target(version);
		return engine.run(job);
	};
	auto activate = [&](quint32 version, QList<int> path, QStringList texts, quint32 id, bool force = false) {
		TrayMenuJob job;
		job.mode = TrayMenuJob::Activate;
		job.target = target(version);
		job.path = std::move(path);
		job.texts = std::move(texts);
		job.commandId = id;
		job.foreground = false; // never move the foreground during a self-test
		job.testForceCommand = force;
		return engine.run(job);
	};
	QString why;

	reset(4, false);
	auto p4 = parse(4);
	const auto& it = p4.items;
	bool shape = it.size() == 8 && it[0].text == "Open window" && it[0].id == 101 && it[1].separator && it[2].checked && !it[2].radio
	          && !it[3].enabled && it[4].radio && it[4].checked && it[5].submenu && it[5].text == "More" && it[5].children.size() == 3
	          && it[5].children[0].text == "Sub one" && it[5].children[2].submenu && it[5].children[2].children.size() == 1
	          && it[5].children[2].children[0].id == 301 && it[6].separator && it[7].text == "Exit" && it[7].id == 105;
	check("tray menu parse (v4): invisible #32768 read via MN_GETHMENU (nested submenu, separator, checked, radio, disabled)",
	      p4.ok && p4.nativeMenu && shape, QString("%1 in %2 ms: %3").arg(p4.detail).arg(p4.elapsedMs).arg(describe(it)));
	check("tray menu parse leaves no menu open", nothingOpen(&why) && app.command == 0, why);

	reset(0, false);
	auto p0 = parse(0);
	check("tray menu parse (v0: lParam = WM_RBUTTONUP)", p0.ok && p0.items == p4.items && app.opens == 1,
	      QString("%1 in %2 ms, opens %3").arg(p0.detail).arg(p0.elapsedMs).arg(app.opens.load()));

	reset(3, false);
	app.rbuttonOnly = true;
	auto p3 = parse(3);
	check("tray menu parse (v3 app that opens on WM_RBUTTONUP, ignores WM_CONTEXTMENU)", p3.ok && p3.items == p4.items && app.opens == 1 && nothingOpen(&why),
	      QString("%1 in %2 ms, opens %3 %4").arg(p3.detail).arg(p3.elapsedMs).arg(app.opens.load()).arg(why));

	reset(4, false);
	auto a1 = activate(4, {5, 1}, {"More", "Sub two"}, 202);
	for (int i = 0; i < 50 && app.command == 0; i++) Sleep(10);
	check("tray menu activate nested item (WM_COMMAND app): Sub two -> 202", a1.ok && !a1.viaCommand && app.command == 202,
	      QString("%1 in %2 ms, got %3").arg(a1.detail).arg(a1.elapsedMs).arg(app.command.load()));
	check("tray menu activate leaves no menu open", nothingOpen(&why), why);

	reset(4, true);
	auto a2 = activate(4, {7}, {"Exit"}, 105);
	for (int i = 0; i < 50 && app.returned == 0; i++) Sleep(10);
	check("tray menu activate (TPM_RETURNCMD app): Exit -> 105", a2.ok && !a2.viaCommand && app.returned == 105 && app.command == 0,
	      QString("%1, returned %2").arg(a2.detail).arg(app.returned.load()));

	reset(3, true);
	auto a3 = activate(3, {5, 2, 0}, {"More", "Deeper", "Deep item"}, 301);
	for (int i = 0; i < 50 && app.returned == 0; i++) Sleep(10);
	check("tray menu activate two levels deep (v3): Deep item -> 301", a3.ok && app.returned == 301,
	      QString("%1, returned %2").arg(a3.detail).arg(app.returned.load()));

	// An item added above the target since the parse: found again by its text.
	reset(4, false);
	InsertMenuW(app.menu, 0, MF_BYPOSITION | MF_STRING, 110, L"New first item");
	auto a4 = activate(4, {2}, {"Checked item"}, 102);
	for (int i = 0; i < 50 && app.command == 0; i++) Sleep(10);
	DeleteMenu(app.menu, 0, MF_BYPOSITION);
	check("tray menu activate re-locates a moved item by text", a4.ok && !a4.viaCommand && app.command == 102,
	      QString("%1, got %2").arg(a4.detail).arg(app.command.load()));

	reset(4, false);
	auto a5 = activate(4, {0}, {"Open window"}, 101, true);
	for (int i = 0; i < 50 && app.command == 0; i++) Sleep(10);
	check("tray menu WM_COMMAND fallback", a5.ok && a5.viaCommand && app.command == 101, QString("%1, got %2").arg(a5.detail).arg(app.command.load()));

	reset(4, false);
	auto a6 = activate(4, {3}, {"Disabled item"}, 103);
	Sleep(100);
	check("tray menu never runs a disabled item (no WM_COMMAND fallback either)", !a6.ok && !a6.viaCommand && app.command == 0 && nothingOpen(&why),
	      a6.detail + " " + why);

	reset(4, false);
	app.noMenu = true;
	auto n1 = parse(4);
	check("tray menu parse without a menu (custom-drawn / none): fails within the timeout", !n1.ok && !n1.nativeMenu && n1.elapsedMs < 1500 && app.opens == 1,
	      QString("%1 in %2 ms").arg(n1.detail).arg(n1.elapsedMs));

	// An app that posts itself a message and opens its menu 600 ms later is still read.
	reset(4, false);
	app.lateMs = 600;
	auto d1 = parse(4);
	check("tray menu parse of a delayed menu (TrackPopupMenu 600 ms after the click)", d1.ok && d1.items == p4.items && nothingOpen(&why),
	      QString("%1 in %2 ms %3").arg(d1.detail).arg(d1.elapsedMs).arg(why));

	reset(4, false);
	app.lateMs = 1000;
	auto l1 = parse(4);
	check("tray menu that opens after the timeout is caught and cancelled", !l1.ok && l1.late && nothingOpen(&why),
	      QString("%1 in %2 ms %3").arg(l1.detail).arg(l1.elapsedMs).arg(why));

	// ---- custom-drawn menus through UI Automation ---------------------------------------------
	const QString customShape = "Play, -, Shuffle[x], Disabled thing[off], More{Alpha, Beta}, Quit";
	reset(4, false);
	app.custom = 1;
	auto c1 = parse(4);
	check("tray menu parse of a custom-drawn popup through UI Automation (items, separator, checked, disabled, submenu)",
	      c1.ok && c1.viaUia && c1.customWindow && !c1.nativeMenu && describe(c1.items) == customShape,
	      QString("%1 in %2 ms: %3").arg(c1.detail).arg(c1.elapsedMs).arg(describe(c1.items)));
	int c1Delay = hideDelay();
	check("custom popup moved off-screen within 50 ms of being shown, then closed with its position and style restored",
	      c1Delay >= 0 && c1Delay <= 50 && popupDone(&why) && app.invoked == 0, QString("hidden after %1 ms %2").arg(c1Delay).arg(why));

	reset(4, false);
	app.custom = 1;
	auto c2 = activate(4, {4, 1}, {"More", "Beta"}, 0);
	for (int i = 0; i < 50 && app.invoked == 0; i++) Sleep(10);
	check("tray menu activate in a custom popup (UIA): More > Beta", c2.ok && c2.viaUia && app.invoked == 52 && popupDone(&why),
	      QString("%1 in %2 ms, invoked %3 %4").arg(c2.detail).arg(c2.elapsedMs).arg(app.invoked.load()).arg(why));

	reset(4, false);
	app.custom = 1;
	auto c3 = activate(4, {5}, {"Quit"}, 0);
	for (int i = 0; i < 50 && app.invoked == 0; i++) Sleep(10);
	check("tray menu activate in a custom popup (UIA): Quit", c3.ok && app.invoked == 6 && popupDone(&why),
	      QString("%1, invoked %2 %3").arg(c3.detail).arg(app.invoked.load()).arg(why));

	reset(4, false);
	app.custom = 1;
	auto c4 = activate(4, {3}, {"Disabled thing"}, 0);
	Sleep(50);
	check("tray menu never runs a disabled custom item", !c4.ok && app.invoked == 0 && popupDone(&why), c4.detail + " " + why);

	// Chromium-like: a new popup window per open, destroyed on close.
	reset(4, false);
	app.custom = 2;
	auto c5 = parse(4);
	int c5Delay = hideDelay();
	check("tray menu parse of a freshly created custom popup (Chromium-like), hidden within 50 ms",
	      c5.ok && c5.viaUia && describe(c5.items) == customShape && c5Delay >= 0 && c5Delay <= 50 && popupDone(&why),
	      QString("%1 in %2 ms, hidden after %3 ms %4").arg(c5.detail).arg(c5.elapsedMs).arg(c5Delay).arg(why));

	// Hide race: the popup is created 600 ms after the click and is still hidden at once.
	reset(4, false);
	app.custom = 2;
	app.lateMs = 600;
	auto c6 = parse(4);
	int c6Delay = hideDelay();
	check("tray menu: a custom popup created 600 ms late is hidden within 50 ms and read",
	      c6.ok && c6.viaUia && c6Delay >= 0 && c6Delay <= 50 && popupDone(&why),
	      QString("%1 in %2 ms, hidden after %3 ms %4").arg(c6.detail).arg(c6.elapsedMs).arg(c6Delay).arg(why));

	// A popup that ignores Escape is closed by the later steps (SW_HIDE) and still restored.
	reset(4, false);
	app.custom = 1;
	app.stubborn = true;
	auto c7 = parse(4);
	check("tray menu: a custom popup that ignores Escape is closed anyway (nothing stays visible, position restored)",
	      c7.ok && popupDone(&why), QString("%1 in %2 ms %3").arg(c7.detail).arg(c7.elapsedMs).arg(why));
	reset(4, false);

	{
		auto saved = qgetenv("QMLHOST_TRAY_NATIVE_FALLBACK");
		bool had = qEnvironmentVariableIsSet("QMLHOST_TRAY_NATIVE_FALLBACK");
		qunsetenv("QMLHOST_TRAY_NATIVE_FALLBACK");
		bool off = !trayNativeFallback();
		qputenv("QMLHOST_TRAY_NATIVE_FALLBACK", "1");
		bool on = trayNativeFallback();
		if (had) qputenv("QMLHOST_TRAY_NATIVE_FALLBACK", saved);
		else qunsetenv("QMLHOST_TRAY_NATIVE_FALLBACK");
		check("tray: the app's own menu is never shown visibly unless QMLHOST_TRAY_NATIVE_FALLBACK=1", off && on, QString());
	}

	check("tray menu: nothing hidden or open after all sessions, watchdog idle", nothingOpen(&why) && engine.watchdogFires() == 0 && app.tracks >= 6,
	      QString("%1 TrackPopupMenu calls; %2").arg(app.tracks.load()).arg(why));

	PostThreadMessageW(app.tid, WM_QUIT, 0, 0);
	WaitForSingleObject(thread, 2000);
	CloseHandle(thread);
	gApp = nullptr;
}

} // namespace qmlhost::desktop
