#pragma once

// Explorer keeps a hidden taskbar's space reserved, so on a display where Desktop Studio has hidden
// Windows' taskbar but shows no dock of its own, maximized windows stopped short of the screen
// edge. This hands exactly that reservation back to the work area (never space another app bar
// reserved) and puts Explorer's work area back when Desktop Studio stops.
class HiddenTaskbarSpace
{
    // Explorer's work area before the first reclaim, kept with the display rectangle it belongs to.
    // A snapshot whose display has since changed resolution or position is dropped as stale.
    struct Snapshot
    {
        RECT monitor, work;
    };
    std::map<HMONITOR, Snapshot> original;
    std::map<HMONITOR, std::vector<ULONGLONG>> recent;
    bool reclaimed = false;

public:
    // The work area a display should have, or false when nothing is to be reclaimed there.
    static bool target(const Profile &p, int index, const Display &d, RECT &out)
    {
        const bool dock = std::any_of(p.widgets.begin(), p.widgets.end(),
                                      [&](const Widget &w) { return w.surface == "dock" && onDisplay(w, index, d); });
        if (!p.hideWindowsTaskbar || !d.nativeTaskbarOwned || dock || d.nativeTaskbarPixels <= 0 ||
            d.nativeTaskbarAutoHide || d.nativeTaskbarEdge > ABE_BOTTOM)
            return false;
        out = d.work;
        LONG *edge = &out.bottom, limit = d.monitor.bottom;
        switch (d.nativeTaskbarEdge)
        {
        case ABE_LEFT: edge = &out.left; limit = d.monitor.left; break;
        case ABE_TOP: edge = &out.top; limit = d.monitor.top; break;
        case ABE_RIGHT: edge = &out.right; limit = d.monitor.right; break;
        }
        // Only Explorer's own strip: a different gap means another app bar shares that edge.
        if (std::abs(*edge - limit) != d.nativeTaskbarPixels)
            return false;
        *edge = limit;
        return true;
    }
    bool reclaim(const Profile &p, const std::vector<Display> &screens)
    {
        bool changed = false;
        const ULONGLONG now = GetTickCount64();
        // Forget displays that are gone or were rearranged (handles can be reused later).
        auto current = [&](HMONITOR handle, const RECT *monitor) {
            return std::any_of(screens.begin(), screens.end(), [&](const Display &d) {
                return d.handle == handle && (!monitor || EqualRect(&d.monitor, monitor));
            });
        };
        for (auto it = recent.begin(); it != recent.end();)
            it = current(it->first, nullptr) ? std::next(it) : recent.erase(it);
        for (auto it = original.begin(); it != original.end();)
            it = current(it->first, &it->second.monitor) ? std::next(it) : original.erase(it);
        for (int i = 0; i < int(screens.size()); ++i)
        {
            const auto &d = screens[i];
            RECT wanted{};
            if (!target(p, i, d, wanted))
                continue;
            // If Explorer keeps taking the space back, stop after a few tries a minute.
            auto &times = recent[d.handle];
            times.erase(std::remove_if(times.begin(), times.end(), [&](ULONGLONG t) { return now - t > 60000; }), times.end());
            if (times.size() >= 6)
                continue;
            times.push_back(now);
            if (!original.count(d.handle))
                original[d.handle] = {d.monitor, d.work};
            // Set before the call: even a partly applied change is undone on restore.
            reclaimed = true;
            // Not broadcast: the settings-change broadcast makes app bars recompute, which hands the
            // space straight back to the hidden taskbar. Windows maximized afterwards use the new area.
            if (SystemParametersInfoW(SPI_SETWORKAREA, 0, &wanted, 0))
                changed = true;
        }
        return changed;
    }
    bool active() const { return reclaimed; }
    // Put back the snapshots that still match their display, then always broadcast: the broadcast
    // makes Explorer recompute every work area from its app bars, which also corrects a snapshot
    // taken before the taskbar changed size. wait=false never blocks the calling thread.
    void restore(bool wait = false)
    {
        for (auto &entry : original)
        {
            MONITORINFO info{sizeof(info)};
            if (!GetMonitorInfoW(entry.first, &info) || !EqualRect(&info.rcMonitor, &entry.second.monitor))
                continue;
            RECT r = entry.second.work;
            SystemParametersInfoW(SPI_SETWORKAREA, 0, &r, 0);
        }
        if (reclaimed)
            announceWorkArea(wait);
        original.clear();
        recent.clear();
        reclaimed = false;
    }
};
