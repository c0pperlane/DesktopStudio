#pragma once
#include <array>

// Joined desktop cards. Two free cards on the same display and surface whose edges touch
// (within about one DIP) and overlap along that edge melt into one card split in two:
// the corners on the shared side square off where the neighbour covers them, the stroke
// along the shared span is not drawn, and the upper or left card draws a faint divider.
//
// Joins are derived from geometry every time a card is placed or moved; nothing is stored in
// the profile. Pulling a card away (or Studio's Detach, which nudges it off) ends the join,
// and hand-edited coordinates that touch join exactly like dragged ones.
//
// Everything here works in physical pixels of one display.
enum JoinSide : int { JoinLeft = 0, JoinTop = 1, JoinRight = 2, JoinBottom = 3 };

struct JoinSpan
{
    int begin = 0, end = 0; // along the side, from the card's left or top edge; may exceed the card
    std::string id;
    bool operator==(const JoinSpan &o) const { return begin == o.begin && end == o.end && id == o.id; }
};

struct CardJoins
{
    std::array<std::vector<JoinSpan>, 4> sides;
    bool any() const
    {
        for (auto &side : sides)
            if (!side.empty()) return true;
        return false;
    }
    bool operator==(const CardJoins &o) const { return sides == o.sides; }
    bool operator!=(const CardJoins &o) const { return !(*this == o); }
};

struct JoinCard
{
    std::string id;
    RECT rect{};
    size_t screen = 0;
    std::string surface;
};

// Touching edges may be a pixel apart after DIP rounding at fractional scales.
inline int joinTolerance(unsigned dpi) { return std::max(1, MulDiv(1, int(dpi), 96)); }
// The shared stretch must be long enough to read as one card: a quarter of the shorter
// edge and at least 16 DIP. Cards that only touch at a corner stay separate.
inline int joinMinimumOverlap(unsigned dpi, int shorter) { return std::max(MulDiv(16, int(dpi), 96), shorter / 4); }

inline bool joinableSurface(const std::string &surface) { return surface == "desktop" || surface == "pinned"; }

inline CardJoins cardJoinsFor(const JoinCard &me, const std::vector<JoinCard> &all, unsigned dpi)
{
    CardJoins joins;
    if (!joinableSurface(me.surface) || IsRectEmpty(&me.rect)) return joins;
    const int tol = joinTolerance(dpi);
    const RECT &a = me.rect;
    for (const auto &other : all)
    {
        if (other.id == me.id || other.screen != me.screen || other.surface != me.surface || IsRectEmpty(&other.rect))
            continue;
        const RECT &b = other.rect;
        const int overlapY = std::min(a.bottom, b.bottom) - std::max(a.top, b.top);
        const int overlapX = std::min(a.right, b.right) - std::max(a.left, b.left);
        const int minY = joinMinimumOverlap(dpi, std::min(heightOf(a), heightOf(b)));
        const int minX = joinMinimumOverlap(dpi, std::min(widthOf(a), widthOf(b)));
        auto add = [&](JoinSide side, bool vertical) {
            if (vertical) joins.sides[side].push_back({b.top - a.top, b.bottom - a.top, other.id});
            else joins.sides[side].push_back({b.left - a.left, b.right - a.left, other.id});
        };
        if (overlapY >= minY)
        {
            if (std::abs(a.right - b.left) <= tol) add(JoinRight, true);
            else if (std::abs(a.left - b.right) <= tol) add(JoinLeft, true);
        }
        if (overlapX >= minX)
        {
            if (std::abs(a.bottom - b.top) <= tol) add(JoinBottom, false);
            else if (std::abs(a.top - b.bottom) <= tol) add(JoinTop, false);
        }
    }
    for (auto &side : joins.sides)
        std::sort(side.begin(), side.end(), [](const JoinSpan &x, const JoinSpan &y) {
            return x.begin != y.begin ? x.begin < y.begin : x.id < y.id;
        });
    return joins;
}

