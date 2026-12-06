#pragma once

// The editor owns the notification icon for its profile while it is running.
// The renderer takes over when the editor closes, including an unexpected exit.
class RuntimeTray
{
    static constexpr UINT Callback = WM_APP + 9;
    static constexpr UINT Icon = 1;
    HWND window = nullptr, editor = nullptr;
    HANDLE editorProcess = nullptr;
    std::wstring editorExe, editorTitle;
    UINT online = 0, offline = 0, quit = 0, showEditor = 0, closeEditor = 0, reannounceMessage = 0;
    bool published = false, version4 = false, closing = false, menuOpen = false;

    NOTIFYICONDATAW iconData() const
    {
        NOTIFYICONDATAW data{sizeof(data)};
        data.hWnd = window;
        data.uID = Icon;
        return data;
    }
    void removeIcon()
    {
        if (menuOpen) EndMenu();
        if (published)
        {
            auto data = iconData();
            Shell_NotifyIconW(NIM_DELETE, &data);
            published = false;
        }
    }
    void addIcon()
    {
        if (!window || editor || closing || published) return;
        auto data = iconData();
        data.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP | NIF_SHOWTIP;
        data.uCallbackMessage = Callback;
        data.hIcon = static_cast<HICON>(LoadImageW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(102),
            IMAGE_ICON, GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), LR_SHARED));
        if (!data.hIcon) data.hIcon = LoadIconW(nullptr, IDI_APPLICATION);
        wcscpy_s(data.szTip, L"Desktop Studio");
        published = Shell_NotifyIconW(NIM_ADD, &data) || Shell_NotifyIconW(NIM_MODIFY, &data);
        if (published)
        {
            data.uVersion = NOTIFYICON_VERSION_4;
            version4 = Shell_NotifyIconW(NIM_SETVERSION, &data) != FALSE;
        }
    }
    static bool iconReady(HWND endpoint)
    {
        return GetPropW(endpoint, L"DesktopStudio.Tray.IconReady.1") != nullptr;
    }
    bool acceptEditor(HWND candidate, bool requireIcon)
    {
        if (!candidate || GetAncestor(candidate, GA_ROOT) != candidate || closing) return false;
        if (requireIcon && !iconReady(candidate)) return false;
        std::wstring title(editorTitle.size() + 2, L'\0');
        int length = GetWindowTextW(candidate, title.data(), int(title.size()));
        if (length != int(editorTitle.size()) || _wcsicmp(title.c_str(), editorTitle.c_str()) != 0)
            return false;
        DWORD pid = 0;
        GetWindowThreadProcessId(candidate, &pid);
        if (editor == candidate && pid == GetProcessId(editorProcess) &&
            WaitForSingleObject(editorProcess, 0) == WAIT_TIMEOUT) return true;
        HANDLE process = OpenProcess(SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
        if (!process) return false;
        std::wstring image(32768, L'\0');
        DWORD count = DWORD(image.size());
        if (WaitForSingleObject(process, 0) != WAIT_TIMEOUT ||
            !QueryFullProcessImageNameW(process, 0, image.data(), &count) ||
            _wcsicmp(image.c_str(), editorExe.c_str()) != 0)
        {
            CloseHandle(process);
            return false;
        }
        forgetEditor();
        editor = candidate;
        editorProcess = process;
        removeIcon();
        return true;
    }
    HWND findEditor(bool requireIcon)
    {
        HWND candidate = nullptr;
        while ((candidate = FindWindowExW(nullptr, candidate, nullptr, editorTitle.c_str())) != nullptr)
            if (acceptEditor(candidate, requireIcon)) return candidate;
        return nullptr;
    }
    void findOwner()
    {
        if (!findEditor(true)) addIcon();
    }
    void forgetEditor()
    {
        if (editorProcess) CloseHandle(editorProcess);
        editorProcess = nullptr;
        editor = nullptr;
    }
    void showMenu(POINT anchor)
    {
        if (menuOpen) return;
        if (anchor.x == -1 && anchor.y == -1)
        {
            NOTIFYICONIDENTIFIER id{sizeof(id)};
            id.hWnd = window; id.uID = Icon;
            RECT icon{};
            if (SUCCEEDED(Shell_NotifyIconGetRect(&id, &icon))) anchor = {icon.left, icon.bottom};
            else GetCursorPos(&anchor);
        }
        HMENU menu = CreatePopupMenu();
        if (!menu) return;
        for (const auto &item : menuItems())
            AppendMenuW(menu, item.id ? MF_STRING : MF_SEPARATOR, item.id, item.text);
        SetMenuDefaultItem(menu, OpenCommand, FALSE);
        menuOpen = true;
        SetForegroundWindow(window);
        UINT alignment = GetSystemMetrics(SM_MENUDROPALIGNMENT) ? TPM_RIGHTALIGN : TPM_LEFTALIGN;
        // Like Windows' own notification-area menus, this one follows the app light/dark setting.
        HIGHCONTRASTW hc{sizeof(hc)};
        const bool highContrast = SystemParametersInfoW(SPI_GETHIGHCONTRAST, sizeof(hc), &hc, 0) && (hc.dwFlags & HCF_HIGHCONTRASTON);
        UINT chosen = UINT(MenuTheme::track(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON | alignment, anchor, window,
                                            MenuTheme::appsUseDark(), highContrast));
        menuOpen = false;
        DestroyMenu(menu);
        if (!published || closing) return;
        PostMessageW(window, WM_NULL, 0, 0);
        if (chosen)
            SendMessageW(window, WM_COMMAND, MAKEWPARAM(chosen, 0), 0);
        else
        {
            auto data = iconData();
            Shell_NotifyIconW(NIM_SETFOCUS, &data);
        }
    }
  public:
    // The icon's menu. It is a plain Win32 popup, so QML shells that read tray menus through the live
    // feed (QmlHost traymenu) show these entries themselves; ids are the WM_COMMAND values below.
    // The editor's own icon (studio\StudioTray.cs) offers the same entries.
    static constexpr UINT OpenCommand = 1, ExitCommand = 2;
    struct MenuItem { UINT id; const wchar_t *text; };
    static const std::vector<MenuItem> &menuItems()
    {
        static const std::vector<MenuItem> items{
            {OpenCommand, L"&Open Studio"}, {0, nullptr}, {ExitCommand, L"E&xit Desktop Studio"}};
        return items;
    }
    // A tray hook that has just been loaded into Explorer knows only icons added after it, and apps
    // are told to announce theirs again with TaskbarCreated, which our own windows skip (it would read
    // as an Explorer restart). So our icon is removed and added again: whoever owns it now.
    enum class Reannounce { Nothing, AskEditor, Readd };
    static Reannounce reannounceAction(bool closing, bool hasEditor, bool menuOpen)
    {
        if (closing) return Reannounce::Nothing;
        if (hasEditor) return Reannounce::AskEditor;
        // Removing the icon would close a menu the user has open; the next restart catches up.
        return menuOpen ? Reannounce::Nothing : Reannounce::Readd;
    }
    void reannounce()
    {
        if (!window) return;
        switch (reannounceAction(closing, editor && IsWindow(editor), menuOpen))
        {
        case Reannounce::AskEditor:
            PostMessageW(editor, reannounceMessage, 0, 0);
            break;
        case Reannounce::Readd:
            if (published)
            {
                auto data = iconData();
                Shell_NotifyIconW(NIM_DELETE, &data);
                published = false;
            }
            addIcon();
            break;
        case Reannounce::Nothing:
            break;
        }
    }
    void start(HWND control, const std::wstring &exe, const std::wstring &profile)
    {
        window = control;
        editorExe = exe;
        editorTitle = L"Desktop Studio Editor | " + exe + L" | " + profile;
        online = RegisterWindowMessageW(L"DesktopStudio.Tray.EditorOnline.1");
        offline = RegisterWindowMessageW(L"DesktopStudio.Tray.EditorOffline.1");
        quit = RegisterWindowMessageW(L"DesktopStudio.Tray.EditorQuit.1");
        showEditor = RegisterWindowMessageW(L"DesktopStudio.ShowEditor.1");
        closeEditor = RegisterWindowMessageW(L"DesktopStudio.CloseEditor.1");
        reannounceMessage = RegisterWindowMessageW(L"DesktopStudio.Tray.Reannounce.1");
        findOwner();
    }
    HANDLE ownerProcess() const { return editorProcess; }
    int inspectorDemand() const
    {
        if(!editor)return 0;
        auto value=reinterpret_cast<UINT_PTR>(GetPropW(editor,L"DesktopStudio.MediaInspector.1"));
        return value<=2 ? static_cast<int>(value) : 0;
    }
    void editorExited()
    {
        forgetEditor();
        // A replacement may already have opened before the old process signalled.
        findOwner();
    }
    void explorerRestarted()
    {
        published = false;
        addIcon();
    }
    void close()
    {
        closing = true;
        removeIcon();
        forgetEditor();
    }
    bool activateEditor()
    {
        if (!editor || !IsWindow(editor) || WaitForSingleObject(editorProcess, 0) != WAIT_TIMEOUT)
            return false;
        AllowSetForegroundWindow(GetProcessId(editorProcess));
        return PostMessageW(editor, showEditor, 0, 0) != FALSE;
    }
    bool handle(UINT msg, WPARAM wp, LPARAM lp, LRESULT &result)
    {
        if (!window || closing) return false;
        HWND candidate = reinterpret_cast<HWND>(wp);
        result = 0;
        if (msg == WM_COMMAND && !lp && !HIWORD(wp) && published)
        {
            switch (LOWORD(wp))
            {
            case OpenCommand:
                openStudio();
                return true;
            case ExitCommand:
                // The clean exit (shutdown() in main.cpp, as Runtime.exe --stop): QML shells get their
                // stop event, Explorer's taskbar and its auto-hide come back, helpers stop.
                // The renderer may own the icon if the editor could not register with Explorer.
                if (HWND matching = findEditor(false)) PostMessageW(matching, closeEditor, 0, 0);
                closing = true;
                PostMessageW(window, WM_CLOSE, 0, 0);
                return true;
            }
        }
        if (msg == online || msg == quit)
        {
            if (acceptEditor(candidate, msg == online))
            {
                result = 1;
                if (msg == quit)
                {
                    closing = true;
                    PostMessageW(window, WM_CLOSE, 0, 0);
                }
            }
            return true;
        }
        if (reannounceMessage && msg == reannounceMessage)
        {
            reannounce();
            return true;
        }
        if (msg == offline)
        {
            if (candidate && candidate == editor && !iconReady(candidate))
            {
                forgetEditor();
                addIcon();
                result = 1;
            }
            return true;
        }
        if (msg != Callback) return false;
        if (!published || (version4 ? HIWORD(lp) : static_cast<UINT>(wp)) != Icon) return true;
        UINT event = version4 ? LOWORD(lp) : static_cast<UINT>(lp);
        if (event == NIN_SELECT || event == NIN_KEYSELECT || (!version4 && event == WM_LBUTTONUP))
            openStudio();
        else if (event == WM_CONTEXTMENU || (!version4 && event == WM_RBUTTONUP))
        {
            POINT anchor{static_cast<SHORT>(LOWORD(wp)), static_cast<SHORT>(HIWORD(wp))};
            if (!version4) GetCursorPos(&anchor);
            showMenu(anchor);
        }
        return true;
    }
};

