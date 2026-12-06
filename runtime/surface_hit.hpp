#pragma once

const Tile *sharedBarFor(const Tile &item)
{
    if (item.dockBacking || item.dragged || !continuousItem(current,item.w)) return nullptr;
    auto it=dockBackings.find({item.screen,item.w.surface});
    return it==dockBackings.end()?nullptr:it->second.get();
}

// The point is in physical pixels relative to the body's logical origin; a
// Melt return may legitimately have a negative x or y on a right/bottom dock.
inline int roundedPixelInset(float radius,int row,bool coverage)
{
    float dy=std::max(0.f,radius-row-(coverage?1.f:.5f));
    float limit=radius-std::sqrt(std::max(0.f,radius*radius-dy*dy));
    return coverage?int(std::floor(limit)):int(std::ceil(limit-.5f));
}
// Columns to exclude in corner row `row` so every remaining pixel lies wholly inside
// the arc. The row edge nearer the corner is the narrowest part of the pixel row.
inline int roundedInteriorInset(float radius,int row)
{
    float dy=std::max(0.f,radius-row);
    return int(std::ceil(radius-std::sqrt(std::max(0.f,radius*radius-dy*dy))-.001f));
}
bool surfaceContains(const Tile &owner,RECT body,float x,float y,bool coverage=false)
{
    const float width=float(widthOf(body)),height=float(heightOf(body));
    const float scale=monitors[owner.screen].dpi/96.f;
    const float radius=tileTheme(owner.w).radius*scale;
    auto edge=attachedFace(current,owner.w);
    // A joined card's squared corners are part of its face (widget_joins.hpp).
    if(edge==EdgeFace::floating && owner.joins.any() && x>=0 && y>=0 && x<width && y<height){
        const float r=std::clamp(radius,0.f,std::min(width,height)*.5f);
        const auto square=joinedSquareCorners(owner.joins,width,height,r);
        const bool left=x<r,right=width-x<r,top=y<r,bottom=height-y<r;
        if((top&&left&&square[0])||(top&&right&&square[1])||(bottom&&right&&square[2])||(bottom&&left&&square[3]))return true;
    }
    if(edge==EdgeFace::floating && coverage){
        if(x<0 || y<0 || x>=width || y>=height)return false;
        int row=int(std::min(y,height-y));
        float r=std::clamp(radius,0.f,std::min(width,height)*.5f);
        int inset=roundedPixelInset(r,row,true);
        return x>=inset && width-x>=inset;
    }
    if(edge==EdgeFace::floating)
        return roundedFaceContains(0,0,width,height,radius,x,y);
    EdgeShape shape(edge,width,height,radius,surfaceEdgeStyle(current,owner.w.surface)=="melt",
                    scale,owner.dockBacking,owner.cornerEnds,float(owner.returnPixels));
    return coverage?shape.coversPixel(x,y):shape.contains(x,y);
}
bool tileContainsClient(const Tile &item,POINT pixel)
{
    if(item.w.through || item.screen>=monitors.size() || PtInRect(&item.shellEdge.local,pixel))return false;
    const auto body=item.dragged && !IsRectEmpty(&item.dragPreview)?item.dragPreview:item.rect;
    const auto window=tileWindowBounds(item,body);
    if(pixel.x<0 || pixel.y<0 || pixel.x>=widthOf(window) || pixel.y>=heightOf(window))return false;
    const Tile *owner=sharedBarFor(item);
    if(!owner && continuousItem(current,item.w))return true;
    const RECT visible=owner?owner->rect:body;
    return surfaceContains(owner?*owner:item,visible,float(window.left-visible.left+pixel.x)+.5f,
                           float(window.top-visible.top+pixel.y)+.5f,item.inputUsesCoverage);
}
// Empty means the entire slot is inside the shared face. Interior items can
// move along its straight span without rebuilding a Win32 region.
RECT sharedClipBounds(const Tile &item,RECT slot)
{
    const Tile *back=sharedBarFor(item);
    if(!back)return {};
    auto body=back->rect;
    if(slot.left>=body.left && slot.right<=body.right && slot.top>=body.top && slot.bottom<=body.bottom){
        bool inside=true;
        for(auto x:{slot.left,slot.right-1})for(auto y:{slot.top,slot.bottom-1})
            inside &= surfaceContains(*back,body,x-body.left+.5f,y-body.top+.5f);
        if(inside)return {};
    }
    OffsetRect(&body,-slot.left,-slot.top);
    return body;
}
