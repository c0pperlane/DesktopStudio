#pragma once
#include "content_resize.hpp"
#include "task_resize_stops.hpp"

enum ResizeAxis : unsigned { ResizeWidth=1, ResizeHeight=2, FromLeft=4, FromTop=8 };

unsigned desktopResizeGrip(const Tile &t,POINT p,const RECT &r,bool allSides=false)
{
    if(!t.w.allowDrag || t.w.through || t.dockBacking || edgeWidget(t.w) || locked || screenOff ||
       t.screen>=monitors.size() || !PtInRect(&r,p)) return 0;
    const auto dpi=monitors[t.screen].dpi;
    const int edge=scaled(5,dpi);
    // Put the diagonal target just inside the rounded contour, where a mouse can hit it.
    const int radius=tileRadius(t,widthOf(r),heightOf(r));
    const int corner=std::min({std::max(scaled(17,dpi),int(std::ceil(radius*.293))+scaled(8,dpi)),widthOf(r)/3,heightOf(r)/3});
    const bool left=allSides && p.x-r.left<r.right-p.x,top=allSides && p.y-r.top<r.bottom-p.y;
    const int dx=left?p.x-r.left+1:r.right-p.x,dy=top?p.y-r.top+1:r.bottom-p.y;
    const unsigned x=ResizeWidth|(left?FromLeft:0),y=ResizeHeight|(top?FromTop:0);
    if(dx<=corner && dy<=corner)return x|y;
    if(dx<=edge)return x;
    if(dy<=edge)return y;
    return 0;
}
LPCWSTR pointerDragCursor(unsigned axes)
{
    switch(axes&(ResizeWidth|ResizeHeight)){
    case ResizeWidth: return IDC_SIZEWE;
    case ResizeHeight: return IDC_SIZENS;
    case ResizeWidth|ResizeHeight: return bool(axes&FromLeft)!=bool(axes&FromTop)?IDC_SIZENESW:IDC_SIZENWSE;
    default: return IDC_SIZEALL;
    }
}
struct DesktopResize
{
    int x,y,width,height;
    RECT rect;
};

int maximumResizeDip(int pixels,unsigned dpi,int limit)
{
    int dip=std::min(limit,MulDiv(pixels,96,dpi));
    if(dip>0 && scaled(dip,dpi)>pixels)--dip;
    return std::max(16,dip);
}

int nearestContentStop(int value,const std::vector<int> &stops,int limit)
{
    int result=value,distance=7;
    for(int stop:stops){
        const int delta=std::abs(value-stop);
        if(stop>=16 && stop<=limit && delta<distance){result=stop;distance=delta;}
    }
    return result;
}

DesktopResize desktopResize(const Tile &t,POINT pointer,unsigned modifiers)
{
    const auto &d=monitors[t.screen];
    const RECT &area=freePlacementArea(t.w.positionReference,d);
    const RECT &r=t.dragOrigin;
    const bool leftGrip=t.resizeAxes&FromLeft,topGrip=t.resizeAxes&FromTop;
    int maxWidth=maximumResizeDip(leftGrip?r.right-area.left:area.right-r.left,d.dpi,8192);
    int maxHeight=maximumResizeDip(topGrip?r.bottom-area.top:area.bottom-r.top,d.dpi,4320);
    const bool horizontal=(t.resizeAxes & ResizeWidth) && pointer.x!=t.dragStart.x;
    const bool vertical=(t.resizeAxes & ResizeHeight) && pointer.y!=t.dragStart.y;
    const auto initial=freeSize(t.w,area,d.dpi);
    int width=initial.cx,height=initial.cy;
    if(horizontal)width=std::clamp(MulDiv(widthOf(r)+(pointer.x-t.dragStart.x)*(leftGrip?-1:1),96,d.dpi),16,maxWidth);
    if(vertical)height=std::clamp(MulDiv(heightOf(r)+(pointer.y-t.dragStart.y)*(topGrip?-1:1),96,d.dpi),16,maxHeight);
    if(current.dragSnap.enabled && !(modifiers & BypassSnap)){
        if(t.w.type=="cores")snapCoreGrid(current,t.w,d.dpi,t.resizeCoreCount,horizontal,vertical,width,height,maxWidth,maxHeight);
        if(horizontal && t.w.type=="tasks"){
            auto stops=taskResizeWidthStops(current,t.w,height,d.dpi,t.resizeTaskCount);
            width=nearestContentStop(width,stops,maxWidth);
        }
        if(vertical){
            auto stops=t.w.type=="tasks"
                ? taskResizeHeightStops(current,t.w,width,d.dpi,t.resizeTaskCount)
                : contentHeightStops(current,t.w,width,d.dpi,t.resizeGpuCount);
            height=nearestContentStop(height,stops,maxHeight);
        }
    }
    if(horizontal && !vertical && t.w.freeFitHeight){
        Widget sample=t.w;measureFreeCard(current,sample,d,width);
        height=sample.freeNaturalHeight;
    }
    const int spanX=widthOf(area),spanY=heightOf(area);
    // A legacy profile can have an out-of-range position clamped against the far edge.
    // Persist the actual anchor so shrinking the card doesn't make it jump.
    auto anchor=[&](int saved,int pixel,int length,int span){
        return freeWidgetOffset(saved,length,span,d.dpi)==pixel ? saved : MulDiv(pixel,96,d.dpi);
    };
    const int newLeft=leftGrip?r.right-scaled(width,d.dpi):r.left;
    const int newTop=topGrip?r.bottom-scaled(height,d.dpi):r.top;
    int x=anchor(t.w.x,newLeft-area.left,width,spanX),y=anchor(t.w.y,newTop-area.top,height,spanY);
    LONG left=area.left+freeWidgetOffset(x,width,spanX,d.dpi);
    LONG top=area.top+freeWidgetOffset(y,height,spanY,d.dpi);
    return {x,y,width,height,{left,top,left+std::min(scaled(width,d.dpi),spanX),top+std::min(scaled(height,d.dpi),spanY)}};
}
