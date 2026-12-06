#pragma once
// Keyboard and screen-reader access to the bars, the dock and widgets.
//
// UI Automation: every tile answers WM_GETOBJECT with a fragment root. A Running apps strip exposes
// one Button per app group, a tray or System area one Button per icon (and its status and clock
// sections); other widgets are a single Button named after what they show. Invoke presses the item
// exactly as a click does. The calls are loaded from UIAutomationCore.dll at run time.
//
// Keyboard: Win+Alt+D (or the fallback chord in barKeys.hotkeyName) moves the keyboard into the dock
// (or the top bar when there is no dock) on the display with the foreground window. Left/Right
// (Up/Down on a vertical dock), Home/End and Tab move between items; Enter or Space presses one;
// Shift+F10 or the Menu key opens its menu; Esc returns to the window that had the keyboard before.
// Ctrl+Shift+Left/Right (Up/Down) moves the focused widget itself one place along the bar.
// The focused item is outlined with a focus ring.

namespace BarAccess
{
struct Api
{
    using ReturnRaw = LRESULT(WINAPI *)(HWND, WPARAM, LPARAM, IRawElementProviderSimple *);
    using HostFromHwnd = HRESULT(WINAPI *)(HWND, IRawElementProviderSimple **);
    using RaiseEvent = HRESULT(WINAPI *)(IRawElementProviderSimple *, EVENTID);
    using RaiseStructure = HRESULT(WINAPI *)(IRawElementProviderSimple *, StructureChangeType, int *, int);
    using Listening = BOOL(WINAPI *)();
    using Disconnect = HRESULT(WINAPI *)(IRawElementProviderSimple *);
    ReturnRaw returnRaw = nullptr;
    HostFromHwnd hostFromHwnd = nullptr;
    RaiseEvent raiseEvent = nullptr;
    RaiseStructure raiseStructure = nullptr;
    Listening listening = nullptr;
    Disconnect disconnect = nullptr;
    static Api &get()
    {
        static Api api = [] {
            Api a;
            HMODULE core = LoadLibraryExW(L"UIAutomationCore.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
            if (!core) return a;
            a.returnRaw = reinterpret_cast<ReturnRaw>(GetProcAddress(core, "UiaReturnRawElementProvider"));
            a.hostFromHwnd = reinterpret_cast<HostFromHwnd>(GetProcAddress(core, "UiaHostProviderFromHwnd"));
            a.raiseEvent = reinterpret_cast<RaiseEvent>(GetProcAddress(core, "UiaRaiseAutomationEvent"));
            a.raiseStructure = reinterpret_cast<RaiseStructure>(GetProcAddress(core, "UiaRaiseStructureChangedEvent"));
            a.listening = reinterpret_cast<Listening>(GetProcAddress(core, "UiaClientsAreListening"));
            a.disconnect = reinterpret_cast<Disconnect>(GetProcAddress(core, "UiaDisconnectProvider"));
            return a;
        }();
        return api;
    }
    bool ready() const { return returnRaw && hostFromHwnd; }
    bool clients() const { return listening && listening(); }
};

// One pressable part of a tile, in client pixels.
struct Item
{
    RECT client{};
    std::wstring name, status;
};

inline Tile *tileOf(HWND window)
{
    if (!window || !IsWindow(window) || classname(window) != TileClass) return nullptr;
    return reinterpret_cast<Tile *>(GetWindowLongPtrW(window, GWLP_USERDATA));
}

inline bool container(const Tile &t)
{
    return t.w.type == "tasks" || trayHost(t.w);
}

inline std::wstring tileName(const Tile &t)
{
    const auto &type = t.w.type;
    if (type == "tasks") return L"Running apps";
    if (type == "tray") return L"Notification area";
    if (type == "spacer") return L"Spacer";
    if (type == "visualizer") return L"Audio visualizer";
    std::wstring name = t.accessibleName;
    while (!name.empty() && name.back() == L' ') name.pop_back();
    if (!name.empty()) return name;
    return wide(type);
}

// The pressable parts of a tile; empty for a widget that is pressed as a whole.
inline std::vector<Item> items(const Tile &t)
{
    std::vector<Item> list;
    if (t.screen >= monitors.size()) return list;
    if (t.w.type == "tasks")
    {
        auto groups = tileGroups(tasks, t.w, t.screen);
        if (groups.empty()) return list;
        TaskButtonLayout layout(t, int(groups.size()));
        const int shown = std::min(int(groups.size()), layout.grid.shown);
        for (int i = 0; i < shown; ++i)
        {
            Item item;
            item.client = layout.cell(i);
            if (i == shown - 1 && int(groups.size()) > shown)
            {
                item.name = L"More apps, " + std::to_wstring(groups.size() - size_t(shown) + 1) + L" more";
            }
            else
            {
                const auto &group = groups[size_t(i)];
                item.name = taskAppName(group.front());
                if (group.size() > 1) item.name += L", " + std::to_wstring(group.size()) + L" windows";
                else if (!group.front().title.empty() && group.front().title != item.name)
                    item.name += L", " + group.front().title;
                if (taskGroupActive(group, lastApp)) item.status = L"Active";
                else if (std::all_of(group.begin(), group.end(), [](const Task &w) { return w.minimized; }))
                    item.status = L"Minimized";
            }
            list.push_back(std::move(item));
        }
        return list;
    }
    if (trayHost(t.w))
    {
        for (size_t i = 0; i < t.trayCells.size(); ++i)
        {
            if (IsRectEmpty(&t.trayCells[i])) continue;
            Item item;
            item.client = t.trayCells[i];
            if (i == 0) item.name = L"Show hidden icons";
            else if (i - 1 < t.trayShown.size())
            {
                const auto &icon = t.trayShown[i - 1];
                item.name = icon.tip.empty() ? trayBaseName(icon.path) : icon.tip;
            }
            else continue;
            list.push_back(std::move(item));
        }
        if (!IsRectEmpty(&t.areaCluster)) list.push_back({t.areaCluster, L"Quick settings: network, volume and battery", {}});
        if (!IsRectEmpty(&t.areaClock)) list.push_back({t.areaClock, L"Clock, " + clockText(false) + L", notifications", {}});
    }
    return list;
}

inline RECT screenRect(const Tile &t, RECT client)
{
    POINT a{client.left, client.top}, b{client.right, client.bottom};
    ClientToScreen(t.hwnd, &a);
    ClientToScreen(t.hwnd, &b);
    return {a.x, a.y, b.x, b.y};
}
inline POINT centerOf(const Tile &t, int item)
{
    if (item >= 0)
    {
        auto list = items(t);
        if (size_t(item) < list.size())
        {
            auto r = screenRect(t, list[size_t(item)].client);
            return {(r.left + r.right) / 2, (r.top + r.bottom) / 2};
        }
    }
    RECT r{};
    GetWindowRect(t.hwnd, &r);
    if (IsRectEmpty(&r)) r = t.rect;
    return {(r.left + r.right) / 2, (r.top + r.bottom) / 2};
}

// Posted to a tile so a press requested through UI Automation or the keyboard runs from the
// tile's own message loop, never inside an automation call. wParam: item index, or -1 for the tile.
constexpr UINT InvokeItem = WM_APP + 143;
constexpr UINT MenuItem = WM_APP + 144;

inline VARIANT text(const std::wstring &s)
{
    VARIANT v{};
    v.vt = VT_BSTR;
    v.bstrVal = SysAllocString(s.c_str());
    return v;
}
inline VARIANT number(int n)
{
    VARIANT v{};
    v.vt = VT_I4;
    v.lVal = n;
    return v;
}
inline VARIANT flag(bool b)
{
    VARIANT v{};
    v.vt = VT_BOOL;
    v.boolVal = b ? VARIANT_TRUE : VARIANT_FALSE;
    return v;
}

bool keyboardFocused(HWND tile, int item);
void focusFromAutomation(HWND tile, int item);

class Provider : public IRawElementProviderSimple,
                 public IRawElementProviderFragment,
                 public IRawElementProviderFragmentRoot,
                 public IInvokeProvider
{
    LONG refs = 1;
    HWND window;
    int item; // -1: the tile itself (the fragment root)

public:
    Provider(HWND tile, int index) : window(tile), item(index) {}
    HWND host() const { return window; }
    int index() const { return item; }
    // IUnknown
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID id, void **out) override
    {
        if (!out) return E_POINTER;
        *out = nullptr;
        if (id == __uuidof(IUnknown) || id == __uuidof(IRawElementProviderSimple))
            *out = static_cast<IRawElementProviderSimple *>(this);
        else if (id == __uuidof(IRawElementProviderFragment))
            *out = static_cast<IRawElementProviderFragment *>(this);
        else if (id == __uuidof(IRawElementProviderFragmentRoot) && item < 0)
            *out = static_cast<IRawElementProviderFragmentRoot *>(this);
        else if (id == __uuidof(IInvokeProvider))
            *out = static_cast<IInvokeProvider *>(this);
        else
            return E_NOINTERFACE;
        AddRef();
        return S_OK;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return ULONG(InterlockedIncrement(&refs)); }
    ULONG STDMETHODCALLTYPE Release() override
    {
        LONG left = InterlockedDecrement(&refs);
        if (!left) delete this;
        return ULONG(left);
    }
    // IRawElementProviderSimple
    HRESULT STDMETHODCALLTYPE get_ProviderOptions(ProviderOptions *out) override
    {
        if (!out) return E_INVALIDARG;
        *out = ProviderOptions_ServerSideProvider;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetPatternProvider(PATTERNID pattern, IUnknown **out) override
    {
        if (!out) return E_INVALIDARG;
        *out = nullptr;
        Tile *t = tileOf(window);
        if (!t) return UIA_E_ELEMENTNOTAVAILABLE;
        if (pattern == UIA_InvokePatternId && (item >= 0 || !container(*t)) && t->w.type != "spacer" &&
            t->w.type != "visualizer")
        {
            *out = static_cast<IInvokeProvider *>(this);
            AddRef();
        }
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetPropertyValue(PROPERTYID property, VARIANT *out) override
    {
        if (!out) return E_INVALIDARG;
        VariantInit(out);
        Tile *t = tileOf(window);
        if (!t) return UIA_E_ELEMENTNOTAVAILABLE;
        Item part;
        if (item >= 0)
        {
            auto list = items(*t);
            if (size_t(item) >= list.size()) return UIA_E_ELEMENTNOTAVAILABLE;
            part = list[size_t(item)];
        }
        switch (property)
        {
        case UIA_NamePropertyId:
            *out = text(item >= 0 ? part.name : tileName(*t));
            break;
        case UIA_ControlTypePropertyId:
            *out = number(item >= 0 ? UIA_ButtonControlTypeId
                          : container(*t) ? UIA_ToolBarControlTypeId
                          : t->w.type == "spacer" || t->w.type == "visualizer" ? UIA_PaneControlTypeId
                          : UIA_ButtonControlTypeId);
            break;
        case UIA_AutomationIdPropertyId:
            *out = text(wide(t->w.id) + (item >= 0 ? L"." + std::to_wstring(item) : L""));
            break;
        case UIA_ItemStatusPropertyId:
            if (item >= 0 && !part.status.empty()) *out = text(part.status);
            break;
        case UIA_IsKeyboardFocusablePropertyId:
            *out = flag(item >= 0 || !container(*t));
            break;
        case UIA_HasKeyboardFocusPropertyId:
            *out = flag(keyboardFocused(window, item));
            break;
        case UIA_IsEnabledPropertyId:
            *out = flag(true);
            break;
        case UIA_ProviderDescriptionPropertyId:
            *out = text(L"Desktop Studio bar item");
            break;
        default:
            break;
        }
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE get_HostRawElementProvider(IRawElementProviderSimple **out) override
    {
        if (!out) return E_INVALIDARG;
        *out = nullptr;
        if (item >= 0) return S_OK;
        if (!tileOf(window)) return UIA_E_ELEMENTNOTAVAILABLE;
        return Api::get().hostFromHwnd ? Api::get().hostFromHwnd(window, out) : S_OK;
    }
    // IRawElementProviderFragment
    HRESULT STDMETHODCALLTYPE Navigate(NavigateDirection direction, IRawElementProviderFragment **out) override
    {
        if (!out) return E_INVALIDARG;
        *out = nullptr;
        Tile *t = tileOf(window);
        if (!t) return UIA_E_ELEMENTNOTAVAILABLE;
        const int count = int(items(*t).size());
        int next = -2;
        if (item < 0)
        {
            if (direction == NavigateDirection_FirstChild && count) next = 0;
            if (direction == NavigateDirection_LastChild && count) next = count - 1;
        }
        else
        {
            if (direction == NavigateDirection_Parent) next = -1;
            if (direction == NavigateDirection_NextSibling && item + 1 < count) next = item + 1;
            if (direction == NavigateDirection_PreviousSibling && item > 0 && item - 1 < count) next = item - 1;
        }
        if (next == -2) return S_OK;
        *out = new Provider(window, next);
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetRuntimeId(SAFEARRAY **out) override
    {
        if (!out) return E_INVALIDARG;
        *out = nullptr;
        if (item < 0) return S_OK; // the host window supplies the root's id
        int id[2] = {UiaAppendRuntimeId, item};
        SAFEARRAY *array = SafeArrayCreateVector(VT_I4, 0, 2);
        if (!array) return E_OUTOFMEMORY;
        for (LONG i = 0; i < 2; ++i) SafeArrayPutElement(array, &i, &id[i]);
        *out = array;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE get_BoundingRectangle(UiaRect *out) override
    {
        if (!out) return E_INVALIDARG;
        *out = {};
        Tile *t = tileOf(window);
        if (!t) return UIA_E_ELEMENTNOTAVAILABLE;
        RECT r{};
        if (item < 0) GetWindowRect(window, &r);
        else
        {
            auto list = items(*t);
            if (size_t(item) >= list.size()) return UIA_E_ELEMENTNOTAVAILABLE;
            r = screenRect(*t, list[size_t(item)].client);
        }
        *out = {double(r.left), double(r.top), double(widthOf(r)), double(heightOf(r))};
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetEmbeddedFragmentRoots(SAFEARRAY **out) override
    {
        if (!out) return E_INVALIDARG;
        *out = nullptr;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE SetFocus() override
    {
        if (!tileOf(window)) return UIA_E_ELEMENTNOTAVAILABLE;
        focusFromAutomation(window, item);
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE get_FragmentRoot(IRawElementProviderFragmentRoot **out) override
    {
        if (!out) return E_INVALIDARG;
        *out = nullptr;
        if (!tileOf(window)) return UIA_E_ELEMENTNOTAVAILABLE;
        *out = new Provider(window, -1);
        return S_OK;
    }
    // IRawElementProviderFragmentRoot
    HRESULT STDMETHODCALLTYPE ElementProviderFromPoint(double x, double y, IRawElementProviderFragment **out) override
    {
        if (!out) return E_INVALIDARG;
        *out = nullptr;
        Tile *t = tileOf(window);
        if (!t) return UIA_E_ELEMENTNOTAVAILABLE;
        POINT p{LONG(x), LONG(y)};
        ScreenToClient(window, &p);
        auto list = items(*t);
        for (size_t i = 0; i < list.size(); ++i)
            if (PtInRect(&list[i].client, p))
            {
                *out = new Provider(window, int(i));
                return S_OK;
            }
        *out = new Provider(window, -1);
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetFocus(IRawElementProviderFragment **out) override
    {
        if (!out) return E_INVALIDARG;
        *out = nullptr;
        Tile *t = tileOf(window);
        if (!t) return UIA_E_ELEMENTNOTAVAILABLE;
        const int count = int(items(*t).size());
        for (int i = 0; i < count; ++i)
            if (keyboardFocused(window, i))
            {
                *out = new Provider(window, i);
                break;
            }
        return S_OK;
    }
    // IInvokeProvider
    HRESULT STDMETHODCALLTYPE Invoke() override
    {
        if (!tileOf(window)) return UIA_E_ELEMENTNOTAVAILABLE;
        return PostMessageW(window, InvokeItem, WPARAM(INT_PTR(item)), 0) ? S_OK : E_FAIL;
    }
};

// One root provider per tile window, handed out for every WM_GETOBJECT until the window goes away.
inline std::map<HWND, Provider *> &roots()
{
    static std::map<HWND, Provider *> list;
    return list;
}
inline bool answer(HWND window, WPARAM wp, LPARAM lp, LRESULT &result)
{
    auto &api = Api::get();
    if (!api.ready()) return false;
    const LONG object = LONG(lp);
    if (object != LONG(UiaRootObjectId)) return false;
    Tile *t = tileOf(window);
    if (!t || t->dockBacking || t->w.through) return false;
    auto &slot = roots()[window];
    if (!slot) slot = new Provider(window, -1);
    result = api.returnRaw(window, wp, lp, slot);
    return true;
}
inline void forget(HWND window)
{
    auto &list = roots();
    auto found = list.find(window);
    if (found == list.end()) return;
    auto &api = Api::get();
    if (api.returnRaw) api.returnRaw(window, 0, 0, nullptr);
    if (api.disconnect) api.disconnect(found->second);
    found->second->Release();
    list.erase(found);
}
// The tile's items changed (apps opened or closed, tray icons came or went).
inline void childrenChanged(HWND window)
{
    auto &api = Api::get();
    auto found = roots().find(window);
    if (found == roots().end() || !api.raiseStructure || !api.clients()) return;
    int id[2] = {42 /* HWND-based runtime id */, int(INT_PTR(window))};
    api.raiseStructure(found->second, StructureChangeType_ChildrenInvalidated, id, 2);
}
inline void announceFocus(HWND window, int item)
{
    auto &api = Api::get();
    if (!api.raiseEvent || !api.clients() || !tileOf(window)) return;
    auto *provider = new Provider(window, item);
    api.raiseEvent(provider, UIA_AutomationFocusChangedEventId);
    provider->Release();
}
} // namespace BarAccess

void activate(Tile &t, POINT p);
void tileMenu(Tile &t, POINT p);

// Moves the keyboard through the dock (or top bar) items. See the comment at the top of this file.
class BarKeyboard
{
    struct Stop
    {
        HWND tile;
        std::string widget;
        int item;
    };
    HWND host = nullptr, previous = nullptr;
    LONG_PTR hostStyle = 0;
    std::string surface;
    HMONITOR display = nullptr;
    std::string focusWidget;
    int focusItem = -1;

    std::vector<Stop> stops() const
    {
        std::vector<Tile *> list;
        for (auto &t : tiles)
        {
            if (!t->hwnd || !t->visible || t->w.through || t->dockBacking || t->w.surface != surface) continue;
            if (t->w.type == "spacer" || t->w.type == "visualizer") continue;
            if (t->screen >= monitors.size() || monitors[t->screen].handle != display) continue;
            list.push_back(t.get());
        }
        const bool vertical = verticalDock(current, surface);
        std::sort(list.begin(), list.end(), [&](Tile *a, Tile *b) {
            return vertical ? a->rect.top < b->rect.top : a->rect.left < b->rect.left;
        });
        std::vector<Stop> result;
        for (Tile *t : list)
        {
            const auto parts = BarAccess::items(*t);
            if (parts.empty()) result.push_back({t->hwnd, t->w.id, -1});
            else
                for (size_t i = 0; i < parts.size(); ++i) result.push_back({t->hwnd, t->w.id, int(i)});
        }
        return result;
    }
    int focusIndex(const std::vector<Stop> &list) const
    {
        int sameTile = -1;
        for (size_t i = 0; i < list.size(); ++i)
        {
            if (list[i].widget != focusWidget) continue;
            if (list[i].item == focusItem) return int(i);
            if (sameTile < 0 || list[i].item <= focusItem) sameTile = int(i);
        }
        return sameTile >= 0 ? sameTile : 0;
    }
    void repaint(const std::string &widget)
    {
        for (auto &t : tiles)
            if (t->w.id == widget) invalidate(*t, "keyboard focus");
    }
    void moveTo(const Stop &stop)
    {
        const auto old = focusWidget;
        focusWidget = stop.widget;
        focusItem = stop.item;
        repaint(old);
        if (old != focusWidget) repaint(focusWidget);
        BarAccess::announceFocus(stop.tile, stop.item);
    }

public:
    bool active = false;
    uint64_t sessions = 0;
    std::wstring hotkeyName;
    static constexpr int Hotkey = 3;

    // Win+Alt+D is the documented chord; Win+Alt+Shift+D is used when another program owns it.
    void registerHotkey(HWND owner)
    {
        if (RegisterHotKey(owner, Hotkey, MOD_WIN | MOD_ALT | MOD_NOREPEAT, 'D')) hotkeyName = L"Win+Alt+D";
        else if (RegisterHotKey(owner, Hotkey, MOD_WIN | MOD_ALT | MOD_SHIFT | MOD_NOREPEAT, 'D'))
            hotkeyName = L"Win+Alt+Shift+D";
    }
    bool focused(HWND tile, int item) const
    {
        if (!active) return false;
        Tile *t = BarAccess::tileOf(tile);
        return t && t->w.id == focusWidget && item == focusItem;
    }
    // The focused part of this tile in client pixels, if the keyboard is on it.
    bool focusRect(const Tile &t, RECT &out) const
    {
        if (!active || t.w.id != focusWidget) return false;
        if (focusItem < 0)
        {
            GetClientRect(t.hwnd, &out);
            return true;
        }
        auto parts = BarAccess::items(t);
        if (size_t(focusItem) >= parts.size()) return false;
        out = parts[size_t(focusItem)].client;
        return true;
    }
    // Enter keyboard mode. In the test harness `takeFocus` is false and no window is activated.
    bool begin(bool takeFocus = true)
    {
        if (active) end(false);
        HWND foreground = GetForegroundWindow();
        DWORD pid = 0;
        if (foreground) GetWindowThreadProcessId(foreground, &pid);
        previous = foreground && pid != GetCurrentProcessId() ? foreground : nullptr;
        HMONITOR preferred = foreground ? MonitorFromWindow(foreground, MONITOR_DEFAULTTOPRIMARY)
                                        : MonitorFromPoint({0, 0}, MONITOR_DEFAULTTOPRIMARY);
        std::vector<HMONITOR> order{preferred};
        for (auto &d : monitors)
            if (d.handle != preferred) order.push_back(d.handle);
        std::vector<Stop> list;
        for (const char *edge : {"dock", "top"})
        {
            for (HMONITOR m : order)
            {
                surface = edge;
                display = m;
                list = stops();
                if (!list.empty()) break;
            }
            if (!list.empty()) break;
        }
        if (list.empty()) return false;
        // Start on the running app that has the foreground, like Win+T, else on the first item.
        int start = 0;
        for (size_t i = 0; i < list.size(); ++i)
        {
            Tile *t = BarAccess::tileOf(list[i].tile);
            if (!t || t->w.type != "tasks" || list[i].item < 0) continue;
            auto groups = tileGroups(tasks, t->w, t->screen);
            if (size_t(list[i].item) < groups.size() && taskGroupActive(groups[size_t(list[i].item)], lastApp))
            {
                start = int(i);
                break;
            }
        }
        active = true;
        sessions++;
        host = list[size_t(start)].tile;
        if (takeFocus)
        {
            hostStyle = GetWindowLongPtrW(host, GWL_EXSTYLE);
            SetWindowLongPtrW(host, GWL_EXSTYLE, hostStyle & ~WS_EX_NOACTIVATE);
            SetForegroundWindow(host);
            SetFocus(host);
        }
        else hostStyle = 0;
        focusWidget.clear();
        moveTo(list[size_t(start)]);
        return true;
    }
    void end(bool restorePrevious)
    {
        if (!active) return;
        active = false;
        if (host && IsWindow(host) && hostStyle) SetWindowLongPtrW(host, GWL_EXSTYLE, hostStyle);
        hostStyle = 0;
        host = nullptr;
        const auto old = focusWidget;
        focusWidget.clear();
        focusItem = -1;
        repaint(old);
        if (restorePrevious && previous && IsWindow(previous)) SetForegroundWindow(previous);
        previous = nullptr;
    }
    // The window holding the keyboard lost it (an app or panel came forward) or was destroyed.
    void lost(HWND window)
    {
        if (active && window == host) end(false);
    }
    void step(int delta, bool absolute = false)
    {
        auto list = stops();
        if (list.empty())
        {
            end(true);
            return;
        }
        int index = absolute ? (delta < 0 ? 0 : int(list.size()) - 1)
                             : (focusIndex(list) + delta + int(list.size())) % int(list.size());
        moveTo(list[size_t(index)]);
    }
    void press(bool menu)
    {
        auto list = stops();
        if (list.empty()) return;
        const auto stop = list[size_t(focusIndex(list))];
        PostMessageW(stop.tile, menu ? BarAccess::MenuItem : BarAccess::InvokeItem, WPARAM(INT_PTR(stop.item)), 0);
    }
    // Key handling for the window that holds the keyboard. Returns true when the key was used.
    bool key(HWND window, UINT msg, WPARAM wp)
    {
        if (!active || window != host || (msg != WM_KEYDOWN && msg != WM_SYSKEYDOWN)) return false;
        const bool shift = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
        const bool vertical = verticalDock(current, surface);
        // Ctrl+Shift+arrow along the bar moves the focused widget itself (bar_reorder.hpp).
        if (shift && (GetKeyState(VK_CONTROL) & 0x8000) &&
            (vertical ? wp == VK_UP || wp == VK_DOWN : wp == VK_LEFT || wp == VK_RIGHT))
        {
            moveBarWidgetByKey(focusWidget, wp == VK_RIGHT || wp == VK_DOWN ? 1 : -1);
            return true;
        }
        switch (wp)
        {
        case VK_LEFT: if (!vertical) { step(-1); return true; } break;
        case VK_RIGHT: if (!vertical) { step(1); return true; } break;
        case VK_UP: if (vertical) { step(-1); return true; } break;
        case VK_DOWN: if (vertical) { step(1); return true; } break;
        case VK_TAB: step(shift ? -1 : 1); return true;
        case VK_HOME: step(-1, true); return true;
        case VK_END: step(1, true); return true;
        case VK_RETURN:
        case VK_SPACE: press(false); return true;
        case VK_APPS: press(true); return true;
        case VK_F10: if (shift) { press(true); return true; } break;
        case VK_ESCAPE: end(true); return true;
        }
        return msg == WM_KEYDOWN; // swallow other plain keys while the bar has the keyboard
    }
    // UI Automation asked to move focus to an item.
    void focusItemFromAutomation(HWND tile, int item)
    {
        Tile *t = BarAccess::tileOf(tile);
        if (!t || !active) return;
        moveTo({tile, t->w.id, item});
    }
} barKeys;

namespace BarAccess
{
bool keyboardFocused(HWND tile, int item) { return barKeys.focused(tile, item); }
void focusFromAutomation(HWND tile, int item) { barKeys.focusItemFromAutomation(tile, item); }
} // namespace BarAccess

// Runs a press or menu request posted by the keyboard or UI Automation.
inline void invokeTileItem(Tile &t, int item, bool menu)
{
    if (!t.hwnd || !t.visible) return;
    const POINT at = BarAccess::centerOf(t, item);
    if (menu) tileMenu(t, at);
    else activate(t, at);
}

// Outline of the keyboard focus, drawn over the tile's face (2 DIP, the accent or the
// high-contrast highlight colour).
void paintKeyboardFocus(Tile &t, ID2D1RenderTarget *target)
{
    RECT focus{};
    if (!target || !t.brush || t.screen >= monitors.size() || !barKeys.focusRect(t, focus)) return;
    const float unit = 96.f / monitors[t.screen].dpi;
    const float inset = 1.5f;
    D2D1_RECT_F r{focus.left * unit + inset, focus.top * unit + inset, focus.right * unit - inset, focus.bottom * unit - inset};
    if (r.right <= r.left || r.bottom <= r.top) return;
    const unsigned colour = contrast ? [] {
        COLORREF c = GetSysColor(COLOR_HIGHLIGHT);
        return unsigned((GetRValue(c) << 16) | (GetGValue(c) << 8) | GetBValue(c));
    }() : tileTheme(t.w).accent;
    const float radius = std::min(6.f, std::min(r.right - r.left, r.bottom - r.top) / 2);
    t.brush->SetColor(rgb(colour));
    target->DrawRoundedRectangle(D2D1::RoundedRect(r, radius, radius), t.brush, 2.f);
}
