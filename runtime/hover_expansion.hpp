#pragma once

// Computes temporary pixel geometry from the settled layout on every hover change.
// Only siblings on the same bar move. Their original sizes and order are preserved.
inline bool expandedPlacement(std::vector<Placed> &items,const Profile &p,const std::vector<Display> &screens,
                              const ReservedEdges &reserved,const std::string &id)
{
    auto hit=std::find_if(items.begin(),items.end(),[&](const Placed &item){return item.w->id==id;});
    if(hit==items.end() || hit->w->hoverExpansion=="off" || hit->monitor>=screens.size())return false;
    const auto &w=*hit->w;const auto &display=screens[hit->monitor];
    RECT &box=hit->rect;const RECT original=box;
    bool horizontal=w.hoverExpansion=="horizontal" || w.hoverExpansion=="both";
    bool vertical=w.hoverExpansion=="vertical" || w.hoverExpansion=="both";
    LONG width=std::max(widthOf(box),horizontal?scaled(w.expandedWidth,display.dpi):0);
    LONG height=std::max(heightOf(box),vertical?scaled(w.expandedHeight,display.dpi):0);
    if(!edgeWidget(w)){
        const RECT &limit=freePlacementArea(w.positionReference,display);
        width=std::min<LONG>(width,widthOf(limit));height=std::min<LONG>(height,heightOf(limit));
        box.left=std::clamp(box.left,limit.left,limit.right-width);box.right=box.left+width;
        box.top=std::clamp(box.top,limit.top,limit.bottom-height);box.bottom=box.top+height;
        return !EqualRect(&original,&box);
    }
    const bool side=verticalDock(p,w.surface);
    const auto area=edgeArea(p,int(hit->monitor),display,w.surface,reserved);
    auto begin=[&](const RECT &r){return side?r.top:r.left;};
    auto end=[&](const RECT &r){return side?r.bottom:r.right;};
    auto move=[&](RECT &r,LONG delta){OffsetRect(&r,side?0:delta,side?delta:0);};
    std::vector<RECT*> siblings;
    for(auto &item:items)if(item.monitor==hit->monitor && item.w->surface==w.surface)siblings.push_back(&item.rect);
    std::sort(siblings.begin(),siblings.end(),[&](auto a,auto b){return begin(*a)<begin(*b);});
    const auto index=std::find(siblings.begin(),siblings.end(),&box)-siblings.begin();
    const LONG gap=scaled(2,display.dpi);
    LONG low=begin(area),high=end(area);
    if(surfaceEdgeStyle(p,w.surface)=="floating"){
        low=std::min(begin(*siblings.front()),low+scaled(6,display.dpi));
        high=std::max(end(*siblings.back()),high-scaled(6,display.dpi));
    }
    std::vector<LONG> gaps(siblings.size(),0);
    for(size_t i=1;i<siblings.size();++i)
        gaps[i]=std::clamp(begin(*siblings[i])-end(*siblings[i-1]),0L,gap);
    for(ptrdiff_t i=0;i<index;++i)low+=end(*siblings[i])-begin(*siblings[i])+gaps[i+1];
    for(size_t i=index+1;i<siblings.size();++i)high-=end(*siblings[i])-begin(*siblings[i])+gaps[i];
    LONG oldLength=end(box)-begin(box);
    LONG length=std::clamp(side?height:width,oldLength,std::max(oldLength,high-low));
    LONG extra=length-oldLength;
    LONG start=begin(box)-(w.group=="right"?extra:w.group=="center"?extra/2:0);
    const LONG minStart=std::min(low,begin(box));
    start=std::clamp(start,minStart,std::max(minStart,std::max(high-length,begin(box)-extra)));
    if(side){
        box.top=start;box.bottom=start+length;
        if(p.dockEdge=="left")box.right=std::max(box.right,std::min(display.work.right,box.left+width));
        else box.left=std::min(box.left,std::max(display.work.left,box.right-width));
    }else{
        box.left=start;box.right=start+length;
        if(w.surface=="top")box.bottom=std::max(box.bottom,std::min(display.work.bottom,box.top+height));
        else box.top=std::min(box.top,std::max(display.work.top,box.bottom-height));
    }
    for(ptrdiff_t i=index;i>0;--i)
        move(*siblings[i-1],std::min(0L,begin(*siblings[i])-gaps[i]-end(*siblings[i-1])));
    for(size_t i=index+1;i<siblings.size();++i)
        move(*siblings[i],std::max(0L,end(*siblings[i-1])+gaps[i]-begin(*siblings[i])));
    return !EqualRect(&original,&box);
}