// Cards within this distance across the other axis count as neighbours: their edges take
// priority when snapping, and an edge a rounding pixel off theirs is lined up exactly.
constexpr int joinNeighbourReach = 48;
inline int crossGap(LONG a0, LONG a1, LONG b0, LONG b1) { return int(std::max(0L, std::max(a0, b0) - std::min(a1, b1))); }

// Integral DIP positions round to pixels independently of sizes, so at 125% or 150% a card
// that is flush with (or aligned to) a neighbour in DIPs can be a pixel off on screen. The card
// being placed moves its own edge onto the neighbour's when they are within the join tolerance:
// touching edges meet without a seam, and aligned outer strokes share one pixel column or row.
inline RECT closeJoinSeams(const JoinCard &me, const std::vector<JoinCard> &all, unsigned dpi)
{
    RECT r = me.rect;
    if (!joinableSurface(me.surface) || IsRectEmpty(&r)) return r;
    const int tol = joinTolerance(dpi), reach = MulDiv(joinNeighbourReach, int(dpi), 96);
    auto close = [&](LONG &edge, LONG target, LONG other) {
        // Never collapse the card: it keeps more than twice the tolerance along that axis.
        if (edge != target && std::abs(edge - target) <= tol && std::abs(other - target) > 2 * tol) edge = target;
    };
    for (const auto &other : all)
    {
        if (other.id == me.id || other.screen != me.screen || other.surface != me.surface || IsRectEmpty(&other.rect))
            continue;
        const RECT &b = other.rect;
        const int overlapY = std::min(r.bottom, b.bottom) - std::max(r.top, b.top);
        const int overlapX = std::min(r.right, b.right) - std::max(r.left, b.left);
        if (overlapY >= joinMinimumOverlap(dpi, std::min(heightOf(r), heightOf(b))))
        {
            close(r.right, b.left, r.left);
            close(r.left, b.right, r.right);
        }
        if (overlapX >= joinMinimumOverlap(dpi, std::min(widthOf(r), widthOf(b))))
        {
            close(r.bottom, b.top, r.top);
            close(r.top, b.bottom, r.bottom);
        }
        if (crossGap(r.top, r.bottom, b.top, b.bottom) <= reach)
        {
            close(r.left, b.left, r.right);
            close(r.right, b.right, r.left);
        }
        if (crossGap(r.left, r.right, b.left, b.right) <= reach)
        {
            close(r.top, b.top, r.bottom);
            close(r.bottom, b.bottom, r.top);
        }
    }
    return r;
}

// Corner order: top-left, top-right, bottom-right, bottom-left. A corner squares off when a
// neighbour on either adjoining side reaches into its rounded part; otherwise it stays round,
// so with cards of different widths only the covered corners change.
inline std::array<bool, 4> joinedSquareCorners(const CardJoins &joins, float width, float height, float radius,
                                               float unit = 1)
{
    std::array<bool, 4> square{};
    const float reach = radius + .5f;
    auto touches = [&](JoinSide side, bool nearEnd, float length) {
        for (auto &span : joins.sides[side])
        {
            const float begin = span.begin / unit, end = span.end / unit;
            if (nearEnd ? begin < reach : end > length - reach) return true;
        }
        return false;
    };
    square[0] = touches(JoinTop, true, width) || touches(JoinLeft, true, height);
    square[1] = touches(JoinTop, false, width) || touches(JoinRight, true, height);
    square[2] = touches(JoinBottom, false, width) || touches(JoinRight, false, height);
    square[3] = touches(JoinBottom, true, width) || touches(JoinLeft, false, height);
    return square;
}
inline std::array<float, 4> joinedCornerRadii(const CardJoins &joins, float width, float height, float radius,
                                              float unit = 1)
{
    radius = std::clamp(radius, 0.f, std::min(width, height) / 2);
    const auto square = joinedSquareCorners(joins, width, height, radius, unit);
    std::array<float, 4> radii{};
    for (int i = 0; i < 4; ++i) radii[size_t(i)] = square[size_t(i)] ? 0.f : radius;
    return radii;
}

