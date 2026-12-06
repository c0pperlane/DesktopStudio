#pragma once
#include <limits>

enum class EdgeFace
{
    floating,
    top,
    bottom,
    left,
    right
};

inline EdgeFace attachedFace(const Profile &p, const Widget &w)
{
    if (surfaceEdgeStyle(p, w.surface) == "floating")
        return EdgeFace::floating;
    if (w.surface == "top")
        return EdgeFace::top;
    if (p.dockEdge == "left")
        return EdgeFace::left;
    return p.dockEdge == "right" ? EdgeFace::right : EdgeFace::bottom;
}

inline EdgeFace itemFace(const Profile &p,const Widget &w)
{
    return continuousItem(p,w)?EdgeFace::floating:attachedFace(p,w);
}
inline bool meltItem(const Profile &p,const Widget &w)
{
    return edgeWidget(w) && !continuousItem(p,w) && surfaceEdgeStyle(p,w.surface)=="melt";
}

// All four outlines use the same two quarter circles in (along edge, away from edge) coordinates.
// The inner fill meets the monitor too, so no stroke is painted across the attachment seam.
struct EdgeShape
{
    EdgeFace face;
    float width, height, length, depth, shoulder, radius;
    unsigned ends;
    float returnDepth;
    bool vertical() const
    {
        return face == EdgeFace::left || face == EdgeFace::right;
    }
    EdgeShape(EdgeFace edge, float w, float h, float corner, bool melt, float unit = 1,bool backing=false,
              unsigned cornerEnds=0,float availableReturn=std::numeric_limits<float>::max())
        : face(edge), width(w), height(h), length(vertical() ? h : w), depth(vertical() ? w : h),
          ends(melt && edge!=EdgeFace::floating?cornerEnds:0)
    {
        shoulder = !melt || face==EdgeFace::floating ? 0 : backing
            ? backingShoulder(length,depth,corner,unit) : meltShoulder(length,depth,corner,unit);
        radius = exposedCornerRadius(length,depth,corner,shoulder);
        returnDepth=ends?std::min(shoulder,availableReturn):0;
    }
    D2D1_POINT_2F point(float u, float v) const
    {
        switch (face)
        {
        case EdgeFace::left:
            return {v, u};
        case EdgeFace::right:
            return {width - v, u};
        case EdgeFace::bottom:
            return {u, height - v};
        default:
            return {u, v};
        }
    }
    template <class Move, class Line, class Curve>
    void trace(float inset, Move move, Line line, Curve curve) const
    {
        constexpr float k = .55228475f;
        const float s = shoulder, r = std::max(0.f, radius - inset);
        const float a = s + inset, b = length - a, free = depth - inset;
        const float tail=returnDepth;
        if (ends&1)
        {
            move(point(-inset,-inset));
            if(tail>0){
                line(point(-inset,depth+tail));
                curve(point(-inset,depth+tail-k*(tail+inset)),point(tail-k*(tail+inset),free),point(tail,free));
            }else line(point(-inset,free));
        }
        else
        {
            if(s>0){
                move(point(0,-inset));
                curve(point(k*a,-inset),point(a,s-k*a),point(a,s));
            }else move(point(a,0));
            line(point(a,free-r));
            if(r>0)curve(point(a,free-r+k*r),point(a+r-k*r,free),point(a+r,free));
        }
        if (ends&2)
        {
            if(tail>0){
                line(point(length-tail,free));
                curve(point(length-tail+k*(tail+inset),free),point(length+inset,depth+tail-k*(tail+inset)),
                      point(length+inset,depth+tail));
            }else line(point(length+inset,free));
            line(point(length+inset,-inset));
        }else{
            line(point(b-r,free));
            if(r>0)curve(point(b-r+k*r,free),point(b,free-r+k*r),point(b,free-r));
            if(s>0){
                line(point(b,s));
                curve(point(b,s-k*a),point(length-k*a,-inset),point(length,-inset));
            }else line(point(b,0));
        }
    }
    ID2D1PathGeometry *geometry(ID2D1Factory *factory, float inset) const
    {
        ID2D1PathGeometry *path = nullptr;
        ID2D1GeometrySink *sink = nullptr;
        if (FAILED(factory->CreatePathGeometry(&path)))
            return nullptr;
        if (FAILED(path->Open(&sink)))
        {
            release(path);
            return nullptr;
        }
        trace(
            inset, [&](D2D1_POINT_2F p) { sink->BeginFigure(p, D2D1_FIGURE_BEGIN_FILLED); },
            [&](D2D1_POINT_2F p) { sink->AddLine(p); },
            [&](D2D1_POINT_2F a, D2D1_POINT_2F b, D2D1_POINT_2F c) { sink->AddBezier({a, b, c}); });
        sink->EndFigure(D2D1_FIGURE_END_CLOSED);
        if (FAILED(sink->Close()))
            release(path);
        release(sink);
        return path;
    }
    float endInset(float inward) const
    {
        return edgeEndInset(inward,depth,shoulder,radius);
    }
    float returnWidth(float inward) const
    {
        float dy=std::clamp(depth+returnDepth-inward,0.f,returnDepth);
        return returnDepth-std::sqrt(std::max(0.f,returnDepth*returnDepth-dy*dy));
    }
    // D2D flattens concave Beziers to chords. Near a pixel boundary a
    // chord can paint the tangent pixel just outside the ideal circular arc.
    int coveredInset(float v) const
    {
        float tolerance=v>0 && v<shoulder?D2D1_DEFAULT_FLATTENING_TOLERANCE:0.f;
        return std::max(0,int(std::floor(endInset(v)-tolerance)));
    }
    int coveredReturn(float v) const
    {
        return int(std::ceil(returnWidth(v)+D2D1_DEFAULT_FLATTENING_TOLERANCE));
    }
    bool contains(float x, float y) const
    {
        float u = vertical() ? y : x;
        float v = face == EdgeFace::left     ? x
                  : face == EdgeFace::right  ? width - x
                  : face == EdgeFace::bottom ? height - y
                                             : y;
        if(u<0 || u>length || v<0 || v>depth+returnDepth)return false;
        if(v>depth){
            float span=returnWidth(v);
            return ((ends&1) && u<=span) || ((ends&2) && length-u<=span);
        }
        float inset=endInset(v);
        return ((ends&1) || u>=inset) && ((ends&2) || length-u>=inset);
    }
    bool coversPixel(float x,float y) const
    {
        float u=vertical()?y:x;
        float v=face==EdgeFace::left?x:face==EdgeFace::right?width-x:face==EdgeFace::bottom?height-y:y;
        if(u<0 || u>=length || v<0 || v>=depth+returnDepth)return false;
        if(v>depth){
            float span=float(coveredReturn(v-.5f));
            return ((ends&1) && u<span) || ((ends&2) && length-u<span);
        }
        float inset=float(coveredInset(v-.5f));
        return ((ends&1) || u>=inset) && ((ends&2) || length-u>=inset);
    }
    // Only pixels that lie wholly inside the contour, for masks that must not extend
    // under the antialiased rim (such as the native blur behind a translucent face).
    HRGN interiorRegion() const { return region(false,true); }
    HRGN region(bool alpha,bool interior=false) const
    {
        // The contour narrows monotonically with distance from the monitor. For alpha surfaces
        // include any pixel touched by it, even the near-horizontal tips of concave shoulders.
        // Redirected windows use the centre of each pixel for their binary silhouette.
        HRGN result = CreateRectRgn(0, 0, 0, 0);
        HRGN strip = CreateRectRgn(0, 0, 0, 0);
        if (!result || !strip)
        {
            if (result) DeleteObject(result);
            if (strip) DeleteObject(strip);
            return nullptr;
        }
        const int extent=int(length), thickness=int(depth), tail=int(std::ceil(returnDepth));
        auto stripRun=[&](int left,int right,int begin,int end){
            if(right<=left || end<=begin)return;
            auto a=point(float(left),float(begin)),b=point(float(right),float(end));
            int x=face==EdgeFace::right?tail:0,y=face==EdgeFace::bottom?tail:0;
            SetRectRgn(strip,x+int(std::min(a.x,b.x)),y+int(std::min(a.y,b.y)),
                            x+int(std::max(a.x,b.x)),y+int(std::max(a.y,b.y)));
            CombineRgn(result,result,strip,RGN_OR);
        };
        int run=0, previous=-1;
        for(int v=0;v<=thickness;++v)
        {
            float distance = endInset(float(v) + (!alpha && v < thickness ? .5f : 0.f));
            // The contour narrows with distance, so a row's far edge is its narrowest point.
            int inset = interior ? int(std::ceil(endInset(std::min(float(v + 1), depth)) - .001f))
                      : alpha ? coveredInset(float(v)) : int(std::ceil(distance - .5f));
            inset = v == thickness ? -1 : std::clamp(inset, 0, extent / 2);
            if (inset == previous) continue;
            if (previous >= 0)
            {
                stripRun(ends&1?0:previous,ends&2?extent:extent-previous,run,v);
            }
            previous = inset;
            run = v;
        }
        // Below the logical free rim the two tails are disjoint; the space
        // between them must remain transparent to painting and input.
        for(int v=thickness;v<thickness+tail;++v){
            float at=v+(alpha?0.f:.5f);
            float span=returnWidth(at);
            int cells=interior?std::max(0,int(std::floor(returnWidth(float(v+1))+.001f)))
                     :alpha?coveredReturn(at):int(std::floor(span+.5f));
            if(ends&1)stripRun(0,cells,v,v+1);
            if(ends&2)stripRun(extent-cells,extent,v,v+1);
        }
        DeleteObject(strip);
        return result;
    }
};

