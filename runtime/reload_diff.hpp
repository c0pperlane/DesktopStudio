#pragma once
// Pure rules for applying a new profile (or a new layout pass) to the tiles already on screen.
//
// Every tile is matched to the new layout by widget id (the n-th tile with an id pairs with the
// n-th placement of that id, so even a malformed profile with repeated ids pairs deterministically).
// For each pair the runtime keeps the window and decides what else to do:
//   kept     nothing changed: the window and its last frame stay as they are;
//   moved    only the bounds changed: the window glides there;
//   changed  the widget's settings changed: the content is re-rendered into the same surface
//            (and the window glides if its bounds changed too);
//   rebuilt  the window itself must differ (surface kind, owner, layered or composition surface,
//            display, DPI, widget type): a new window is rendered off screen first, shown beneath
//            the old one, and the old one fades out over it;
//   added    a new widget: rendered first, then faded in;
//   removed  the widget is gone: it fades out and its window is destroyed afterwards.
#include <map>
#include <string>
#include <vector>

namespace reloaddiff
{
enum class Change { kept, moved, changed, rebuilt, added, removed };
inline const char *name(Change c)
{
    switch (c)
    {
    case Change::kept: return "kept";
    case Change::moved: return "moved";
    case Change::changed: return "changed";
    case Change::rebuilt: return "rebuilt";
    case Change::added: return "added";
    default: return "removed";
    }
}
struct Item
{
    std::string id;
    std::string window;  // what the window must be like (see TileWindowSpec in reload_apply.hpp)
    std::string content; // the settings that decide what is drawn
    long left = 0, top = 0, right = 0, bottom = 0;
};
struct Entry
{
    std::string id;
    Change change = Change::kept;
    long before = -1, after = -1; // indexes into the two lists (-1: not there)
};

inline std::vector<Entry> diff(const std::vector<Item> &before, const std::vector<Item> &after)
{
    std::map<std::string, std::vector<long>> waiting; // id -> unmatched indexes into `before`, in order
    for (long i = 0; i < long(before.size()); ++i) waiting[before[size_t(i)].id].push_back(i);
    std::map<std::string, size_t> taken;
    std::vector<bool> matched(before.size(), false);
    std::vector<Entry> out;
    for (long j = 0; j < long(after.size()); ++j)
    {
        const auto &next = after[size_t(j)];
        Entry e{next.id, Change::added, -1, j};
        auto &queue = waiting[next.id];
        auto &n = taken[next.id];
        if (n < queue.size())
        {
            e.before = queue[n++];
            matched[size_t(e.before)] = true;
            const auto &old = before[size_t(e.before)];
            const bool sameRect = old.left == next.left && old.top == next.top && old.right == next.right && old.bottom == next.bottom;
            e.change = old.window != next.window   ? Change::rebuilt
                       : old.content != next.content ? Change::changed
                       : !sameRect                   ? Change::moved
                                                     : Change::kept;
        }
        out.push_back(e);
    }
    for (long i = 0; i < long(before.size()); ++i)
        if (!matched[size_t(i)]) out.push_back({before[size_t(i)].id, Change::removed, i, -1});
    return out;
}

// Self-test for the rules above. Returns 0 or the number of the first failing case.
inline int selfTest()
{
    auto item = [](const char *id, const char *window, const char *content, long x) {
        return Item{id, window, content, x, 0, x + 10, 10};
    };
    const std::vector<Item> before{item("clock", "top", "a", 0), item("cpu", "top", "b", 20), item("note", "desk", "c", 40),
                                   item("gone", "top", "d", 60), item("mem", "top", "e", 80), item("dup", "top", "f", 100),
                                   item("dup", "top", "g", 120)};
    const std::vector<Item> after{item("cpu", "top", "b", 0),     // moved (reordered in front of the clock)
                                  item("clock", "top", "a", 20),  // moved
                                  item("note", "desk", "c2", 40), // changed in place
                                  item("mem", "dock", "e", 80),   // rebuilt: a different kind of window
                                  item("new", "top", "h", 140),   // added
                                  item("dup", "top", "f", 100),   // first dup kept
                                  item("dup", "top", "g", 120)};  // second dup kept
    const auto d = diff(before, after);
    auto find = [&](const std::string &id, int nth = 0) -> const Entry * {
        for (const auto &e : d)
            if (e.id == id && nth-- == 0) return &e;
        return nullptr;
    };
    if (d.size() != 8) return 1;
    if (!find("cpu") || find("cpu")->change != Change::moved || find("cpu")->before != 1 || find("cpu")->after != 0) return 2;
    if (!find("clock") || find("clock")->change != Change::moved) return 3;
    if (!find("note") || find("note")->change != Change::changed) return 4;
    if (!find("mem") || find("mem")->change != Change::rebuilt) return 5;
    if (!find("new") || find("new")->change != Change::added || find("new")->before != -1) return 6;
    if (!find("gone") || find("gone")->change != Change::removed || find("gone")->after != -1 || find("gone")->before != 3) return 7;
    if (!find("dup", 0) || find("dup", 0)->change != Change::kept || find("dup", 0)->before != 5) return 8;
    if (!find("dup", 1) || find("dup", 1)->change != Change::kept || find("dup", 1)->before != 6) return 9;
    // Unchanged profile: everything kept.
    for (const auto &e : diff(before, before))
        if (e.change != Change::kept) return 10;
    // A content change and a move together count as changed (re-render, then glide).
    const auto both = diff({item("x", "top", "a", 0)}, {item("x", "top", "b", 5)});
    if (both.size() != 1 || both[0].change != Change::changed) return 11;
    // A window change wins over everything else.
    const auto win = diff({item("x", "top", "a", 0)}, {item("x", "dock", "b", 5)});
    if (win.size() != 1 || win[0].change != Change::rebuilt) return 12;
    // Everything removed / everything new.
    const auto none = diff(before, {});
    if (none.size() != before.size()) return 13;
    for (const auto &e : none)
        if (e.change != Change::removed) return 14;
    for (const auto &e : diff({}, after))
        if (e.change != Change::added) return 15;
    return 0;
}
} // namespace reloaddiff
