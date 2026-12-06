#pragma once

bool checkShellEdgeInput()
{
    const auto saved=current;
    auto &d=monitors.back();
    const auto original=d;
    d.monitor=d.work=d.sizingWork={-900,-600,-500,-300};
    bool ok=true;
    for(std::string side:{"top","bottom","left","right"})for(bool shared:{false,true}){
        current.dockEdge=side=="top"?"bottom":side;
        current.topBarBackdrop=current.dockBackdrop=shared?"continuous":"islands";
        current.topBarEdgeStyle=current.dockEdgeStyle="melt";
        Tile t;
        t.w.surface=side=="top"?"top":"dock";t.w.type="tasks";t.screen=monitors.size()-1;
        d.autoHideEdges=1u<<surfaceSide(current,t.w.surface);
        const auto screen=d.monitor;
        bool vertical=side=="left"||side=="right",start=side=="top"||side=="left";
        LONG x=vertical?(start?screen.left:screen.right-50):screen.left+30;
        LONG y=vertical?screen.top+30:(start?screen.top:screen.bottom-50);
        t.rect={x,y,x+(vertical?50:190),y+(vertical?190:50)};
        tileWindow(t,false);
        HRGN region=CreateRectRgn(0,0,0,0);
        auto hits=[&](int inward){
            int at=start?inward:49-inward;
            return PtInRegion(region,vertical?at:95,vertical?95:at)!=FALSE;
        };
        ok &= t.hwnd && GetWindowRgn(t.hwnd,region)!=ERROR && !hits(0) && !hits(1) && hits(2);
        if(shared)ok &= !t.shellEdge.window;
        else{
            paintShellEdge(t);
            auto strip=t.shellEdge.window;
            const auto pass=WS_EX_LAYERED|WS_EX_TRANSPARENT|WS_EX_NOACTIVATE;
            RECT stripRect{},owner{};
            ok &= strip && (GetWindowLongPtrW(strip,GWL_EXSTYLE)&pass)==pass &&
                  t.shellEdge.havePixels && GetWindow(strip,GW_OWNER)==t.hwnd;
            GetWindowRect(t.hwnd,&owner);
            auto expected=t.shellEdge.local;OffsetRect(&expected,owner.left,owner.top);
            ok &= GetWindowRect(strip,&stripRect) && EqualRect(&stripRect,&expected);
        }
        auto middle=t.rect;
        OffsetRect(&middle,vertical?(start?1:-1)*24:0,vertical?0:(start?1:-1)*24);
        positionTileWindow(t,middle,true,false);
        int result=GetWindowRgn(t.hwnd,region);
        ok &= (result==ERROR || hits(0)) && !t.shellEdge.window;
        DeleteObject(region);
    }
    current=saved;d=original;
    return ok;
}
