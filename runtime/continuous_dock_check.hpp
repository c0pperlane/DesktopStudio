#pragma once

inline bool checkMeltCornerPlacement(unsigned dpi)
{
    Display d{};d.dpi=dpi;d.monitor={-1660,-200,-180,580};d.work=d.sizingWork=d.monitor;
    auto p=profileFrom(R"({"version":1,"topBarEdgeStyle":"melt","dockEdgeStyle":"melt","widgets":[{"type":"launcher","id":"a","surface":"dock","group":"left","width":96,"height":40}]})");
    auto &w=p.widgets.front();
    for(const std::string edge:{"top","bottom","left","right"}){
        w.surface=edge=="top"?"top":"dock";p.dockEdge=edge=="top"?"bottom":edge;
        bool side=verticalDock(p,w.surface);
        auto contact=[&](const Display &screen){return meltCornerEnds(p,w,screen,arrange(p,{screen}).front().rect);};
        for(const std::string group:{"left","center","right"}){
            w.group=group;
            if(contact(d)!=(group=="left"?1u:group=="right"?2u:0u))return false;
        }
        w.group="left";
        auto reserved=d;
        if(side)reserved.work.top+=scaled(25,dpi);else reserved.work.left+=scaled(25,dpi);
        if(contact(reserved)!=0)return false;
        auto reveal=d;reveal.autoHideEdges=1u<<(side?ABE_TOP:ABE_LEFT);
        if(contact(reveal)!=0)return false;
        reveal.autoHideEdges=1u<<surfaceSide(p,w.surface);
        if(contact(reveal)!=1)return false;
        // A full-length individual bar joins both walls. At full depth the
        // monitor still supplies both seams, but there is no space for a tail.
        (side?w.heightPercent:w.widthPercent)=100;
        if(contact(d)!=3)return false;
        w.widthPercent=w.heightPercent=100;
        auto full=arrange(p,{d}).front().rect;
        if(meltCornerEnds(p,w,d,full)!=3 || meltReturnPixels(p,w,d,full)!=0)return false;
        w.widthPercent=w.heightPercent=0;
    }
    p.dockEdge="left";w.surface="top";w.group="left";
    auto at=arrange(p,{d}).front().rect;
    int extra=meltReturnPixels(p,w,d,at);
    if(extra<=0)return false;
    auto tiny=d;tiny.monitor.bottom=tiny.work.bottom=tiny.sizingWork.bottom=at.bottom+extra;
    if(meltReturnPixels(p,w,tiny,at)!=extra)return false;
    tiny.autoHideEdges=1u<<ABE_BOTTOM;
    if(meltReturnPixels(p,w,tiny,at)!=0 || meltCornerEnds(p,w,tiny,at)!=1)return false;
    w.hasTheme=true;w.theme.radius=32;
    p.systemCornerRadius=0;
    if(meltReturnPixels(p,w,d,at)!=0 || meltCornerEnds(p,w,d,at)!=1)return false;
    p.systemCornerRadius=-1;
    p.widgets.push_back(w);p.widgets.back().surface="dock";p.widgets.back().id="sidebar";
    auto placed=arrange(p,{d});
    const auto &top=placed.front();const auto &side=placed.back();
    int tail=meltReturnPixels(p,*top.w,d,top.rect);
    if(tail<=0 || side.rect.top<top.rect.bottom+tail+scaled(2,dpi) || meltCornerEnds(p,*side.w,d,side.rect))return false;
    p.dockBackdrop="continuous";
    auto shared=arrange(p,{d});
    auto band=continuousBand(p,0,d,{},shared);
    return !meltCornerEnds(p,*shared.back().w,d,shared.back().rect)
        && meltCornerEnds(p,*shared.back().w,d,band,true)==2;
}

