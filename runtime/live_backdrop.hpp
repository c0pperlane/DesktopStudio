#pragma once

// Keeps Live-Blur current. DWM does not redraw a window's blur when something new appears behind
// it, so the bars' blur is refreshed when another app's window that overlaps a bar (now or just
// before) appears, moves, resizes, minimizes, restores or comes to the front. Refreshes are
// coalesced to at most ~30 per second and nothing runs while windows are still.
class LiveBackdropWatch
{
public:
    static constexpr UINT Changed = WM_APP + 135;
    static constexpr DWORD Interval = 33; // ms between refreshes while windows keep changing

private:
    static inline HWND target = nullptr;
    static inline std::atomic<bool> queued{false};
    static inline std::set<HWND> behind;   // other apps' windows that overlapped a bar last time
    std::vector<HWINEVENTHOOK> hooks;
    ULONGLONG last = 0;
    bool pending = false;

    static void CALLBACK changed(HWINEVENTHOOK, DWORD event, HWND window, LONG object, LONG child, DWORD, DWORD)
    {
        if (!target || object != OBJID_WINDOW || child != CHILDID_SELF || !window) return;
        if (GetAncestor(window, GA_ROOT) != window) return;
        RECT r{};
        const bool hidden = event == EVENT_OBJECT_HIDE || event == EVENT_SYSTEM_MINIMIZESTART || event == EVENT_OBJECT_DESTROY;
        const bool over = !hidden && GetWindowRect(window, &r) && LiveBlur::overlaps(r);
        const bool was = behind.count(window) != 0;
        if (over) behind.insert(window); else behind.erase(window);
        // A window entering, moving within or leaving the area behind a bar changes what it blurs.
        if ((over || was || event == EVENT_SYSTEM_FOREGROUND) && !queued.exchange(true))
            PostMessageW(target, Changed, 0, 0);
    }

public:
    ~LiveBackdropWatch() { stop(); }
    bool running() const { return !hooks.empty(); }
    void start(HWND control)
    {
        target = control;
        if (!hooks.empty()) return;
        const DWORD flags = WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS;
        for (auto range : {std::pair<DWORD, DWORD>{EVENT_OBJECT_DESTROY, EVENT_OBJECT_HIDE},     // destroy, show, hide
                           std::pair<DWORD, DWORD>{EVENT_OBJECT_LOCATIONCHANGE, EVENT_OBJECT_LOCATIONCHANGE},
                           std::pair<DWORD, DWORD>{EVENT_SYSTEM_MINIMIZESTART, EVENT_SYSTEM_MINIMIZEEND},
                           std::pair<DWORD, DWORD>{EVENT_SYSTEM_FOREGROUND, EVENT_SYSTEM_FOREGROUND}})
            if (auto hook = SetWinEventHook(range.first, range.second, nullptr, changed, 0, 0, flags)) hooks.push_back(hook);
    }
    void stop()
    {
        for (auto hook : hooks) UnhookWinEvent(hook);
        hooks.clear();
        behind.clear();
        queued = false;
        pending = false;
    }
    // On Changed: refresh now, or once the interval has passed (returns the delay to wait, 0 = done).
    DWORD handle()
    {
        queued = false;
        const ULONGLONG now = GetTickCount64();
        if (now - last >= Interval)
        {
            last = now;
            pending = false;
            LiveBlur::refreshAll();
            return 0;
        }
        pending = true;
        return DWORD(Interval - (now - last));
    }
    // The throttle timer fired: send the refresh that was held back.
    void flush()
    {
        if (!pending) return;
        pending = false;
        last = GetTickCount64();
        LiveBlur::refreshAll();
    }
};
