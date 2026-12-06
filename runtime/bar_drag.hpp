#pragma once
// Pure placement rules for dragging a widget along a bar (top bar or dock/taskbar).
//
// While a bar widget is dragged the runtime asks dropSlot() where it would land: a group (left,
// center or right) and an index among the other items of that group. The answer is taken from the
// row as it was laid out when the drag began, so neighbours sliding aside to open the gap never
// feed back into the hit test (no oscillation). moveToSlot() then applies a slot to any ordered
// list (the parsed widgets for the live preview, the JSON records when the drop is saved), so the
// preview and the saved order always agree.
#include <string>
#include <vector>
#include <algorithm>

namespace bardrag
{
// One other item on the bar, by its extent along the bar (x for a horizontal bar, y for a vertical one).
struct Peer
{
    std::string id, group;
    long start = 0, end = 0;
};
struct Slot
{
    std::string group;
    int index = 0;
    bool operator==(const Slot &o) const { return group == o.group && index == o.index; }
    bool operator!=(const Slot &o) const { return !(*this == o); }
};

// The bar is split in thirds when the pointer is not over an item: the same zones a drop used before
// live reordering existed, so a drop between groups lands where it always did.
inline std::string zoneGroup(long along, long span)
{
    if (span <= 0) return "left";
    return along < span / 3 ? "left" : along > span * 2 / 3 ? "right" : "center";
}

// Where a widget dropped at `pointer` (along the bar) lands. Over another item, it joins that
// item's group; elsewhere the third of the bar decides. The index counts the group's other items
// whose midpoint lies before the pointer (an item is passed once the pointer crosses its middle).
inline Slot dropSlot(const std::vector<Peer> &peers, const std::string &moving, long areaStart, long areaEnd, long pointer)
{
    Slot slot;
    for (const auto &p : peers)
        if (p.id != moving && pointer >= p.start && pointer < p.end)
        {
            slot.group = p.group;
            break;
        }
    if (slot.group.empty()) slot.group = zoneGroup(pointer - areaStart, areaEnd - areaStart);
    for (const auto &p : peers)
        if (p.id != moving && p.group == slot.group && pointer >= p.start + (p.end - p.start) / 2) ++slot.index;
    return slot;
}

// Moves list[from] so that it becomes item `slot.index` of the group among the elements for which
// inRow() is true (the other items on the same bar of the same display). With no peer in that
// group the element keeps its place in the list (only its group changes, which the caller sets).
// Returns the element's new position.
template <class T, class InRow, class GroupOf>
size_t moveToSlot(std::vector<T> &list, size_t from, const Slot &slot, InRow inRow, GroupOf groupOf)
{
    if (from >= list.size()) return from;
    std::vector<size_t> peers; // positions after the element is taken out
    for (size_t i = 0, k = 0; i < list.size(); ++i)
    {
        if (i == from) continue;
        if (inRow(list[i]) && groupOf(list[i]) == slot.group) peers.push_back(k);
        ++k;
    }
    if (peers.empty()) return from;
    const size_t index = size_t(std::clamp(slot.index, 0, int(peers.size())));
    const size_t to = index < peers.size() ? peers[index] : peers.back() + 1;
    T moving = std::move(list[from]);
    list.erase(list.begin() + long(from));
    list.insert(list.begin() + long(to), std::move(moving));
    return to;
}

// Self-test for the rules above. Returns 0 or the number of the first failing case.
inline int selfTest()
{
    // A 1200 px bar: left group a(0-100) b(100-200); center c(550-650); right d(1100-1200).
    const std::vector<Peer> row{{"a", "left", 0, 100}, {"b", "left", 100, 200}, {"c", "center", 550, 650},
                                {"d", "right", 1100, 1200}, {"m", "left", 200, 300}};
    auto at = [&](long x) { return dropSlot(row, "m", 0, 1200, x); };
    if (at(10) != Slot{"left", 0}) return 1;          // before a's middle
    if (at(60) != Slot{"left", 1}) return 2;          // past a's middle
    if (at(160) != Slot{"left", 2}) return 3;         // past b's middle: end of the left group
    if (at(250) != Slot{"left", 2}) return 4;         // over its own old place (ignored), still the left third
    if (at(420) != Slot{"center", 0}) return 5;       // empty space in the middle third, before c
    if (at(620) != Slot{"center", 1}) return 6;       // over c, past its middle
    if (at(560) != Slot{"center", 0}) return 7;       // over c, before its middle
    if (at(390) != Slot{"left", 2}) return 8;         // just inside the left third (< 400)
    if (at(401) != Slot{"center", 0}) return 9;       // group boundary at a third of the span
    if (at(801) != Slot{"right", 0}) return 10;       // right third, before d
    if (at(1190) != Slot{"right", 1}) return 11;      // after d's middle
    if (at(-5) != Slot{"left", 0}) return 12;         // past the start of the bar
    if (dropSlot({}, "m", 0, 0, 10) != Slot{"left", 0}) return 13; // degenerate bar
    // A pointer over a peer wins over the zone: a long left group reaching into the middle third.
    const std::vector<Peer> wide{{"a", "left", 0, 600}, {"m", "center", 700, 800}};
    if (dropSlot(wide, "m", 0, 1200, 200) != Slot{"left", 0}) return 14;
    if (dropSlot(wide, "m", 0, 1200, 590) != Slot{"left", 1}) return 15;

    struct E { std::string id, group; bool row; };
    auto order = [](const std::vector<E> &l) { std::string s; for (auto &e : l) s += e.id; return s; };
    auto inRow = [](const E &e) { return e.row; };
    auto group = [](const E &e) { return e.group; };
    // x is on another bar (not in the row) and must keep its place relative to the row.
    std::vector<E> list{{"a", "left", true}, {"x", "left", false}, {"b", "left", true}, {"m", "left", true}, {"c", "center", true}};
    auto l = list;
    moveToSlot(l, 3, {"left", 0}, inRow, group);
    if (order(l) != "maxbc") return 20;
    l = list;
    moveToSlot(l, 3, {"left", 1}, inRow, group);
    if (order(l) != "axmbc") return 21; // before b
    l = list;
    moveToSlot(l, 0, {"left", 2}, inRow, group);
    if (order(l) != "xbmac") return 22; // after m (the last left peer)
    l = list;
    moveToSlot(l, 3, {"center", 1}, inRow, group);
    if (order(l) != "axbcm") return 23; // after c
    l = list;
    moveToSlot(l, 0, {"center", 0}, inRow, group);
    if (order(l) != "xbmac") return 24; // before c
    l = list;
    moveToSlot(l, 3, {"right", 0}, inRow, group);
    if (order(l) != "axbmc") return 25; // empty group: stays in place
    l = list;
    moveToSlot(l, 3, {"left", 9}, inRow, group);
    if (order(l) != "axbmc") return 26; // index past the end clamps to after the last peer
    return 0;
}
} // namespace bardrag
