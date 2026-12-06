#pragma once

// Free widget coordinates are serialized as whole DIPs. At fractional display scales,
// the last logical position can be a pixel short of the far edge after round-tripping.
inline int freeWidgetOffset(int dip, int widgetDips, int spanPixels, unsigned dpi)
{
    const int roomPixels = std::max(0, spanPixels - scaled(widgetDips, dpi));
    const int roomDips = std::max(0, MulDiv(spanPixels, 96, dpi) - widgetDips);
    if (dip > 0 && dip >= roomDips) return roomPixels;
    return std::clamp(scaled(dip, dpi), 0, roomPixels);
}

struct DragAxisPosition
{
    int dip, pixel, guide;
};

template<class Settings>
inline DragAxisPosition dragAxis(double raw, int widgetDips, int spanPixels, unsigned dpi,
                                 const Settings &settings, bool bypass,
                                 const std::vector<std::pair<int,int>> &siblings = {},
                                 const std::vector<bool> &adjacent = {},
                                 int leadPixel = -1, int trailPixel = -1)
{
    const int span = MulDiv(spanPixels, 96, dpi);
    const int room = std::max(0, span - widgetDips);
    if (widgetDips > span || widgetDips <= 0 || span <= 0) return {0,0,-1};
    int position = std::clamp(int(std::floor(raw + .5)), 0, room);
    int guide = -1;
    // Within the 6 DIP reach, the display's own guides and a neighbouring card's edges (one beside
    // or above/below this one, `adjacent`) beat a farther card's edges, and all of them beat a
    // card's center. Otherwise near-equal widths put a card's center or a distant card's edge a
    // few DIP from the edge being lined up, and the snap lands there instead of on the outer stroke.
    enum Tier { Near = 0, Far = 1, Center = 2 };
    int tier = 3;
    double nearest = 7.;
    Tier rank = Near;
    auto consider = [&](int candidate, int guidePixel) {
        if (candidate < 0 || candidate > room) return;
        const double distance = std::abs(raw - candidate);
        if (distance <= 6. && (rank < tier || (rank == tier && distance < nearest)))
        {
            nearest = distance;
            tier = rank;
            position = candidate;
            // Guide coordinates identify a pixel inside the display, including the far edge.
            guide = std::clamp(guidePixel, 0, std::max(0, spanPixels-1));
        }
    };
    if (settings.enabled && !bypass)
    {
        rank = Near;
        // leadPixel/trailPixel: the inner edge of a bar on the start/end side, in pixels from the
        // area's start (barInsets, main.cpp). That side's padding guides measure from it, and the
        // card can sit flush against it as well as against the area's own edge.
        const bool lead = leadPixel > 0 && leadPixel < spanPixels, trail = trailPixel > 0 && trailPixel < spanPixels;
        const int startPixel = lead ? leadPixel : 0, endPixel = trail ? trailPixel : spanPixels;
        const int first = lead ? MulDiv(leadPixel, 96, dpi) : 0;
        const int last = trail ? MulDiv(trailPixel, 96, dpi) - widgetDips : room;
        if (settings.edges)
        {
            consider(0, 0); consider(room, spanPixels);
            if (lead) consider(first, startPixel);
            if (trail) consider(last, endPixel);
        }
        if (settings.centers) consider((room + 1) / 2, spanPixels / 2);
        for (int inset : settings.paddings)
        {
            consider(first + inset, startPixel + scaled(inset, dpi));
            consider(last - inset, endPixel - scaled(inset, dpi));
        }
        const int size=scaled(widgetDips,dpi);
        auto siblingGuide=[&](int origin,int line){consider(MulDiv(origin,96,dpi),line);};
        for(size_t i=0;i<siblings.size();++i){
            const auto &[first,last]=siblings[i];
            const Tier edge=i<adjacent.size() && !adjacent[i]?Far:Near;
            rank=edge;
            if(settings.edges){
                siblingGuide(first,first);
                siblingGuide(last-size,last);
                siblingGuide(first-size,first);
                siblingGuide(last,last);
            }
            rank=Center;
            if(settings.centers)siblingGuide(first+(last-first-size+1)/2,(first+last)/2);
            rank=edge;
            for(int padding:settings.paddings){
                const int gap=scaled(padding,dpi);
                siblingGuide(last+gap,last+gap);
                siblingGuide(first-size-gap,first-gap);
            }
        }
    }
    return {position, freeWidgetOffset(position, widgetDips, spanPixels, dpi), guide};
}

// With the "work" reference every side measures from the inner edge of the Desktop Studio bar on
// it, reserved or not: the top bar's bottom edge, the dock's top (or inner side) edge. For a
// floating bar that is its visible face. Pixels from the area's left/top; -1 where no bar intrudes.
struct BarInsets { int left = -1, top = -1, right = -1, bottom = -1; };
inline BarInsets barInsetsFrom(const RECT &area, const std::vector<std::pair<std::string, RECT>> &bands)
{
    BarInsets out;
    const int w = area.right - area.left, h = area.bottom - area.top;
    for (const auto &[edge, b] : bands)
    {
        if (b.right <= b.left || b.bottom <= b.top) continue;
        if (edge == "top") { const int v = b.bottom - area.top; if (v > 0 && v < h && b.top < area.top + h / 2) out.top = std::max(out.top, v); }
        else if (edge == "bottom") { const int v = b.top - area.top; if (v > 0 && v < h && b.bottom > area.top + h / 2) out.bottom = out.bottom < 0 ? v : std::min(out.bottom, v); }
        else if (edge == "left") { const int v = b.right - area.left; if (v > 0 && v < w && b.left < area.left + w / 2) out.left = std::max(out.left, v); }
        else if (edge == "right") { const int v = b.left - area.left; if (v > 0 && v < w && b.right > area.left + w / 2) out.right = out.right < 0 ? v : std::min(out.right, v); }
    }
    return out;
}
