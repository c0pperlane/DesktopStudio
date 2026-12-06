#pragma once

// Live joins between desktop tiles. Geometry lives in widget_joins.hpp and painting in
// widget_joins_draw.hpp; this file keeps every tile's joins in step with where it sits.
//
// Dragging a joined card moves its whole group (every card connected to it through joins),
// as the group reads as one card. Holding Ctrl while dragging moves only the grabbed card,
// which tears it off the group. Snapping uses the grabbed card; the rest follow by the same
// offset and are stored at their new positions when the drop is saved.
bool positionTileWindow(Tile &t, RECT logical, bool offscreen, bool commit);
int tileRadius(const Tile &t, int width, int height);
void applyTileShape(Tile &t, HWND window, RECT logical, int radius, bool alphaSurface);

bool joinsDeferred = false;

inline RECT joinBody(const Tile &t) { return IsRectEmpty(&t.dragPreview) ? t.rect : t.dragPreview; }
inline bool joinableTile(const Tile &t)
{
    return !t.dockBacking && !edgeWidget(t.w) && joinableSurface(t.w.surface) && t.screen < monitors.size();
}
inline JoinCard joinCardOf(const Tile &t, const RECT &body) { return {t.w.id, body, t.screen, t.w.surface}; }
std::vector<JoinCard> joinCards(const Tile *moved = nullptr, RECT movedBody = {})
{
    std::vector<JoinCard> cards;
    // A layout pass may hold moved-from (empty) slots in `tiles` while it re-targets windows.
    for (auto &tile : tiles)
        if (tile && joinableTile(*tile)) cards.push_back(joinCardOf(*tile, tile.get() == moved ? movedBody : joinBody(*tile)));
    return cards;
}
inline unsigned joinDpi(const Tile &t) { return t.screen < monitors.size() ? monitors[t.screen].dpi : 96; }
Tile *tileById(const std::string &id)
{
    for (auto &tile : tiles)
        if (tile && tile->w.id == id) return tile.get();
    return nullptr;
}

// Only the tile being placed changes: its touching edge meets the neighbour's exactly.
RECT seamlessRect(const Tile &t, RECT logical)
{
    if (joinsDeferred || !joinableTile(t)) return logical;
    return closeJoinSeams(joinCardOf(t, logical), joinCards(&t, logical), joinDpi(t));
}
// While the layout is rebuilt (building), joins wait for refreshAllJoins once every tile is placed.
bool updateCardJoins(Tile &t, const RECT &logical)
{
    if (joinsDeferred || building) return false;
    CardJoins next;
    if (joinableTile(t)) next = cardJoinsFor(joinCardOf(t, logical), joinCards(&t, logical), joinDpi(t));
    if (next == t.joins) return false;
    t.joins = std::move(next);
    return true;
}
void reshapeJoined(Tile &t)
{
    if (!t.hwnd) return;
    const RECT body = joinBody(t);
    applyTileShape(t, t.hwnd, body, tileRadius(t, widthOf(body), heightOf(body)),
                   (GetWindowLongPtrW(t.hwnd, GWL_EXSTYLE) & WS_EX_NOREDIRECTIONBITMAP) != 0);
    invalidate(t, "card join");
}
// Recompute the joins of every tile except `moved` (whose new body is passed in).
void refreshNeighbourJoins(const Tile *moved, RECT body = {})
{
    if (joinsDeferred || building) return;
    const auto cards = joinCards(moved, body);
    for (auto &tile : tiles)
    {
        if (!tile || tile.get() == moved) continue;
        CardJoins next;
        if (joinableTile(*tile)) next = cardJoinsFor(joinCardOf(*tile, joinBody(*tile)), cards, joinDpi(*tile));
        if (next == tile->joins) continue;
        tile->joins = std::move(next);
        reshapeJoined(*tile);
    }
}
void refreshAllJoins() { refreshNeighbourJoins(nullptr); }
// After a layout pass that placed tiles straight from arrange(): close rounding seams, then
// bring every join up to date.
void settleJoins()
{
    if (joinsDeferred || building) return;
    std::vector<Tile *> list;
    for (auto &tile : tiles)
        if (tile && joinableTile(*tile) && IsRectEmpty(&tile->dragPreview)) list.push_back(tile.get());
    for (Tile *t : list)
    {
        const RECT closed = seamlessRect(*t, t->rect);
        if (!EqualRect(&closed, &t->rect) && t->hwnd) positionTileWindow(*t, closed, harness, true);
    }
    refreshAllJoins();
}

// Before the first windows are made: close rounding seams and work out every join, so each
// tile is shaped once with its final corners.
std::map<std::string, CardJoins> prepareJoins(std::vector<Placed> &placement, const std::vector<Display> &screens)
{
    std::vector<JoinCard> cards;
    for (auto &p : placement)
        if (!edgeWidget(*p.w) && joinableSurface(p.w->surface) && p.monitor < screens.size())
            cards.push_back({p.w->id, p.rect, p.monitor, p.w->surface});
    for (auto &card : cards)
        card.rect = closeJoinSeams(card, cards, screens[card.screen].dpi);
    std::map<std::string, CardJoins> joins;
    for (auto &card : cards)
    {
        joins[card.id] = cardJoinsFor(card, cards, screens[card.screen].dpi);
        for (auto &p : placement)
            if (p.w->id == card.id) p.rect = card.rect;
    }
    return joins;
}

