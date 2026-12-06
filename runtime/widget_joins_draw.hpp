#pragma once

// Direct2D painting for joined desktop cards (geometry in widget_joins.hpp).
// Paints a joined card face in DIPs: the outline in `edge`, the face in `face`, the shared
// spans open, and a faint divider on the bottom and right seams (the other card leaves its
// top and left seams plain, so each seam has exactly one divider).
inline bool paintJoinedFace(ID2D1Factory *factory, ID2D1RenderTarget *r, ID2D1SolidColorBrush *brush,
                            ID2D1Brush *faceBrush, D2D1_RECT_F outer, float radius, float border,
                            const CardJoins &joins, float pixelsPerDip, unsigned edge, unsigned face,
                            unsigned divider)
{
    const float w = outer.right - outer.left, h = outer.bottom - outer.top;
    const auto radii = joinedCornerRadii(joins, w, h, radius, pixelsPerDip);
    std::array<float, 4> innerRadii{};
    for (int i = 0; i < 4; ++i) innerRadii[size_t(i)] = std::max(0.f, radii[size_t(i)] - border);
    auto inner = D2D1::RectF(outer.left + border, outer.top + border, outer.right - border, outer.bottom - border);
    ID2D1PathGeometry *outline = cornerPath(factory, outer, radii);
    ID2D1PathGeometry *body = inner.right > inner.left && inner.bottom > inner.top ? cornerPath(factory, inner, innerRadii)
                                                                                     : nullptr;
    if (!outline)
    {
        release(body);
        return false;
    }
    brush->SetColor(rgb(edge));
    r->FillGeometry(outline, brush);
    brush->SetColor(rgb(face));
    ID2D1Brush *fill = faceBrush ? faceBrush : brush;
    if (body) r->FillGeometry(body, fill);
    for (auto &opening : joinOpenings(joins, w, h, border, pixelsPerDip))
    {
        D2D1_RECT_F gap{};
        switch (opening.side)
        {
        case JoinTop: gap = D2D1::RectF(outer.left + opening.begin, outer.top, outer.left + opening.end, outer.top + border); break;
        case JoinBottom: gap = D2D1::RectF(outer.left + opening.begin, outer.bottom - border, outer.left + opening.end, outer.bottom); break;
        case JoinLeft: gap = D2D1::RectF(outer.left, outer.top + opening.begin, outer.left + border, outer.top + opening.end); break;
        default: gap = D2D1::RectF(outer.right - border, outer.top + opening.begin, outer.right, outer.top + opening.end); break;
        }
        brush->SetColor(rgb(face));
        r->FillRectangle(gap, fill);
        if (opening.side != JoinBottom && opening.side != JoinRight) continue;
        // One physical pixel on the seam, kept clear of the rounded parts of the outline.
        const float hair = 1.f / pixelsPerDip;
        const float inset = std::max(radius, 10.f);
        const float length = opening.side == JoinBottom ? w : h;
        const float a = std::max(opening.begin, inset), b = std::min(opening.end, length - inset);
        if (b - a < 8) continue;
        brush->SetColor(rgb(divider));
        if (opening.side == JoinBottom)
            r->FillRectangle(D2D1::RectF(outer.left + a, outer.bottom - hair, outer.left + b, outer.bottom), brush);
        else
            r->FillRectangle(D2D1::RectF(outer.right - hair, outer.top + a, outer.right, outer.top + b), brush);
    }
    release(body);
    release(outline);
    return true;
}
inline bool fillJoinedSilhouette(ID2D1Factory *factory, ID2D1RenderTarget *r, ID2D1Brush *fill, D2D1_RECT_F outer,
                                 float radius, const CardJoins &joins, float pixelsPerDip)
{
    const auto radii = joinedCornerRadii(joins, outer.right - outer.left, outer.bottom - outer.top, radius, pixelsPerDip);
    ID2D1PathGeometry *outline = cornerPath(factory, outer, radii);
    if (!outline) return false;
    r->FillGeometry(outline, fill);
    release(outline);
    return true;
}
