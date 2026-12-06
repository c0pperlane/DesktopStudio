#pragma once

inline bool roundedFaceContains(float l,float t,float r,float b,float radius,float x,float y)
{
    if(x<l || x>=r || y<t || y>=b)return false;
    radius=std::clamp(radius,0.f,std::min(r-l,b-t)*.5f);
    float dx=x-std::clamp(x,l+radius,r-radius),dy=y-std::clamp(y,t+radius,b-radius);
    return dx*dx+dy*dy<=radius*radius;
}
// Radius order is clockwise from the top left.
struct TaskButtonFace
{
    D2D1_RECT_F box{};
    std::array<float,4> corners{};

    bool same(const TaskButtonFace &other) const
    {
        return box.left==other.box.left && box.top==other.box.top && box.right==other.box.right &&
               box.bottom==other.box.bottom && corners==other.corners;
    }
    void constrainRadii()
    {
        const float w=box.right-box.left,h=box.bottom-box.top;
        float fraction=1;
        auto fit=[&](float length,float sum){if(sum>length && sum>0)fraction=std::min(fraction,length/sum);};
        fit(w,corners[0]+corners[1]);fit(w,corners[3]+corners[2]);
        fit(h,corners[0]+corners[3]);fit(h,corners[1]+corners[2]);
        for(auto &r:corners)r*=fraction;
    }
    bool contains(float x,float y) const
    {
        if(x<box.left || y<box.top || x>=box.right || y>=box.bottom)return false;
        for(size_t i=0;i<4;++i){
            const float dx=corners[i]-(i==0 || i==3?x-box.left:box.right-x);
            const float dy=corners[i]-(i<2?y-box.top:box.bottom-y);
            if(dx>0 && dy>0 && dx*dx+dy*dy>corners[i]*corners[i])return false;
        }
        return true;
    }
};

// Used for paint, tooltip and pointer input, including the overflow button.
inline TaskButtonFace taskChipFace(RECT cell,RECT body,float scale,float outerRadius,float themeRadius,
                                   EdgeFace edge,bool shared)
{
    LONG gap=std::lround(4*scale);
    LONG gx=std::min(gap,(cell.right-cell.left-1)/2),gy=std::min(gap,(cell.bottom-cell.top-1)/2);
    TaskButtonFace face;
    face.box={float(cell.left+gx),float(cell.top+gy),float(cell.right-gx),float(cell.bottom-gy)};
    float outer=std::max(0.f,outerRadius*scale-std::min(gx,gy));
    auto corner=[&](bool touches,EdgeFace a,EdgeFace b){
        if(!touches || shared)return std::min(6.f,themeRadius)*scale;
        return edge==a || edge==b?0.f:outer;
    };
    bool l=cell.left==body.left,t=cell.top==body.top,r=cell.right==body.right,b=cell.bottom==body.bottom;
    face.corners={corner(l&&t,EdgeFace::left,EdgeFace::top),corner(r&&t,EdgeFace::right,EdgeFace::top),
                  corner(r&&b,EdgeFace::right,EdgeFace::bottom),corner(l&&b,EdgeFace::left,EdgeFace::bottom)};
    face.constrainRadii();return face;
}

struct TaskButtonPath
{
    TaskButtonFace previous;
    ID2D1PathGeometry *path=nullptr;
    ~TaskButtonPath(){release(path);}
    ID2D1PathGeometry *get(ID2D1Factory *factory,const TaskButtonFace &face)
    {
        if(path && face.same(previous))return path;
        release(path);
        ID2D1GeometrySink *sink=nullptr;
        if(FAILED(factory->CreatePathGeometry(&path)))return nullptr;
        if(FAILED(path->Open(&sink))){release(path);return nullptr;}
        const auto &b=face.box;const auto &r=face.corners;
        auto corner=[&](float x,float y,float radius){
            if(radius>0)sink->AddArc(D2D1::ArcSegment({x,y},{radius,radius},0,D2D1_SWEEP_DIRECTION_CLOCKWISE,D2D1_ARC_SIZE_SMALL));
        };
        sink->BeginFigure({b.left+r[0],b.top},D2D1_FIGURE_BEGIN_FILLED);
        sink->AddLine({b.right-r[1],b.top});corner(b.right,b.top+r[1],r[1]);
        sink->AddLine({b.right,b.bottom-r[2]});corner(b.right-r[2],b.bottom,r[2]);
        sink->AddLine({b.left+r[3],b.bottom});corner(b.left,b.bottom-r[3],r[3]);
        sink->AddLine({b.left,b.top+r[0]});corner(b.left+r[0],b.top,r[0]);
        sink->EndFigure(D2D1_FIGURE_END_CLOSED);
        if(FAILED(sink->Close()))release(path);
        release(sink);
        previous=face;
        return path;
    }
};
