#pragma once
// Runtime.exe --tray-feed-check <report> [--announce]: loads the tray hook into the real Explorer,
// shows a test notification icon, changes it, presses it through its callback and removes it again,
// checking the live feed at every step. Nothing of the user's is pressed; with --announce, running apps
// are asked to announce their icons (as after an Explorer restart) and the report lists what came back.
namespace trayfeedcheck {
std::vector<std::pair<UINT, LPARAM>> events;
LRESULT CALLBACK proc(HWND w, UINT m, WPARAM wp, LPARAM lp)
{
    if (m == WM_APP + 77) { events.push_back({m, lp}); return 0; }
    return DefWindowProcW(w, m, wp, lp);
}
HICON solid(COLORREF colour)
{
    BITMAPV5HEADER header{};
    header.bV5Size = sizeof(header);
    header.bV5Width = 32;
    header.bV5Height = -32;
    header.bV5Planes = 1;
    header.bV5BitCount = 32;
    header.bV5Compression = BI_BITFIELDS;
    header.bV5RedMask = 0x00FF0000;
    header.bV5GreenMask = 0x0000FF00;
    header.bV5BlueMask = 0x000000FF;
    header.bV5AlphaMask = 0xFF000000;
    void *bits = nullptr;
    HDC screen = GetDC(nullptr);
    HBITMAP colourBits = CreateDIBSection(screen, reinterpret_cast<BITMAPINFO *>(&header), DIB_RGB_COLORS, &bits, nullptr, 0);
    ReleaseDC(nullptr, screen);
    if (!colourBits) return nullptr;
    auto *pixel = static_cast<uint32_t *>(bits);
    for (int i = 0; i < 32 * 32; ++i)
        pixel[i] = 0xFF000000u | (uint32_t(GetRValue(colour)) << 16) | (uint32_t(GetGValue(colour)) << 8) | GetBValue(colour);
    HBITMAP mask = CreateBitmap(32, 32, 1, 1, nullptr);
    ICONINFO info{TRUE, 0, 0, mask, colourBits};
    HICON icon = CreateIconIndirect(&info);
    DeleteObject(mask);
    DeleteObject(colourBits);
    return icon;
}
void pump(DWORD ms)
{
    const ULONGLONG until = GetTickCount64() + ms;
    MSG msg;
    while (GetTickCount64() < until)
    {
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) { TranslateMessage(&msg); DispatchMessageW(&msg); }
        Sleep(15);
    }
}
// Mean colour of rendered pixels, as 0xRRGGBB.
uint32_t mean(const TaskPixels &pixels)
{
    if (!pixels || pixels->bgra.empty()) return 0;
    uint64_t r = 0, g = 0, b = 0;
    for (auto p : pixels->bgra) { b += p & 255; g += (p >> 8) & 255; r += (p >> 16) & 255; }
    const uint64_t n = pixels->bgra.size();
    return uint32_t((r / n) << 16 | (g / n) << 8 | (b / n));
}
// Windows remembers every icon it showed; forget the test icon's entry (this executable only).
void forgetTestIcon(const std::wstring &self)
{
    HKEY root = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Control Panel\\NotifyIconSettings", 0, KEY_READ | KEY_WRITE, &root) != ERROR_SUCCESS) return;
    std::vector<std::wstring> doomed;
    wchar_t name[256];
    for (DWORD i = 0;; ++i)
    {
        DWORD length = DWORD(std::size(name));
        if (RegEnumKeyExW(root, i, name, &length, nullptr, nullptr, nullptr, nullptr) != ERROR_SUCCESS) break;
        wchar_t path[MAX_PATH * 2]{};
        DWORD bytes = sizeof(path);
        if (RegGetValueW(root, name, L"ExecutablePath", RRF_RT_REG_SZ, nullptr, path, &bytes) == ERROR_SUCCESS &&
            !_wcsicmp(trayExecutablePath(path).c_str(), self.c_str()))
            doomed.push_back(name);
    }
    for (auto &key : doomed) RegDeleteTreeW(root, key.c_str());
    RegCloseKey(root);
}
} // namespace trayfeedcheck