template<class Report> void checkContinuousDock(const std::wstring &dir,Report add)
{
    auto original=current;
    auto fixture=profileFrom(R"({"version":1,"dockBackdrop":"continuous","dockOpacity":58,"widgets":[{"id":"first","type":"spacer","surface":"dock","group":"left","width":68,"height":36},{"id":"last","type":"clock","surface":"dock","group":"right","width":98,"height":52}]})");
    auto invalid=fixture.doc;
    bool rejected=false;
    invalid["dockOpacity"]=101;
    try{profileFrom(json::dump(invalid));}catch(const std::runtime_error &){rejected=true;}
    add("dockBackgroundProfile",rejected && fixture.dockOpacity==58 &&
        profileFrom(R"({"version":1,"widgets":[]})").dockBackdrop=="islands");

    bool geometry=true;
    for(auto side:{"bottom","left","right"})for(unsigned dpi:{96u,120u,144u,192u}){
        fixture.dockEdge=side;
        Display first{},second{};
        first.monitor=first.work=first.sizingWork={0,0,1280,720};first.dpi=dpi;
        second.monitor=second.work=second.sizingWork={-1024,80,0,848};second.dpi=120;
        std::vector<Display> screens{first,second};
        auto two=fixture;auto next=two.widgets.back();next.monitor=1;next.id="another";two.widgets.push_back(next);
        auto placed=arrange(two,screens);
        for(int i=0;i<2;++i){
            RECT band=continuousBand(two,i,screens[i],{},placed),workspace=screens[i].work;
            geometry &= !IsRectEmpty(&band);
            for(auto &item:placed)if(item.monitor==size_t(i)){
                RECT intersection{};
                geometry &= IntersectRect(&intersection,&band,&item.rect) && EqualRect(&intersection,&item.rect);
                int difference=verticalDock(two,"dock") ? (item.rect.left-band.left)-(band.right-item.rect.right)
                                                       : (item.rect.top-band.top)-(band.bottom-item.rect.bottom);
                geometry &= std::abs(difference)<=1;
            }
            int gap=scaled(6,screens[i].dpi);
            geometry &= verticalDock(two,"dock") ? band.top==workspace.top+gap && band.bottom==workspace.bottom-gap
                                                 : band.left==workspace.left+gap && band.right==workspace.right-gap;
        }
    }
    add("oneDockBackgroundPerScreenGeometry",geometry);
    auto joined=profileFrom(R"({"version":1,"topBarBackdrop":"continuous","topBarEdgeStyle":"melt","dockEdge":"left","dockEdgeStyle":"flush","dynamicIsland":{"enabled":true},"widgets":[{"id":"middle","type":"clock","surface":"top","group":"center","width":110,"height":40},{"id":"side","type":"clock","surface":"dock","group":"left","width":40,"height":70}]})");
    bool topAnchored=true,islandClear=true,sideClear=true;
    for(unsigned dpi:{96u,120u,144u,192u})for(const char *edge:{"left","right"}){
        joined.dockEdge=edge;
        Display d{};d.monitor=d.work=d.sizingWork={-130,-70,1300,850};d.dpi=dpi;d.primary=true;
        for(bool endItem:{false,true}){
            auto profile=joined;
            if(endItem){auto left=profile.widgets.front();left.id="end";left.group="left";profile.widgets.push_back(left);}
            auto slots=arrange(profile,{d});
            auto band=continuousBand(profile,0,d,{},slots,"top");
            topAnchored &= band.top==d.monitor.top;
            unsigned wall=profile.dockEdge=="left"?1u:2u;
            auto ends=meltCornerEnds(profile,profile.widgets.front(),d,band,true);
            int tail=meltReturnPixels(profile,profile.widgets.front(),d,band,true);
            for(const auto &slot:slots){
                if(slot.w->id=="middle")islandClear &= slot.rect.top==band.top;
                if(slot.w->id=="side")sideClear &= (ends&wall) && tail>0 && slot.rect.top>=band.bottom+tail+scaled(2,dpi);
            }
        }
    }
    add("sharedTopBackingRemainsAttachedAroundIsland",topAnchored);
    add("sharedTopItemStaysInBarWithIsland",islandClear);
    add("sideDockClearsSharedTopMeltReturn",sideClear);
    for(unsigned dpi:{96u,120u,144u,192u})
        add(("meltCornerPlacement_"+std::to_string(dpi)).c_str(),checkMeltCornerPlacement(dpi));
    // The foreground windows draw independently of the backing. Their end buttons
    // must have solid backing under the active fill, even on a full-width bar.
    auto melt=fixture;
    melt.dockEdgeStyle="melt";melt.theme.radius=32;
    bool covered=true;
    for(auto side:{"bottom","left","right"})for(unsigned dpi:{96u,120u,144u,192u}){
        Display d{};d.monitor=d.sizingWork=d.work={0,0,scaled(480,dpi),scaled(360,dpi)};d.dpi=dpi;
        melt.dockEdge=side;
        bool vertical=verticalDock(melt,"dock");
        for(bool full:{false,true}){
            auto &first=melt.widgets.front();
            first.widthPercent=full && !vertical?100:0;first.heightPercent=full && vertical?100:0;
            auto slots=arrange(melt,{d});
            RECT band=continuousBand(melt,0,d,{},slots);
            EdgeFace face=vertical?(melt.dockEdge=="left"?EdgeFace::left:EdgeFace::right):EdgeFace::bottom;
            EdgeShape outline(face,float(widthOf(band)),float(heightOf(band)),float(scaled(32,dpi)),true,dpi/96.f,true);
            float rim=std::max(0.f,outline.depth-scaled(4,dpi));
            for(auto &slot:slots){
                float start=float(vertical?slot.rect.top-band.top:slot.rect.left-band.left);
                float end=float(vertical?slot.rect.bottom-band.top:slot.rect.right-band.left);
                auto a=outline.point(start+.51f,rim),b=outline.point(end-.51f,rim);
                covered &= outline.contains(a.x,a.y) && outline.contains(b.x,b.y);
            }
        }
    }
    add("oneMeltDockKeepsEndButtonsInsideCurve",covered);
    fixture.dockEdge="bottom";
    current=fixture;reflow(false);
    bool windows=tiles.size()==2 && dockBackings.size()==1, dragged=false;
    if(windows){
        auto &back=*dockBackings.begin()->second;
        paintHiddenTile(back);
        auto paints=back.redraws;
        windows &= back.hwnd && back.target && paints>0 &&
            (GetWindowLongPtrW(back.hwnd,GWL_EXSTYLE)&(WS_EX_LAYERED|WS_EX_TRANSPARENT))==(WS_EX_LAYERED|WS_EX_TRANSPARENT) &&
            SendMessageW(back.hwnd,WM_NCHITTEST,0,0)==HTTRANSPARENT;
        for(auto &item:tiles){
            paintHiddenTile(*item);
            windows &= GetWindow(item->hwnd,GW_OWNER)==back.hwnd;
        }
        windows &= back.redraws==paints;
        auto oldFile=layoutFile;
        auto oldBytes=lastProfile;
        layoutFile=join(dir,L"continuous-drag.json");
        lastProfile=json::dump(fixture.doc);
        if(writeAtomic(layoutFile,lastProfile)){
            auto &tile=*tiles.front();
            auto band=back.rect;
            moveTileWindow(tile,{tile.rect.left,tile.rect.top});
            POINT start{tile.rect.left+8,tile.rect.top+8};
            POINT gap{band.left+widthOf(band)/2,band.top+heightOf(band)/2};
            beginPointer(tile,start);
            trackPointer(tile,gap);
            RECT moving{};GetWindowRect(tile.hwnd,&moving);
            std::string bytes;
            dragged=tile.dragged && moving.left==tile.rect.left+gap.x-start.x && moving.top==tile.rect.top &&
                readBytes(layoutFile,bytes) && bytes==lastProfile && back.redraws==paints;
            finishPointer(tile,gap);
            bool centered=false,otherStayed=false;
            if(readBytes(layoutFile,bytes))for(auto &w:profileFrom(bytes).widgets){
                if(w.id=="first")centered=w.surface=="dock" && w.group=="center";
                if(w.id=="last")otherStayed=w.group=="right";
            }
            dragged &= centered && otherStayed && pointerOwner==nullptr && EqualRect(&back.rect,&band);
            MSG queued;
            while(PeekMessageW(&queued,control,Changed,Changed,PM_REMOVE)){}
        }
        layoutFile=oldFile;lastProfile=oldBytes;
    }
    add("oneDockIndependentForegroundAndHitTesting",windows);
    add("oneDockLiveDragAcrossEmptySpan",dragged);
    auto tall=fixture;
    for(auto &w:tall.widgets){w.surface="top";w.h=108;}
    tall.topBarBackdrop="continuous";tall.topBarEdgeStyle="melt";
    current=tall;reflow(false);
    auto bar=dockBackings.find({0,"top"});
    bool deepDrop=false;
    if(bar!=dockBackings.end() && !tiles.empty()){
        RECT box=bar->second->rect;
        POINT empty{box.left+widthOf(box)/2,box.bottom-scaled(4,monitors[0].dpi)};
        auto target=dragDropSite(*tiles.front(),empty,0);
        deepDrop=target.surface=="top" && target.group=="center";
    }
    add("deepEmptyTopBarAcceptsDesktopDrag",deepDrop);
    current=fixture;
    IWICImagingFactory *wic=nullptr;
    CoCreateInstance(CLSID_WICImagingFactory,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&wic));
    bool raster=true;
    for(auto style:{"floating","flush","melt"}){
        current.dockEdgeStyle=style;
        Tile layer,item;
        item.w=fixture.widgets[0];layer.w=item.w;layer.dockBacking=true;
        std::vector<DWORD> bg,fg;
        raster &= EdgeChecks::raster(wic,layer,96,260,50,bg) && EdgeChecks::raster(wic,item,96,80,36,fg);
        if(!bg.empty() && !fg.empty())
            raster &= std::abs(int(bg[25*260+130]>>24)-MulDiv(fixture.dockOpacity,255,100))<=1 &&
                std::all_of(fg.begin(),fg.end(),[](DWORD argb){return argb==0;});
    }
    release(wic);add("oneDockNoStackedWidgetBackgrounds",raster);
    current=original;reflow(false);
}
