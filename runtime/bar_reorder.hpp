#pragma once
// Live reordering of bar widgets (top bar and dock/taskbar) while one is dragged.
// Included by main.cpp after dragDropSite(); the placement rules are bar_drag.hpp.
//
// The dragged widget follows the pointer along its bar (its row position is held across the bar,
// and on the other bar it moves into that bar's row). Whenever the slot it would land in changes,
// the bar is laid out by the real layout code (arrange) as if it had been dropped there, and every
// other item glides to its place in that layout (190 ms cubic ease-out, retargeted from wherever it
// is mid-glide), so the gap that opens is exactly where it will land. Dropping writes that order
// and group to the profile; the dragged widget glides from the pointer into its slot and the
// profile reload that follows finds every window already in place (reload_apply.hpp). Escape, a
// lost capture or a failed save glides everything back. Leaving the bars (towards the desktop)
// closes the gap again. With animations off everything moves at once.
#include "bar_drag.hpp"

bool layoutAnimationsAllowed()
{
    if (harness || contrast || !current.animations) return false;
    BOOL enabled = TRUE;
    SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &enabled, 0);
    return enabled != FALSE;
}
// Moves a tile to `to`, gliding from where it is now (also mid-glide) when animations are on.
void glideTile(Tile &t, const RECT &to, bool animate)
{
    auto running = std::find_if(hoverRects.begin(), hoverRects.end(), [&](const HoverRect &g) { return g.tile == &t; });
    if (running != hoverRects.end())
    {
        if (EqualRect(&running->to, &to)) return;
        hoverRects.erase(running);
    }
    if (EqualRect(&t.rect, &to)) return;
    if (animate && t.w.animate && t.visible && t.hwnd && !IsRectEmpty(&t.rect))
    {
        hoverRects.push_back({&t, t.rect, to, preciseMs()});
        setTick(TimerHoverExpansion, true, 16);
    }
    else
        positionTileWindow(t, to, harness, true);
}

struct BarReorder
{
    Tile *moving = nullptr;
    size_t screen = 0;
    std::string surface; // the bar the preview is on; empty while the pointer is off the bars
    bardrag::Slot slot;
    RECT landing{};                // where the dragged tile lands in the previewed layout
    std::map<Tile *, RECT> origin; // every bar tile and bar background on the display when the drag began
    uint64_t previews = 0;         // layouts computed (one per slot change)
    void clear()
    {
        moving = nullptr;
        surface.clear();
        slot = {};
        SetRectEmpty(&landing);
        origin.clear();
    }
} barReorder;