// The icon's menu and the re-announce rule (Runtime.exe --self-test): codes 550-556.
inline int runtimeTraySelfTest()
{
    auto plain = [](const wchar_t *text) {
        std::wstring out;
        for (; text && *text; ++text)
            if (*text != L'&') out += *text;
        return out;
    };
    const auto &items = RuntimeTray::menuItems();
    if (items.size() != 3) return 550;
    if (items[0].id != RuntimeTray::OpenCommand || plain(items[0].text) != L"Open Studio") return 551;
    if (items[1].id != 0 || items[1].text) return 552;
    if (items[2].id != RuntimeTray::ExitCommand || plain(items[2].text) != L"Exit Desktop Studio") return 553;
    // The command ids are what the editor's icon and tests/tray-lifecycle.cpp send (1 open, 2 exit).
    if (RuntimeTray::OpenCommand != 1 || RuntimeTray::ExitCommand != 2) return 554;
    using R = RuntimeTray::Reannounce;
    if (RuntimeTray::reannounceAction(true, false, false) != R::Nothing ||
        RuntimeTray::reannounceAction(true, true, false) != R::Nothing) return 555;
    if (RuntimeTray::reannounceAction(false, true, false) != R::AskEditor ||
        RuntimeTray::reannounceAction(false, false, false) != R::Readd ||
        RuntimeTray::reannounceAction(false, false, true) != R::Nothing) return 556;
    return 0;
}

// Hidden control windows are desktop-local. Keep the same scope for the singleton
// so a renderer on another Win32 desktop cannot block a launch on this one.
inline std::wstring runtimeMutexName()
{
    auto objectName = [](HANDLE object) {
        DWORD bytes = 0;
        GetUserObjectInformationW(object, UOI_NAME, nullptr, 0, &bytes);
        std::wstring name(bytes / sizeof(wchar_t), L'\0');
        if (!bytes || !GetUserObjectInformationW(object, UOI_NAME, name.data(), bytes, &bytes))
            return std::wstring();
        name.resize(wcslen(name.c_str()));
        return name;
    };
    std::wstring station = objectName(GetProcessWindowStation());
    std::wstring desktop = objectName(GetThreadDesktop(GetCurrentThreadId()));
    std::wstring original = L"Local\\DesktopStudio.Runtime.1";
    if (station.empty() || desktop.empty() ||
        (!_wcsicmp(station.c_str(), L"WinSta0") && !_wcsicmp(desktop.c_str(), L"Default")))
        return original;
    return original + L"." + std::to_wstring(station.size()) + L"." + station + L"." + desktop;
}
