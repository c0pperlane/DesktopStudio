#pragma once

// Bars and pinned widgets are part of the shell, like the Windows taskbar, so "Show desktop"
// (Win+D, Win+M or the corner button) must not take them away. Three layers keep them:
//  1. Each bar window is registered as an AppBar (without reserving space), the same kind of
//     window as the taskbar, which Show desktop leaves alone.
//  2. A minimize request is refused (WM_SYSCOMMAND SC_MINIMIZE) and a minimized bar restores itself.
//  3. When one of our windows is minimized or cloaked, or the desktop takes the foreground, the bars
//     are put back. What Windows did to them is logged to showdesktop.log beside the profile.
class ShowDesktopGuard
{
public:
    static constexpr UINT KeepSurfaces = WM_APP + 133;

private:
    static inline HWND target = nullptr;
    HWINEVENTHOOK own = nullptr, cloak = nullptr, foreground = nullptr;

    static void CALLBACK changed(HWINEVENTHOOK, DWORD event, HWND window, LONG object, LONG, DWORD, DWORD)
    {
        if (!target) return;
        if (event == EVENT_SYSTEM_FOREGROUND)
        {
            // Show desktop hands the foreground to the desktop window.
            if (!window || !shellWindow(window)) return;
            PostMessageW(target, KeepSurfaces, 1, 0);
            return;
        }
        if (object != OBJID_WINDOW || !window) return;
        PostMessageW(target, KeepSurfaces, 0, 0);
    }

public:
    ~ShowDesktopGuard() { stop(); }
    void start(HWND control)
    {
        target = control;
        if (own) return;
        const DWORD self = GetCurrentProcessId();
        own = SetWinEventHook(EVENT_SYSTEM_MINIMIZESTART, EVENT_SYSTEM_MINIMIZESTART, nullptr, changed, self, 0, WINEVENT_OUTOFCONTEXT);
        cloak = SetWinEventHook(EVENT_OBJECT_CLOAKED, EVENT_OBJECT_CLOAKED, nullptr, changed, self, 0, WINEVENT_OUTOFCONTEXT);
        foreground = SetWinEventHook(EVENT_SYSTEM_FOREGROUND, EVENT_SYSTEM_FOREGROUND, nullptr, changed, 0, 0,
                                     WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS);
    }
    void stop()
    {
        for (auto *hook : {&own, &cloak, &foreground})
            if (*hook) { UnhookWinEvent(*hook); *hook = nullptr; }
        target = nullptr;
    }
    static void registerAppBar(HWND window)
    {
        APPBARDATA bar{sizeof(bar)};
        bar.hWnd = window;
        if (SHAppBarMessage(ABM_NEW, &bar)) SetPropW(window, L"DesktopStudio.AppBar", reinterpret_cast<HANDLE>(1));
    }
    static void unregisterAppBar(HWND window)
    {
        if (!GetPropW(window, L"DesktopStudio.AppBar")) return;
        APPBARDATA bar{sizeof(bar)};
        bar.hWnd = window;
        SHAppBarMessage(ABM_REMOVE, &bar);
        RemovePropW(window, L"DesktopStudio.AppBar");
    }
    static void log(const std::wstring &file, const std::wstring &line)
    {
        appendLogLine(file, line, 128 * 1024);
    }
};