inline LONG iconCornerInset(float radius,float gap,LONG border)
{
    float inner=std::max(0.f,radius-border),dy=std::max(0.f,radius-gap);
    return LONG(std::ceil(std::max(float(border),radius-std::sqrt(std::max(0.f,inner*inner-dy*dy)))));
}

// Position a physical-pixel bitmap inside the inner quarter circle at each
// free corner. Moving along the edge preserves the requested artwork size.
inline RECT meltIconBox(EdgeFace face,const RECT &body,RECT room,RECT icon,float radius,LONG border)
{
    const bool vertical=face==EdgeFace::left || face==EdgeFace::right;
    if(face==EdgeFace::top)room.bottom=std::min(room.bottom,body.bottom-border);
    if(face==EdgeFace::bottom)room.top=std::max(room.top,body.top+border);
    if(face==EdgeFace::left)room.right=std::min(room.right,body.right-border);
    if(face==EdgeFace::right)room.left=std::max(room.left,body.left+border);
    LONG size=std::min({icon.right-icon.left,room.right-room.left,room.bottom-room.top});
    for(;size>0;--size){
        LONG x=std::clamp(icon.left+(icon.right-icon.left-size+1)/2,room.left,room.right-size);
        LONG y=std::clamp(icon.top+(icon.bottom-icon.top-size+1)/2,room.top,room.bottom-size);
        float freeGap=face==EdgeFace::top?body.bottom-y-size : face==EdgeFace::bottom?y-body.top :
                      face==EdgeFace::left?body.right-x-size : x-body.left;
        LONG inset=iconCornerInset(radius,freeGap,border);
        LONG lo=vertical?std::max(room.top,body.top+inset):std::max(room.left,body.left+inset);
        LONG hi=(vertical?std::min(room.bottom,body.bottom-inset):std::min(room.right,body.right-inset))-size;
        if(lo>hi)continue;
        if(vertical)y=std::clamp(y,lo,hi);else x=std::clamp(x,lo,hi);
        return {x,y,x+size,y+size};
    }
    return {};
}

struct EdgePaths
{
    ID2D1PathGeometry *outer = nullptr, *inner = nullptr;
    EdgeFace face = EdgeFace::floating;
    float width = 0, height = 0, radius = 0, shoulder = 0, pen = 0;
    unsigned ends=0;
    float returnDepth=0;
    ~EdgePaths()
    {
        release(outer);
        release(inner);
    }
    bool prepare(ID2D1Factory *factory, const EdgeShape &s, float border)
    {
        if (!inner || face != s.face || width != s.width || height != s.height || radius != s.radius ||
            shoulder != s.shoulder || pen != border || ends!=s.ends || returnDepth!=s.returnDepth)
        {
            release(inner);
            release(outer);
            face = s.face;
            width = s.width;
            height = s.height;
            radius = s.radius;
            shoulder = s.shoulder;
            ends=s.ends;returnDepth=s.returnDepth;
            pen = border;
            outer = s.geometry(factory, 0);
            inner = s.geometry(factory, std::min({border, (s.length - 2 * s.shoulder) / 2, s.depth / 2}));
        }
        return outer && inner;
    }
};
