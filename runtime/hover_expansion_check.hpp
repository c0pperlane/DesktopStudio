#pragma once

template<class Report> void checkHoverExpansion(Report add)
{
    Display display{};display.monitor={-1600,0,0,900};display.work=display.sizingWork={-1600,24,0,862};
    auto fixture=profileFrom(R"({"version":1,"widgets":[{"id":"before","type":"clock","surface":"top","group":"left","width":84,"height":32},{"id":"expand","type":"lyrics","surface":"top","group":"left","width":96,"height":32,"hoverExpansion":"both","expandedWidth":300,"expandedHeight":180},{"id":"after","type":"memory","surface":"top","group":"left","width":110,"height":32}]})");
    bool placements=true;
    for(unsigned dpi:{96u,120u,144u}){
        display.dpi=dpi;
        for(std::string edge:{"top","bottom","left","right"}){
            std::string surface=edge=="top"?"top":"dock";bool side=edge=="left" || edge=="right";
            fixture.dockEdge=edge=="top"?"bottom":edge;
            for(auto &w:fixture.widgets)w.surface=surface;
            auto layout=arrange(fixture,{display}),base=layout;
            placements &= expandedPlacement(layout,fixture,{display},{},"expand");
            RECT common{};
            const auto &old=base[1].rect;const auto &expanded=layout[1].rect;
            placements &= IntersectRect(&common,&old,&expanded) && EqualRect(&common,&old) &&
                widthOf(expanded)==scaled(300,dpi) && heightOf(expanded)==scaled(180,dpi);
            for(size_t i=0;i<layout.size();++i){
                auto &box=layout[i].rect;
                placements &= box.left>=display.monitor.left && box.right<=display.monitor.right &&
                    box.top>=display.monitor.top && box.bottom<=display.monitor.bottom;
                if(i!=1)placements &= widthOf(box)==widthOf(base[i].rect) && heightOf(box)==heightOf(base[i].rect);
                if(i)placements &= side?layout[i-1].rect.bottom<=box.top:layout[i-1].rect.right<=box.left;
            }
            placements &= edge=="top"?expanded.top==old.top:edge=="bottom"?expanded.bottom==old.bottom:
                          edge=="left"?expanded.left==old.left:expanded.right==old.right;
        }
    }
    add("hoverExpansionPreservesOrderAndScreenEdge",placements);
    fixture.dockEdge="bottom";
    for(auto &item:fixture.widgets)item.surface="top";
    fixture.widgets[1].type="note";
    bool directional=true;
    for(const std::string mode:{"vertical","horizontal","off"}){
        fixture.widgets[1].hoverExpansion=mode;
        auto row=arrange(fixture,{display}),initial=row;
        bool changed=expandedPlacement(row,fixture,{display},{},"expand");
        directional &= changed==(mode!="off") &&
            (widthOf(row[1].rect)>widthOf(initial[1].rect))==(mode=="horizontal") &&
            (heightOf(row[1].rect)>heightOf(initial[1].rect))==(mode=="vertical") &&
            (row[2].rect.left>initial[2].rect.left)==(mode=="horizontal");
    }
    add("topBarNoteHoverRespectsIndividualAxes",directional);
    fixture.widgets[1].hoverExpansion="both";
    auto &free=fixture.widgets[1];
    free.surface="desktop";free.x=20000;free.y=20000;
    auto layout=arrange(fixture,{display});
    auto find=[&](){return std::find_if(layout.begin(),layout.end(),[](auto &item){return item.w->id=="expand";})->rect;};
    auto before=find();expandedPlacement(layout,fixture,{display},{},"expand");auto after=find();
    add("hoverExpansionClampsDesktopAtMonitorEdge",after.right<=display.work.right && after.bottom<=display.work.bottom &&
        widthOf(after)>widthOf(before) && heightOf(after)>heightOf(before));

    auto saved=current;
    current=profileFrom(R"({"version":1,"topBarBackdrop":"continuous","widgets":[{"id":"live","type":"nowPlaying","surface":"top","group":"left","width":96,"height":32,"barHeightMode":"content","hoverExpansion":"both","expandedWidth":320,"expandedHeight":180},{"id":"neighbor","type":"date","surface":"top","group":"left","width":100,"height":32}]})");
    reflow(false);
    bool runtime=false;
    if(tiles.size()==2){
        auto &media=*tiles[0],&neighbor=*tiles[1];
        auto old=media.rect,oldNeighbor=neighbor.rect;
        HWND active=GetForegroundWindow();
        targetHoverExpansion(media.w.id,true);
        bool timer=timers[TimerHoverExpansion];
        expansionFrame(true);
        runtime=timer && expandedWidget==media.w.id && media.expandedDetail && !timers[TimerHoverExpansion] &&
            !readoutBody(media).compact && needsAlbumArtwork(media) && !EqualRect(&media.rect,&old) &&
            neighbor.rect.left>=media.rect.right && neighbor.rect.left>oldNeighbor.left &&
            GetForegroundWindow()==active && current.widgets.front().w==96;
        targetHoverExpansion("",false);
        runtime &= !media.expandedDetail && !timers[TimerHoverExpansion] && EqualRect(&media.rect,&old) &&
            EqualRect(&neighbor.rect,&oldNeighbor);
    }
    add("hoverExpansionSettlesWithoutPersistingOrFocusing",runtime);
    current=std::move(saved);reflow(false);
}