const RECT &barDragRect(const Tile &tile)
{
    auto it = barReorder.origin.find(const_cast<Tile *>(&tile));
    return it != barReorder.origin.end() ? it->second : tile.rect;
}
// True with `surface` set when p lies in the row of a bar of the dragged widget's display: across
// the bar within the items' extent as laid out when the drag began, along it anywhere on the bar.
bool barReorderRow(const Tile &moving, size_t screen, POINT p, std::string &surface)
{
    if (barReorder.moving != &moving || barReorder.screen != screen || screen >= monitors.size()) return false;
    for (const char *bar : {"top", "dock"})
    {
        const bool vertical = verticalDock(current, bar);
        LONG low = LONG_MAX, high = LONG_MIN;
        for (const auto &[tile, rect] : barReorder.origin)
            if (!tile->dockBacking && tile->w.surface == bar)
            {
                low = std::min(low, vertical ? rect.left : rect.top);
                high = std::max(high, vertical ? rect.right : rect.bottom);
            }
        if (low >= high) continue;
        const RECT area = edgeArea(current, int(screen), monitors[screen], bar, reserved);
        const LONG across = vertical ? p.x : p.y, along = vertical ? p.y : p.x;
        if (across >= low && across < high && along >= (vertical ? area.top : area.left) && along < (vertical ? area.bottom : area.right))
        {
            surface = bar;
            return true;
        }
    }
    return false;
}
bool barReorderEligible(const Tile &t)
{
    return edgeWidget(t.w) && !t.dockBacking && !t.resizeAxes && t.trayPressCell <= 0 && t.screen < monitors.size();
}
// The other items of a bar as they were laid out when the drag began.
std::vector<bardrag::Peer> barReorderPeers(const std::string &surface)
{
    std::vector<std::pair<long, bardrag::Peer>> sorted;
    const bool vertical = verticalDock(current, surface);
    for (const auto &[tile, rect] : barReorder.origin)
        if (!tile->dockBacking && tile != barReorder.moving && tile->w.surface == surface)
            sorted.push_back({vertical ? rect.top : rect.left,
                              {tile->w.id, tile->w.group, vertical ? rect.top : rect.left, vertical ? rect.bottom : rect.right}});
    std::sort(sorted.begin(), sorted.end(), [](auto &a, auto &b) { return a.first < b.first; });
    std::vector<bardrag::Peer> peers;
    for (auto &entry : sorted) peers.push_back(std::move(entry.second));
    return peers;
}
// The moving widget in `widgets` placed at `slot` of `surface` on the drag's display. Works on the
// parsed widgets (preview) and on the JSON records (save) alike.
template <class T, class IdOf, class SurfaceOf, class GroupOf>
size_t barReorderPlace(std::vector<T> &widgets, size_t from, const std::string &moving, size_t screen, const std::string &surface,
                       const bardrag::Slot &slot, IdOf idOf, SurfaceOf surfaceOf, GroupOf groupOf)
{
    std::set<std::string> row;
    for (const auto &w : current.widgets)
        if (w.surface == surface && w.id != moving && screen < monitors.size() && onDisplay(w, int(screen), monitors[screen]))
            row.insert(w.id);
    return bardrag::moveToSlot(widgets, from, slot,
                               [&](const T &w) { return row.count(idOf(w)) && surfaceOf(w) == surface; }, groupOf);
}
void barReorderGlideBack(bool animate)
{
    for (auto &[tile, rect] : barReorder.origin)
        if (tile != barReorder.moving) glideTile(*tile, rect, animate);
}
// Lays the bars out with the dragged widget at the current slot and moves everything else there.
void barReorderPreview(bool animate)
{
    Tile &t = *barReorder.moving;
    Profile hypo = current;
    auto it = std::find_if(hypo.widgets.begin(), hypo.widgets.end(), [&](const Widget &w) { return w.id == t.w.id; });
    if (it == hypo.widgets.end()) return;
    it->surface = barReorder.surface;
    it->group = barReorder.slot.group;
    barReorderPlace(hypo.widgets, size_t(it - hypo.widgets.begin()), t.w.id, barReorder.screen, barReorder.surface, barReorder.slot,
                    [](const Widget &w) { return w.id; }, [](const Widget &w) { return w.surface; },
                    [](const Widget &w) { return w.group; });
    barReorder.previews++;
    const auto layout = arrange(hypo, monitors, reserved);
    const size_t screen = barReorder.screen;
    for (auto &[tile, rect] : barReorder.origin)
    {
        if (tile->dockBacking)
        {
            RECT band = continuousBand(hypo, int(screen), monitors[screen], reserved, layout, tile->w.surface);
            if (!IsRectEmpty(&band)) glideTile(*tile, band, animate);
            continue;
        }
        auto placed = std::find_if(layout.begin(), layout.end(),
                                   [&](const Placed &p) { return p.monitor == screen && p.w->id == tile->w.id; });
        if (placed == layout.end()) continue;
        if (tile == &t)
            barReorder.landing = placed->rect;
        else
            glideTile(*tile, placed->rect, animate);
    }
}
// Called for every pointer move of a dragged tile. Returns true with `desired` set when the tile is
// being reordered along a bar of its display; false hands the move back to the caller (desktop
// placement, another display), after closing any gap that was open.
bool barReorderTrack(Tile &t, POINT p, const DropSite &site, RECT &desired)
{
    if (!barReorderEligible(t)) return false;
    const bool animate = layoutAnimationsAllowed();
    if (barReorder.moving != &t)
    {
        barReorder.clear();
        barReorder.moving = &t;
        barReorder.screen = t.screen;
        for (auto &other : tiles)
            if (other->screen == t.screen && edgeWidget(other->w) && other->hwnd) barReorder.origin[other.get()] = other->rect;
        for (auto &[key, back] : dockBackings)
            if (key.first == t.screen && back->hwnd) barReorder.origin[back.get()] = back->rect;
        // Carried above its neighbours while they slide underneath.
        if (!harness && t.hwnd && !(GetWindowLongPtrW(t.hwnd, GWL_STYLE) & WS_CHILD))
            SetWindowPos(t.hwnd, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    }
    if (site.screen != int(t.screen) || (site.surface != "top" && site.surface != "dock"))
    {
        if (!barReorder.surface.empty())
        {
            barReorder.surface.clear();
            barReorder.slot = {};
            SetRectEmpty(&barReorder.landing);
            barReorderGlideBack(animate);
        }
        return false;
    }
    const auto &display = monitors[t.screen];
    const bool vertical = verticalDock(current, site.surface);
    const RECT area = edgeArea(current, int(t.screen), display, site.surface, reserved);
    const auto slot = bardrag::dropSlot(barReorderPeers(site.surface), t.w.id, vertical ? area.top : area.left,
                                        vertical ? area.bottom : area.right, vertical ? p.y : p.x);
    if (site.surface != barReorder.surface || slot != barReorder.slot)
    {
        barReorder.surface = site.surface;
        barReorder.slot = slot;
        barReorderPreview(animate);
    }
    // Along the bar the tile keeps the grab offset; across it, it sits in the row it would land in.
    desired = t.dragOrigin;
    const LONG dx = p.x - t.dragStart.x, dy = p.y - t.dragStart.y;
    const RECT &row = IsRectEmpty(&barReorder.landing) ? t.dragOrigin : barReorder.landing;
    if (vertical)
        OffsetRect(&desired, row.left - desired.left, dy);
    else
        OffsetRect(&desired, dx, row.top - desired.top);
    return true;
}
// The drop: puts the moving record at the previewed slot. False when no preview is open for this
// bar (the caller then uses the position-based order).
bool barReorderSave(std::vector<Value> &widgets, Value &record, const Tile &t, size_t screen, const std::string &surface)
{
    if (barReorder.moving != &t || barReorder.surface != surface || barReorder.screen != screen) return false;
    record["group"] = barReorder.slot.group;
    auto from = std::find_if(widgets.begin(), widgets.end(), [&](const Value &v) { return &v == &record; });
    if (from == widgets.end()) return false;
    barReorderPlace(widgets, size_t(from - widgets.begin()), t.w.id, screen, surface, barReorder.slot,
                    [](const Value &v) { return v.get("id").str(); }, [](const Value &v) { return v.get("surface").str(); },
                    [](const Value &v) { return v.get("group").str("left"); });
    return true;
}
// After a saved drop: the tile glides from the pointer into its slot. The reload that follows finds
// it (and its neighbours) already on the way there and keeps those glides.
void barReorderSettle(Tile &t)
{
    if (barReorder.moving == &t && !IsRectEmpty(&barReorder.landing) && !IsRectEmpty(&t.dragPreview))
    {
        const bool animate = layoutAnimationsAllowed();
        positionTileWindow(t, t.dragPreview, harness, true);
        glideTile(t, barReorder.landing, animate);
    }
    barReorder.clear();
}
// Escape, a lost capture or a failed save: everything glides back. Returns true when it handled
// the dragged tile's own way back.
bool barReorderCancel(Tile &t)
{
    if (barReorder.moving != &t)
        return false;
    if (building || ending)
    {
        barReorder.clear();
        return false;
    }
    const bool animate = layoutAnimationsAllowed();
    barReorderGlideBack(animate);
    auto home = barReorder.origin.find(&t);
    const bool handled = home != barReorder.origin.end() && !IsRectEmpty(&t.dragPreview);
    if (handled)
    {
        positionTileWindow(t, t.dragPreview, harness, true);
        glideTile(t, home->second, animate);
    }
    barReorder.clear();
    return handled;
}

// Keyboard move (bar keyboard mode, Ctrl+Shift+Left/Right or Up/Down on a vertical dock): the
// focused widget moves one place along its bar, joining the next group at its near end when it
// passes the end of its own. Saved like a drop; the reload that follows glides the bar into place.
bool moveBarWidgetByKey(const std::string &id, int delta)
{
    auto it = std::find_if(tiles.begin(), tiles.end(), [&](const auto &t) { return t->w.id == id; });
    if (it == tiles.end() || !edgeWidget((*it)->w) || (*it)->screen >= monitors.size() || pointerOwner) return false;
    Tile &t = **it;
    const bool vertical = verticalDock(current, t.w.surface);
    auto along = [&](const RECT &r) { return vertical ? r.top : r.left; };
    static const char *order[] = {"left", "center", "right"};
    auto groupIndex = [](const std::string &g) { return g == "left" ? 0 : g == "center" ? 1 : 2; };
    std::map<std::string, int> before, count; // per group: peers ahead of the widget, peers in all
    for (auto &o : tiles)
        if (o.get() != &t && o->screen == t.screen && o->w.surface == t.w.surface && !o->dockBacking && edgeWidget(o->w))
        {
            count[o->w.group]++;
            if (o->w.group == t.w.group && along(o->rect) < along(t.rect)) before[o->w.group]++;
        }
    bardrag::Slot slot{t.w.group, before[t.w.group]};
    if (delta > 0)
    {
        if (slot.index < count[slot.group]) slot.index++;
        else if (groupIndex(slot.group) < 2) slot = {order[groupIndex(slot.group) + 1], 0};
        else return false;
    }
    else
    {
        if (slot.index > 0) slot.index--;
        else if (groupIndex(slot.group) > 0)
        {
            const std::string previous = order[groupIndex(slot.group) - 1];
            slot = {previous, count[previous]};
        }
        else return false;
    }
    std::string latest;
    try
    {
        if (!readBytes(layoutFile, latest) || latest != lastProfile) return false;
        auto doc = current.doc;
        auto &widgets = doc["widgets"].array;
        auto record = std::find_if(widgets.begin(), widgets.end(), [&](const Value &v) { return v.get("id").str() == id; });
        if (record == widgets.end()) return false;
        (*record)["group"] = slot.group;
        barReorderPlace(widgets, size_t(record - widgets.begin()), id, t.screen, t.w.surface, slot,
                        [](const Value &v) { return v.get("id").str(); }, [](const Value &v) { return v.get("surface").str(); },
                        [](const Value &v) { return v.get("group").str("left"); });
        auto updated = json::dump(doc);
        if (updated == lastProfile || !writeAtomic(layoutFile, updated)) return false;
        PostMessageW(control, Changed, 0, 0);
        return true;
    }
    catch (...)
    {
        return false;
    }
}
