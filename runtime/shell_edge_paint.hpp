#pragma once

// The input HWND ends before Explorer's hot strip. An independent layered,
// mouse-transparent window supplies those pixels without intercepting other processes.
RECT shellEdgeLocal(const Tile &t,RECT logical)
{
    RECT local{};
    if(t.w.through || t.screen>=monitors.size())return local;
    local=shellRevealOverlap(current,monitors[t.screen],t.w,logical);
    if(!IsRectEmpty(&local)){
        auto bounds=tileWindowBounds(t,logical);
        OffsetRect(&local,-bounds.left,-bounds.top);
    }
    return local;
}

void moveShellEdgePaint(Tile &t)
{
    auto &edge=t.shellEdge;
    if(!edge.window)return;
    RECT r{};
    if(!GetWindowRect(t.hwnd,&r))return;
    const bool show=edge.havePixels && IsWindowVisible(t.hwnd);
    SetWindowPos(edge.window,nullptr,r.left+edge.local.left,r.top+edge.local.top,
                 widthOf(edge.local),heightOf(edge.local),SWP_NOACTIVATE|SWP_NOZORDER|SWP_NOOWNERZORDER|
                 (show?SWP_SHOWWINDOW:SWP_HIDEWINDOW));
}

void configureShellEdgePaint(Tile &t,RECT logical)
{
    auto &edge=t.shellEdge;
    edge.local=shellEdgeLocal(t,logical);
    // A continuous taskbar's backing already paints through the hot strip.
    if(IsRectEmpty(&edge.local) || continuousItem(current,t.w)){
        edge.close();
        return;
    }
    auto window=tileWindowBounds(t,logical);
    edge.body=logical;
    OffsetRect(&edge.body,-window.left,-window.top);
    edge.dirty=true;
    // Allocation follows geometry or DPI changes. Sensor frames and hover
    // animations reuse the small WIC surface, paths, gradient, and brush.
    edge.surface.reset();
    if(!edge.window || !IsWindow(edge.window) || GetWindow(edge.window,GW_OWNER)!=t.hwnd){
        edge.close();
        edge.owner=t.hwnd;
        edge.window=CreateWindowExW(WS_EX_TOOLWINDOW|WS_EX_TOPMOST|WS_EX_NOACTIVATE|WS_EX_TRANSPARENT|WS_EX_LAYERED,
                                    L"Static",L"Desktop Studio edge paint",WS_POPUP,0,0,0,0,t.hwnd,nullptr,instance,nullptr);
    }
    moveShellEdgePaint(t);
}

void paintShellEdge(Tile &t)
{
    auto &edge=t.shellEdge;
    if(!edge.window || (!edge.dirty && t.glow==edge.glow))return;
    unsigned dpi=monitors[t.screen].dpi;
    if(!edge.surface){
        auto sample=std::make_unique<Tile>();
        sample->w=t.w;sample->screen=t.screen;sample->cornerEnds=t.cornerEnds;
        sample->returnPixels=t.returnPixels;
        if(!sample->layered.create(d2d,widthOf(edge.local),heightOf(edge.local),dpi,&sample->target) ||
           FAILED(sample->target->CreateSolidColorBrush(rgb(0),&sample->brush)))return;
        edge.surface=std::move(sample);
    }
    auto &sample=*edge.surface;
    sample.glow=t.glow;
    const float scale=dpi/96.f;
    sample.target->BeginDraw();
    sample.target->Clear(D2D1::ColorF(0,0.f));
    sample.target->SetTransform(D2D1::Matrix3x2F::Translation((edge.body.left-edge.local.left)/scale,
                                                             (edge.body.top-edge.local.top)/scale));
    Card(sample,widthOf(edge.body)/scale,heightOf(edge.body)/scale).drawEdgeBackdrop();
    if(SUCCEEDED(sample.target->EndDraw()) && SUCCEEDED(sample.layered.present(edge.window,255))){
        edge.glow=t.glow;edge.dirty=false;
        if(!edge.havePixels){
            edge.havePixels=true;
            moveShellEdgePaint(t);
        }
    }else edge.surface.reset();
}