void beginJoinedDrag(Tile &t)
{
    t.dragGroup.clear();
    if (!joinableTile(t) || !t.joins.any()) return;
    std::vector<std::pair<std::string, CardJoins>> cards;
    for (auto &tile : tiles)
        if (tile && joinableTile(*tile)) cards.push_back({tile->w.id, tile->joins});
    for (auto &id : joinedGroup(t.w.id, cards))
        if (Tile *member = tileById(id); member && member != &t && !member->pressed)
            t.dragGroup.push_back({id, member->rect});
}
bool inDragGroup(const Tile &t, const Tile &other)
{
    for (auto &[id, origin] : t.dragGroup)
        if (id == other.w.id) return true;
    return false;
}
// Position the grabbed tile and, when `together`, the rest of its group by the same offset;
// otherwise the rest stay where they were. Joins update once, after every window moved.
void moveDraggedGroup(Tile &t, const RECT &desired, bool together)
{
    joinsDeferred = !t.dragGroup.empty();
    if (!EqualRect(&desired, &t.dragPreview))
    {
        positionTileWindow(t, desired, false, false);
        t.dragPreview = desired;
    }
    for (auto &[id, origin] : t.dragGroup)
    {
        Tile *member = tileById(id);
        if (!member) continue;
        RECT next = origin;
        if (together) OffsetRect(&next, desired.left - t.dragOrigin.left, desired.top - t.dragOrigin.top);
        const RECT body = joinBody(*member);
        if (EqualRect(&next, &body)) continue;
        positionTileWindow(*member, next, false, false);
        if (EqualRect(&next, &member->rect)) SetRectEmpty(&member->dragPreview);
        else member->dragPreview = next;
    }
    if (!joinsDeferred) return;
    joinsDeferred = false;
    refreshAllJoins();
}
void endJoinedDrag(Tile &t)
{
    for (auto &[id, origin] : t.dragGroup)
        if (Tile *member = tileById(id))
        {
            const bool moved = !IsRectEmpty(&member->dragPreview);
            SetRectEmpty(&member->dragPreview);
            if (moved) positionTileWindow(*member, member->rect, false, false);
        }
    t.dragGroup.clear();
    refreshAllJoins();
}

// Writes the group's new positions into `doc` (same display and surface as the grabbed card).
// Returns the member positions to commit once the profile is saved.
struct GroupMove
{
    Tile *member;
    RECT rect;
    int x, y;
    std::string reference;
};
std::vector<GroupMove> joinedGroupDrop(const Tile &t, Value &doc, const Display &d,
                                                     POINT logical, const RECT &area, const std::string &reference)
{
    std::vector<GroupMove> moves;
    const int spanX = MulDiv(widthOf(area), 96, d.dpi), spanY = MulDiv(heightOf(area), 96, d.dpi);
    auto dipIn = [&](const Widget &w, const RECT &origin, bool x) {
        if (w.positionReference == reference) return x ? w.x : w.y;
        return x ? MulDiv(origin.left - area.left, 96, d.dpi) : MulDiv(origin.top - area.top, 96, d.dpi);
    };
    const int dx = logical.x - dipIn(t.w, t.dragOrigin, true), dy = logical.y - dipIn(t.w, t.dragOrigin, false);
    for (auto &[id, origin] : t.dragGroup)
    {
        Tile *member = tileById(id);
        if (!member || IsRectEmpty(&member->dragPreview)) continue;
        const auto size = freeSize(member->w, area, d.dpi);
        const int x = std::clamp(dipIn(member->w, origin, true) + dx, 0, std::max(0, spanX - int(size.cx)));
        const int y = std::clamp(dipIn(member->w, origin, false) + dy, 0, std::max(0, spanY - int(size.cy)));
        for (auto &v : doc["widgets"].array)
            if (v.get("id").str() == id)
            {
                v["x"] = x;
                v["y"] = y;
                v["positionReference"] = reference;
            }
        const LONG left = area.left + freeWidgetOffset(x, size.cx, widthOf(area), d.dpi);
        const LONG top = area.top + freeWidgetOffset(y, size.cy, heightOf(area), d.dpi);
        moves.push_back({member, {left, top, left + widthOf(origin), top + heightOf(origin)}, x, y, reference});
    }
    return moves;
}
void commitJoinedGroupDrop(const std::vector<GroupMove> &moves)
{
    for (auto &move : moves)
    {
        Tile *member = move.member;
        const RECT &rect = move.rect;
        member->w.x = move.x;
        member->w.y = move.y;
        member->w.positionReference = move.reference;
        auto widget = std::find_if(current.widgets.begin(), current.widgets.end(),
                                   [&](const Widget &w) { return w.id == member->w.id; });
        if (widget != current.widgets.end())
        {
            widget->x = member->w.x;
            widget->y = member->w.y;
            widget->positionReference = member->w.positionReference;
        }
        SetRectEmpty(&member->dragPreview);
        member->rect = rect;
        positionTileWindow(*member, rect, false, true);
    }
}