inline int trayFeedCheck(const std::wstring &file, bool announce)
{
    using namespace trayfeedcheck;
    Value report;
    bool ok = true;
    auto check = [&](const char *key, bool passed) { report[key] = passed; ok = ok && passed; };
    HRESULT com = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    wchar_t selfPath[MAX_PATH * 2]{};
    GetModuleFileNameW(nullptr, selfPath, DWORD(std::size(selfPath)));
    TrayFeed feed;
    check("feedWindow", feed.start());
    wchar_t temp[MAX_PATH]{};
    GetTempPathW(MAX_PATH, temp);
    std::wstring why;
    const int injected = TrayFeed::inject(join(binDir(), L"DesktopStudioTray.dll"), std::wstring(temp) + L"DesktopStudioTrayHook", why);
    report["inject"] = double(injected);
    report["injectWhy"] = utf8(why);
    check("hookActive", injected >= 0);

    WNDCLASSW wc{};
    wc.lpfnWndProc = proc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = L"DesktopStudio.TrayFeedCheck";
    RegisterClassW(&wc);
    HWND owner = CreateWindowExW(WS_EX_TOOLWINDOW, wc.lpszClassName, L"", WS_POPUP, 0, 0, 0, 0, nullptr, nullptr, wc.hInstance, nullptr);
    NOTIFYICONDATAW nid{};
    nid.cbSize = sizeof(nid);
    nid.hWnd = owner;
    nid.uID = 41;
    nid.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP | NIF_SHOWTIP;
    nid.uCallbackMessage = WM_APP + 77;
    HICON red = solid(RGB(220, 30, 30)), blue = solid(RGB(30, 60, 220));
    nid.hIcon = red;
    wcscpy_s(nid.szTip, L"Desktop Studio feed check A");
    check("added", owner && Shell_NotifyIconW(NIM_ADD, &nid));
    nid.uVersion = NOTIFYICON_VERSION_4;
    Shell_NotifyIconW(NIM_SETVERSION, &nid);
    pump(600);
    TrayIcon live;
    const bool first = feed.lookup(selfPath, 24, live);
    check("liveAfterAdd", first && live.tip == L"Desktop Studio feed check A");
    check("callbackKnown", live.liveCallback == WM_APP + 77 && live.liveId == 41 && live.liveVersion == NOTIFYICON_VERSION_4);
    const uint32_t before = mean(live.pixels);
    report["colourAfterAdd"] = double(before);
    check("redIcon", ((before >> 16) & 255) > 150 && (before & 255) < 100);

    // A changed icon and tooltip arrive at once, with no snapshot in between.
    nid.uFlags = NIF_ICON | NIF_TIP | NIF_SHOWTIP;
    nid.hIcon = blue;
    wcscpy_s(nid.szTip, L"Desktop Studio feed check B");
    Shell_NotifyIconW(NIM_MODIFY, &nid);
    pump(600);
    TrayIcon changed;
    feed.lookup(selfPath, 24, changed);
    const uint32_t after = mean(changed.pixels);
    report["colourAfterModify"] = double(after);
    check("tipUpdated", changed.tip == L"Desktop Studio feed check B");
    check("blueIcon", (after & 255) > 150 && ((after >> 16) & 255) < 100);

    // Pressing it delivers the app's own callback, right then left.
    events.clear();
    POINT at{200, 200};
    const bool right = trayDeliverClick(changed.liveWindow, changed.liveId, changed.liveCallback, changed.liveVersion, true, at);
    pump(300);
    bool menu = false;
    for (auto &e : events) menu |= LOWORD(e.second) == WM_CONTEXTMENU && HIWORD(e.second) == 41;
    check("rightClickDelivered", right && menu);
    events.clear();
    const bool left = trayDeliverClick(changed.liveWindow, changed.liveId, changed.liveCallback, changed.liveVersion, false, at);
    pump(300);
    bool select = false;
    for (auto &e : events) select |= LOWORD(e.second) == NIN_SELECT;
    check("leftClickDelivered", left && select);

    // The hook replays what it knows to a newly started feed (the overflow list's own process).
    {
        TrayFeed second;
        second.start();
        TrayIcon replayed;
        check("replay", TrayFeed::requestReplay() && second.waitForReplay(0, 1500) && second.lookup(selfPath, 16, replayed) &&
                            replayed.tip == L"Desktop Studio feed check B");
    }

    Shell_NotifyIconW(NIM_DELETE, &nid);
    pump(500);
    TrayIcon gone;
    check("removed", !feed.lookup(selfPath, 16, gone));
    DestroyWindow(owner);
    DestroyIcon(red);
    DestroyIcon(blue);
    forgetTestIcon(selfPath);

    if (announce)
    {
        report["announced"] = double(TrayFeed::announceTaskbar());
        pump(4000);
    }
    // Every app icon the feed knows now: executable and live tooltip.
    report["live"].kind = Value::Array;
    {
        TrayFeed listing;
        listing.start();
        if (TrayFeed::requestReplay() && listing.waitForReplay(0, 1500))
        {
            std::lock_guard<std::mutex> hold(listing.lock);
            for (auto &item : listing.items)
            {
                Value entry;
                entry["exe"] = utf8(trayBaseName(item.path));
                entry["tip"] = utf8(trayButtonLabel(item.tip));
                entry["icon"] = item.icon != nullptr;
                entry["callback"] = item.callback != 0;
                entry["hidden"] = (item.state & NIS_HIDDEN) != 0;
                report["live"].array.push_back(entry);
            }
        }
    }
    report["ok"] = ok;
    if (SUCCEEDED(com)) CoUninitialize();
    return writeAtomic(file, json::dump(report)) && ok ? 0 : 1;
}