// The stretch of a side where no stroke is drawn: the shared span less one stroke width at
// each end, so the perpendicular strokes of both cards meet the outline without a notch.
struct JoinOpening
{
    JoinSide side;
    float begin, end;
};
inline std::vector<JoinOpening> joinOpenings(const CardJoins &joins, float width, float height, float border,
                                             float unit = 1)
{
    std::vector<JoinOpening> openings;
    for (int s = 0; s < 4; ++s)
    {
        const float length = (s == JoinTop || s == JoinBottom) ? width : height;
        for (auto &span : joins.sides[size_t(s)])
        {
            const float begin = std::max(0.f, span.begin / unit) + border;
            const float end = std::min(length, span.end / unit) - border;
            if (end > begin) openings.push_back({JoinSide(s), begin, end});
        }
    }
    return openings;
}
inline bool joinStrokeHidden(const CardJoins &joins, JoinSide side, float along, float width, float height,
                             float border, float unit = 1)
{
    for (auto &opening : joinOpenings(joins, width, height, border, unit))
        if (opening.side == side && along > opening.begin && along < opening.end) return true;
    return false;
}

// The connected group of joined cards, starting from one card.
inline std::vector<std::string> joinedGroup(const std::string &start,
                                            const std::vector<std::pair<std::string, CardJoins>> &cards)
{
    std::vector<std::string> group{start};
    for (size_t i = 0; i < group.size(); ++i)
        for (auto &[id, joins] : cards)
        {
            if (id != group[i]) continue;
            for (auto &side : joins.sides)
                for (auto &span : side)
                    if (std::find(group.begin(), group.end(), span.id) == group.end()) group.push_back(span.id);
        }
    return group;
}

// A filled outline with an independent radius at each corner (top-left, top-right,
// bottom-right, bottom-left). Without joins all four match a rounded rectangle.
inline ID2D1PathGeometry *cornerPath(ID2D1Factory *factory, D2D1_RECT_F r, const std::array<float, 4> &radii)
{
    ID2D1PathGeometry *path = nullptr;
    ID2D1GeometrySink *sink = nullptr;
    if (!factory || FAILED(factory->CreatePathGeometry(&path))) return nullptr;
    if (FAILED(path->Open(&sink)))
    {
        release(path);
        return nullptr;
    }
    const float limit = std::max(0.f, std::min(r.right - r.left, r.bottom - r.top) / 2);
    auto rad = [&](int i) { return std::clamp(radii[size_t(i)], 0.f, limit); };
    auto arc = [&](D2D1_POINT_2F to, float radius) {
        if (radius <= 0) { sink->AddLine(to); return; }
        sink->AddArc(D2D1::ArcSegment(to, D2D1::SizeF(radius, radius), 0, D2D1_SWEEP_DIRECTION_CLOCKWISE,
                                      D2D1_ARC_SIZE_SMALL));
    };
    sink->BeginFigure(D2D1::Point2F(r.left + rad(0), r.top), D2D1_FIGURE_BEGIN_FILLED);
    sink->AddLine(D2D1::Point2F(r.right - rad(1), r.top));
    arc(D2D1::Point2F(r.right, r.top + rad(1)), rad(1));
    sink->AddLine(D2D1::Point2F(r.right, r.bottom - rad(2)));
    arc(D2D1::Point2F(r.right - rad(2), r.bottom), rad(2));
    sink->AddLine(D2D1::Point2F(r.left + rad(3), r.bottom));
    arc(D2D1::Point2F(r.left, r.bottom - rad(3)), rad(3));
    sink->AddLine(D2D1::Point2F(r.left, r.top + rad(0)));
    arc(D2D1::Point2F(r.left + rad(0), r.top), rad(0));
    sink->EndFigure(D2D1_FIGURE_END_CLOSED);
    if (FAILED(sink->Close())) release(path);
    release(sink);
    return path;
}

