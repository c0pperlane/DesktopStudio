#pragma once
#include "drag_snap_profile_check.hpp"

template<class Report> void checkSnapGeometry(Report add)
{
    Profile profile;
    auto &settings=profile.dragSnap;
    settings.paddings={16,24,32};
    for (unsigned dpi : {96u,120u,144u,192u})
    {
        const int span=scaled(1000,dpi);
        auto place=[&](double raw){return dragAxis(raw,160,span,dpi,settings,false);};
        const bool nearFar=place(5).dip==0 && place(835).dip==840 &&
            place(18).dip==16 && place(817).dip==816 && place(30).dip==32;
        const bool center=place(414).dip==420 && place(426).dip==420 &&
            place(413.9).guide<0 && place(426.1).guide<0;
        const bool raw=place(20).dip==16 && place(20.1).dip==24 &&
            dragAxis(18,160,span,dpi,settings,true).dip==18;
        add(("dragSnapGeometry_"+std::to_string(dpi)).c_str(),nearFar && center && raw);
        const std::vector<std::pair<int,int>> sibling={{scaled(208,dpi),scaled(368,dpi)}};
        auto siblingSnap=[&](double pos){return dragAxis(pos,96,span,dpi,settings,false,sibling);};
        bool aligned=siblingSnap(211).dip==208 && siblingSnap(269).dip==272 && siblingSnap(241).dip==240;
        bool gaps=siblingSnap(382).dip==384 && siblingSnap(95).dip==96;
        add(("dragSiblingAlignmentAndGaps_"+std::to_string(dpi)).c_str(),aligned && gaps &&
            dragAxis(211,96,span,dpi,settings,true,sibling).dip==211);
    }
    settings.edges=false;settings.centers=false;
    add("dragSnapIndependentGuides",dragAxis(2.,160,1000,96,settings,false).guide<0 &&
        dragAxis(419.,160,1000,96,settings,false).guide<0 &&
        dragAxis(826.,160,1000,96,settings,false).dip==824);
    settings.enabled=false;
    add("dragSnapDisabled",dragAxis(18.,160,1000,96,settings,false).guide<0 &&
        dragAxis(18.,160,1000,96,settings,false).dip==18);
    settings.enabled=settings.edges=settings.centers=true;
    const auto odd=dragAxis(681.,120,1001,120,settings,false);
    add("dragSnapExactFarEdge",odd.guide==1000 && odd.pixel+scaled(120,120)==1001 &&
        freeWidgetOffset(odd.dip,120,1001,120)==odd.pixel);
    auto oversize=dragAxis(0,200,64,96,settings,false);
    add("dragSnapOversizedWidget",oversize.dip==0 && oversize.pixel==0 && oversize.guide<0);

    // A floating top bar 36 DIP high, 8 DIP from the edge: the 16 DIP padding sits 16 DIP below its
    // bottom edge, and a bottom dock's top edge does the same for the far side.
    {
        auto pads=settings;pads.paddings={16,32};
        bool ok=true;
        for(unsigned dpi:{96u,144u,168u}){
            const RECT area{0,0,scaled(1920,dpi),scaled(1080,dpi)};
            const RECT top{scaled(8,dpi),scaled(8,dpi),scaled(1912,dpi),scaled(8,dpi)+scaled(36,dpi)};
            const RECT dock{scaled(400,dpi),scaled(1080-8,dpi)-scaled(56,dpi),scaled(1520,dpi),scaled(1080-8,dpi)};
            const auto in=barInsetsFrom(area,{{"top",top},{"bottom",dock}});
            const int bar=MulDiv(in.top,96,dpi),floor=MulDiv(in.bottom,96,dpi);
            const auto below=dragAxis(bar+16+3.,200,heightOf(area),dpi,pads,false,{},{},in.top,in.bottom);
            const auto above=dragAxis(floor-200-16-3.,200,heightOf(area),dpi,pads,false,{},{},in.top,in.bottom);
            const auto flush=dragAxis(2.,200,heightOf(area),dpi,pads,false,{},{},in.top,in.bottom);
            ok=ok && in.top==top.bottom && in.bottom==dock.top && bar==44 && below.dip==60 &&
               below.pixel-in.top==scaled(60,dpi)-in.top && below.guide==in.top+scaled(16,dpi) &&
               above.dip==floor-200-16 && flush.dip==0 &&
               dragAxis(19.,200,heightOf(area),dpi,pads,false).dip==16;
        }
        add("dragSnapBarInnerEdge",ok);
    }

    // Transfer a 150% source (grabbed at 50%,75%) onto a negative-origin 125% display.
    Display destination{};
    destination.monitor={-1920,-90,0,990};
    destination.work={-1880,-50,0,958};
    destination.dpi=120;
    Tile tile;
    tile.w.surface="desktop";
    tile.w.w=120;tile.w.h=80;
    tile.dragDesktopSize={120,80};
    tile.dragOrigin={40,40,220,160};
    tile.dragStart={130,130};
    auto savedSettings=current.dragSnap;
    current.dragSnap=settings;
    bool honorsReference=true;
    for (std::string reference : {"work","screen"})
    {
        current.dragSnap.reference=reference;
        current.dragSnap.enabled=true;
        const RECT area=reference=="screen"?destination.monitor:destination.work;
        int centerDip=(MulDiv(widthOf(area),96,destination.dpi)-120+1)/2;
        auto placed=freeDrop(tile,{area.left+scaled(centerDip+3,120)+75,area.top+scaled(18,120)+75},destination,0);
        tile.w.x=placed.logical.x;tile.w.y=placed.logical.y;
        tile.w.positionReference=placed.reference;
        Profile stored;
        stored.widgets.push_back(tile.w);
        // Changing guide preferences alone must leave the persisted reference intact.
        stored.dragSnap.reference=reference=="screen"?"work":"screen";
        auto restored=arrange(stored,{destination});
        honorsReference &= placed.logical.x==centerDip && placed.logical.y==16 &&
            EqualRect(&placed.area,&area) && widthOf(placed.rect)==150 && heightOf(placed.rect)==100 &&
            restored.size()==1 && EqualRect(&placed.rect,&restored.front().rect);
    }
    current.dragSnap.enabled=false;current.dragSnap.reference="work";
    honorsReference &= freeDrop(tile,{-1500,185},destination,0).reference=="screen";
    current.dragSnap=savedSettings;
    add("dragSnapCrossDpiGripAndReference",honorsReference);
}

// Called by --acceptance after the other rendering checks. The tile and its profile are private
// to this process. SendMessage drives the normal window procedure without injecting system input.
template <class Report>
void checkLiveDrag(const std::wstring &dir, Report add)
{
    add("dragSnapProfileSettings", checkDragSnapProfileSettings());
    checkSnapGeometry(add);
    wchar_t fixture[MAX_PATH]{};
    if (!GetTempFileNameW(dir.c_str(), L"dsg", 0, fixture))
    {
        add("dragFixture", false);
        return;
    }
    const std::wstring previousFile = layoutFile;
    layoutFile = fixture;
    const std::string initial = R"({"version":1,"widgets":[{"id":"movable","type":"cpu","surface":"desktop","x":60,"y":100,"width":120,"height":84,"barWidth":98,"barHeight":25}]})";
    auto run = [&]() {
        if (!writeAtomic(layoutFile, initial) || !reload() || tiles.size() != 1 || !tiles[0]->hwnd)
        {
            add("dragFixture", false);
            return;
        }
        auto &tile = *tiles.front();
        HWND window = tile.hwnd;
        const RECT origin = tile.rect;
        const auto display = monitors[tile.screen];
        // Harness tiles normally sit off-screen. Hidden HWNDs can exercise real screen-to-client
        // mapping at the intended layout coordinates without covering the desktop.
        if (IsWindowVisible(window) ||
            !SetWindowPos(window, nullptr, origin.left, origin.top, 0, 0,
                          SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE))
        {
            add("dragFixture", false);
            return;
        }
        auto sendPointer = [&](UINT message, POINT screen) {
            ScreenToClient(window, &screen);
            SendMessageW(window, message, message == WM_LBUTTONUP ? 0 : MK_LBUTTON,
                         MAKELPARAM(screen.x, screen.y));
        };
        auto atOffset = [&](int dx, int dy) {
            RECT expected = origin, actual{};
            OffsetRect(&expected, dx, dy);
            return GetWindowRect(window, &actual) && EqualRect(&actual, &expected);
        };
        auto currentBytes = [&]() {
            std::string bytes;
            readBytes(layoutFile, bytes);
            return bytes;
        };
        auto changes = [&]() {
            MSG message{};
            int count = 0;
            while (PeekMessageW(&message, control, Changed, Changed, PM_REMOVE))
                ++count;
            return count;
        };

        const POINT press{origin.left + 39, origin.top + 19};
        const POINT first{press.x + 38, press.y + 23};
        const POINT second{first.x + 19, first.y + 11};
        const POINT releaseAt{second.x + 3, second.y + 4};
        const POINT jitter{press.x + (GetSystemMetrics(SM_CXDRAG) > 1 ? 1 : 0), press.y};
        sendPointer(WM_LBUTTONDOWN, press);
        sendPointer(WM_MOUSEMOVE, jitter);
        sendPointer(WM_LBUTTONUP, jitter);
        add("dragClickThreshold", atOffset(0, 0) && currentBytes() == initial && changes() == 0);

        auto checkCancel = [&](const char *name, HWND receiver, UINT message, WPARAM key = 0) {
            sendPointer(WM_LBUTTONDOWN, press);
            sendPointer(WM_MOUSEMOVE, first);
            const bool moved = atOffset(first.x - press.x, first.y - press.y);
            SendMessageW(receiver, message, key, 0);
            sendPointer(WM_LBUTTONUP, second);
            add(name, moved && atOffset(0, 0) && currentBytes() == initial && changes() == 0);
        };
        checkCancel("dragCancelModeRestores", window, WM_CANCELMODE);
        checkCancel("dragCaptureLossRestores", window, WM_CAPTURECHANGED);
        checkCancel("dragEscapeRestores", window, WM_KEYDOWN, VK_ESCAPE);
        checkCancel("dragDesktopEscapeRestores", control, WM_HOTKEY, DragEscape);

        sendPointer(WM_LBUTTONDOWN, press);
        sendPointer(WM_MOUSEMOVE, first);
        const bool firstMoved = atOffset(first.x - press.x, first.y - press.y);
        sendPointer(WM_MOUSEMOVE, second);
        add("dragFollowsBeforeRelease", firstMoved && atOffset(second.x - press.x, second.y - press.y));
        add("dragNoWriteDuringMove", currentBytes() == initial && changes() == 0);
        sendPointer(WM_LBUTTONUP, releaseAt);
        const auto saved = currentBytes();
        const int released = changes();
        sendPointer(WM_LBUTTONUP, first);
        add("dragCommitsOnce", saved != initial && released == 1 && currentBytes() == saved && changes() == 0);
        // Read the profile back through real layout code. DIP serialization may round physical
        // pixels on fractional-DPI monitors.
        const auto savedProfile = profileFrom(saved);
        const auto placements = arrange(savedProfile, monitors);
        const int tolerance = std::max(1, scaled(1, display.dpi) / 2);
        const int expectedX = origin.left + releaseAt.x - press.x;
        const int expectedY = origin.top + releaseAt.y - press.y;
        add("dragGrabOffsetAfterReload", placements.size() == 1 &&
            std::abs(placements[0].rect.left - expectedX) <= tolerance &&
            std::abs(placements[0].rect.top - expectedY) <= tolerance);

        add("dragKeepsDesktopWindow", !reload() && tiles.size() == 1 && tiles.front()->hwnd == window &&
            placements.size() == 1 && EqualRect(&tiles.front()->rect, &placements.front().rect));
        // Surface changes rebuild the tile on reload. An already-applied desktop move keeps its HWND.
        auto dropOnto = [&](POINT destination, const char *surface, const char *group, int w, int h) {
            reload();
            if (tiles.size() != 1)
                return false;
            const auto &next = *tiles.front();
            window = next.hwnd;
            if (!window || !SetWindowPos(window, nullptr, next.rect.left, next.rect.top, 0, 0,
                                          SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE))
                return false;
            const POINT grab{next.rect.left + widthOf(next.rect) / 3, next.rect.top + heightOf(next.rect) / 2};
            sendPointer(WM_LBUTTONDOWN, grab);
            sendPointer(WM_MOUSEMOVE, destination);
            sendPointer(WM_LBUTTONUP, destination);
            const auto profile = profileFrom(currentBytes());
            if (profile.widgets.size() != 1 || changes() != 1)
                return false;
            const auto &widget = profile.widgets[0];
            return widget.surface == surface && (!group || widget.group == group) && widget.w == w && widget.h == h;
        };
        const auto work = display.work;
        add("dragDesktopToTop", dropOnto({work.right - widthOf(work) / 6, work.top + 2}, "top", "right", 98, 25));
        add("dragTopToDock", dropOnto({work.left + widthOf(work) / 6, work.bottom - 2}, "dock", "left", 98, 25));
        add("dragRestoresDesktopSize", dropOnto({work.left + widthOf(work) / 2, work.top + heightOf(work) / 2},
                                                "desktop", nullptr, 120, 84));

        // Use a private offset parent to exercise the same coordinate mapping as Explorer's desktop.
        HWND parent = CreateWindowExW(WS_EX_NOACTIVATE, L"Static", nullptr, WS_POPUP,
                                      work.left + 51, work.top + 79, 300, 210, nullptr, nullptr, instance, nullptr);
        Tile child;
        child.w = savedProfile.widgets.front();
        child.w.id = "private-child";
        window = parent ? CreateWindowExW(0, TileClass, L"", WS_CHILD, 15, 23, 120, 84,
                                         parent, nullptr, instance, &child) : nullptr;
        bool childMoved = false;
        if (window && GetWindowRect(window, &child.rect))
        {
            RECT expected = child.rect, actual{};
            OffsetRect(&expected, 57, -21);
            POINT grab{child.rect.left + 22, child.rect.top + 29};
            sendPointer(WM_LBUTTONDOWN, grab);
            sendPointer(WM_MOUSEMOVE, {grab.x + 57, grab.y - 21});
            childMoved = GetWindowRect(window, &actual) && EqualRect(&actual, &expected);
            SendMessageW(window, WM_CANCELMODE, 0, 0);
            childMoved &= GetWindowRect(window, &actual) && EqualRect(&actual, &child.rect);
        }
        if (parent)
            DestroyWindow(parent);
        add("dragExplorerChildCoordinates", childMoved);

        const bool resizeFixture=writeAtomic(layoutFile,initial) && reload() && tiles.size()==1;
        bool resized=false,cancelled=false,widthOnly=false,retained=false;
        if(resizeFixture){
            auto &card=*tiles.front();
            window=card.hwnd;
            const auto r=card.rect;
            SetWindowPos(window,nullptr,r.left,r.top,0,0,SWP_NOZORDER|SWP_NOACTIVATE|SWP_NOSIZE);
            const auto dpi=monitors[card.screen].dpi;
            const POINT g{r.right-scaled(10,dpi),r.bottom-scaled(10,dpi)};
            const POINT next{g.x+scaled(34,dpi),g.y+scaled(55,dpi)};
            RECT live{},back{};
            const auto before=currentBytes();
            sendPointer(WM_LBUTTONDOWN,g);
            sendPointer(WM_MOUSEMOVE,next);
            resized=GetWindowRect(window,&live) && live.left==r.left && live.top==r.top &&
                widthOf(live)==scaled(154,dpi) && heightOf(live)==scaled(139,dpi) &&
                currentBytes()==before && changes()==0;
            SendMessageW(window,WM_CANCELMODE,0,0);
            cancelled=GetWindowRect(window,&back) && EqualRect(&back,&r) && currentBytes()==before && changes()==0;
            const POINT right{r.right-2,r.top+heightOf(r)/2};
            const POINT wider{right.x+scaled(34,dpi),right.y+scaled(18,dpi)};
            sendPointer(WM_LBUTTONDOWN,right);
            sendPointer(WM_MOUSEMOVE,wider);
            sendPointer(WM_LBUTTONUP,wider);
            const auto stored=profileFrom(currentBytes());
            const auto placed=arrange(stored,monitors);
            widthOnly=stored.widgets.size()==1 && stored.widgets.front().w==154 && stored.widgets.front().h==84 &&
                stored.widgets.front().surface=="desktop" && stored.widgets.front().x==60 && stored.widgets.front().y==100;
            retained=GetWindowRect(window,&live) && placed.size()==1 && EqualRect(&placed.front().rect,&live) &&
                changes()==1 && !reload() && tiles.front()->hwnd==window;
        }
        add("resizeDesktopGripLive",resized);
        add("resizeCancelRestoresOriginalFrame",cancelled);
        add("resizeSingleAxisPersists",widthOnly);
        add("resizeKeepsWindowAndMatchesReload",retained);
        bool allGrips=false,rightCommit=false,rightClick=false,canLock=false;
        if(retained){
            auto &card=*tiles.front();
            const RECT frame=card.rect;
            int grips=0;
            for(int x:{-1,0,1})for(int y:{-1,0,1}){
                if(!x && !y)continue;
                POINT p{x<0?frame.left+2:x>0?frame.right-3:(frame.left+frame.right)/2,
                        y<0?frame.top+2:y>0?frame.bottom-3:(frame.top+frame.bottom)/2};
                const unsigned expected=(x?ResizeWidth:0)|(x<0?FromLeft:0)|(y?ResizeHeight:0)|(y<0?FromTop:0);
                if(desktopResizeGrip(card,p,frame,true)==expected)++grips;
            }
            allGrips=grips==8;
            const auto dpi=monitors[card.screen].dpi;
            POINT grip{frame.left+scaled(8,dpi),frame.top+scaled(8,dpi)};
            POINT end{grip.x-scaled(18,dpi),grip.y-scaled(30,dpi)};
            const auto before=currentBytes();
            sendPointer(WM_RBUTTONDOWN,grip);sendPointer(WM_RBUTTONUP,grip);
            rightClick=currentBytes()==before && changes()==0 && !card.pressed;
            sendPointer(WM_RBUTTONDOWN,grip);sendPointer(WM_MOUSEMOVE,end);sendPointer(WM_RBUTTONUP,end);
            const auto adjusted=profileFrom(currentBytes()).widgets.front();
            rightCommit=adjusted.w==172 && adjusted.h==114 && adjusted.x==42 && adjusted.y==70 &&
                        card.rect.right==frame.right && card.rect.bottom==frame.bottom && changes()==1;
            canLock=setDragAllowed(card.w.id,false) && changes()==1 && reload() && !tiles.front()->w.allowDrag;
            if(canLock){
                auto &frozen=*tiles.front();window=frozen.hwnd;const auto r=frozen.rect;
                SetWindowPos(window,nullptr,r.left,r.top,0,0,SWP_NOSIZE|SWP_NOZORDER|SWP_NOACTIVATE);
                auto unchanged=currentBytes();POINT down{r.left+20,r.top+22},to{down.x+30,down.y+18};
                sendPointer(WM_LBUTTONDOWN,down);sendPointer(WM_MOUSEMOVE,to);
                canLock &= !frozen.dragged && EqualRect(&r,&frozen.rect) && desktopResizeGrip(frozen,grip,r,true)==0;
                sendPointer(WM_LBUTTONUP,to);
                canLock &= currentBytes()==unchanged && changes()==0 && setDragAllowed(frozen.w.id,true) && changes()==1;
            }
        }
        add("rightResizeEightHandles",allGrips);add("rightResizeAnchorsOppositeCorner",rightCommit);
        add("rightResizeClickPreservesLayout",rightClick);add("widgetDragLockPersistsAndSuppressesMoves",canLock);

        auto systemDoc=json::parse(initial);
        auto &systemRecord=systemDoc["widgets"].array.front();
        systemRecord["type"]="system";systemRecord["surface"]="pinned";
        systemRecord["width"]=240;systemRecord["height"]=36;
        bool liveCounters=false,rolledBack=false;
        if(writeAtomic(layoutFile,json::dump(systemDoc)) && reload() && tiles.size()==1){
            auto &card=*tiles.front();
            const RECT r=card.rect;
            auto dpi=monitors[card.screen].dpi;
            SetWindowPos(card.hwnd,nullptr,r.left,r.top,0,0,SWP_NOZORDER|SWP_NOACTIVATE|SWP_NOSIZE);
            card.visible=true;
            adjustDemand();
            const auto original=sensors.wanted;
            POINT grip{r.left+widthOf(r)/2,r.bottom-scaled(2,dpi)};
            beginPointer(card,grip);
            const auto stops=contentHeightStops(current,card.w,240,dpi,card.resizeGpuCount);
            POINT expanded{grip.x,grip.y+scaled(stops.back()+10,dpi)-heightOf(r)};
            trackPointer(card,expanded);
            liveCounters=!original.count("gpu") && sensors.has("gpu") && sensors.has("disk") &&
                sensors.has("network") && int(sensors.gpu.size())==card.resizeGpuCount;
            auto samples=sensors.samples;
            expanded.y+=scaled(2,dpi);
            trackPointer(card,expanded);
            liveCounters&=sensors.samples==samples && card.w.h==36;
            cancelPointer(card);
            rolledBack=sensors.wanted==original;
            beginPointer(card,grip);
            trackPointer(card,expanded);
            const auto profilePath=layoutFile;
            layoutFile=profilePath+L".missing-layout-fixture";
            finishPointer(card,expanded);
            layoutFile=profilePath;
            rolledBack&=sensors.wanted==original && card.w.h==36;
        }
        add("resizeLiveSystemRowsActivateCorrectCounters",liveCounters);
        add("resizeCancelOrSaveFailureRestoresCounters",rolledBack);

        // Drive the same native bottom grip for a two-adapter pinned widget, including
        // the modifier transition while the pointer stays at the same screen pixel.
        auto gpuDoc=json::parse(initial);
        auto &gpuRecord=gpuDoc["widgets"].array.front();
        gpuRecord["type"]="gpu";gpuRecord["surface"]="pinned";gpuRecord["width"]=240;gpuRecord["height"]=176;
        bool matched=false,alt=false,disabled=false;
        if(writeAtomic(layoutFile,json::dump(gpuDoc)) && reload() && tiles.size()==1){
            auto &card=*tiles.front();
            window=card.hwnd;
            const auto r=card.rect;
            const auto dpi=monitors[card.screen].dpi;
            SetWindowPos(window,nullptr,r.left,r.top,0,0,SWP_NOZORDER|SWP_NOACTIVATE|SWP_NOSIZE);
            const auto stops=contentHeightStops(current,card.w,240,dpi,2);
            if(stops.size()>=2){
                const int fit=stops.back(),raw=fit+3;
                auto inventory=sensors.gpu;
                sensors.gpu.resize(2);
                const POINT grip{r.left+widthOf(r)/2,r.bottom-scaled(2,dpi)};
                const POINT endpoint{grip.x,grip.y+scaled(raw,dpi)-heightOf(r)};
                beginPointer(card,grip);
                trackPointer(card,endpoint);
                RECT live{};
                matched=GetWindowRect(window,&live) && heightOf(live)==scaled(fit,dpi);
                trackPointer(card,endpoint,BypassSnap);
                alt=GetWindowRect(window,&live) && heightOf(live)==scaled(raw,dpi);
                current.dragSnap.enabled=false;
                trackPointer(card,endpoint);
                disabled=GetWindowRect(window,&live) && heightOf(live)==scaled(raw,dpi);
                current.dragSnap.enabled=true;
                finishPointer(card,endpoint);
                sensors.gpu=std::move(inventory);
                const auto savedGpu=profileFrom(currentBytes());
                matched &= savedGpu.widgets.front().h==fit && savedGpu.widgets.front().w==240 &&
                    savedGpu.widgets.front().surface=="pinned" && changes()==1;
            }
        }
        add("resizeGpuSnapMatchesSavedHeight",matched);
        add("resizeAltReleasesContentStop",alt);
        add("resizeCanDisableContentStops",disabled);

        auto tasksDoc=json::parse(initial);
        auto &taskRecord=tasksDoc["widgets"].array.front();
        taskRecord["type"]="tasks";taskRecord["taskButtonStyle"]="label";
        taskRecord["width"]=240;taskRecord["height"]=92;
        bool taskStops=false,cellHover=false;
        if(writeAtomic(layoutFile,json::dump(tasksDoc)) && reload() && tiles.size()==1){
            auto &card=*tiles.front();
            window=card.hwnd;
            const auto r=card.rect;
            const auto display=monitors[card.screen];
            SetWindowPos(window,nullptr,r.left,r.top,0,0,SWP_NOZORDER|SWP_NOACTIVATE|SWP_NOSIZE);
            auto previous=tasks;
            tasks.clear();
            for(const auto *name:{L"one.exe",L"two.exe",L"three.exe"})
                tasks.push_back({nullptr,display.handle,name,name});
            card.visible=true;
            TaskButtonLayout hits(card,3);
            if(hits.grid.shown>=2){
                auto overCell=[&](int i){
                    RECT cell=hits.cell(i);
                    SendMessageW(window,WM_MOUSEMOVE,0,MAKELPARAM((cell.left+cell.right)/2,(cell.top+cell.bottom)/2));
                };
                overCell(0);cellHover=card.hoveredTaskCell==0 && card.targetGlow==0;
                overCell(1);cellHover &= card.hoveredTaskCell==1 && card.targetGlow==0;
                auto cell=hits.cell(1);
                SendMessageW(window,WM_MOUSEMOVE,0,MAKELPARAM(cell.left,(cell.top+cell.bottom)/2));
                cellHover &= card.hoveredTaskCell==-1;
                SendMessageW(window,WM_MOUSEMOVE,0,MAKELPARAM(cell.left+scaled(4,display.dpi),cell.top+scaled(4,display.dpi)));
                cellHover &= card.hoveredTaskCell==-1;
                SendMessageW(window,WM_MOUSELEAVE,0,0);cellHover &= card.hoveredTaskCell==-1;
            }
            const POINT grip{r.right-scaled(10,display.dpi),r.bottom-scaled(10,display.dpi)};
            const POINT target{grip.x+scaled(131,display.dpi)-widthOf(r),grip.y+scaled(39,display.dpi)-heightOf(r)};
            sendPointer(WM_LBUTTONDOWN,grip);
            sendPointer(WM_MOUSEMOVE,target);
            RECT live{};
            taskStops=GetWindowRect(window,&live) && widthOf(live)==scaled(128,display.dpi) &&
                heightOf(live)==scaled(36,display.dpi);
            sendPointer(WM_LBUTTONUP,target);
            const auto stored=profileFrom(currentBytes());
            taskStops &= stored.widgets.front().w==128 && stored.widgets.front().h==36 && changes()==1;
            tasks=std::move(previous);
        }
        add("resizeTaskButtonsSnapBothAxes",taskStops);
        add("taskHoverTargetsOnlyPointedButton",cellHover);

        // Use a real hidden HWND to compare the live position, on-disk transaction, and normal arrange().
        for (const char *source : {"desktop","pinned"})
        {
            auto fixtureDoc=json::parse(initial);
            fixtureDoc["widgets"].array.front()["surface"]=source;
            fixtureDoc["dragSnap"]["reference"]="screen";
            bool ok=writeAtomic(layoutFile,json::dump(fixtureDoc)) && reload() && tiles.size()==1;
            if (ok)
            {
                auto &moving=*tiles.front();
                auto &display=monitors[moving.screen];
                window=moving.hwnd;
                SetWindowPos(window,nullptr,moving.rect.left,moving.rect.top,0,0,
                    SWP_NOSIZE|SWP_NOZORDER|SWP_NOACTIVATE);
                auto before=currentBytes();
                POINT grip{moving.rect.left+8,moving.rect.top+7};
                POINT nearCorner{display.monitor.left+8+scaled(19,display.dpi),
                                 display.monitor.top+7+scaled(3,display.dpi)};
                beginPointer(moving,grip);
                trackPointer(moving,nearCorner,KeepDesktop);
                RECT frame{};
                ok=GetWindowRect(window,&frame) && frame.left==display.monitor.left+scaled(16,display.dpi) &&
                    frame.top==display.monitor.top && currentBytes()==before && changes()==0;
                trackPointer(moving,nearCorner,KeepDesktop|BypassSnap);
                RECT loose{}; GetWindowRect(window,&loose);
                ok &= loose.left!=frame.left && loose.top!=frame.top;
                finishPointer(moving,nearCorner,KeepDesktop);
                auto savedSnap=profileFrom(currentBytes());
                auto placed=arrange(savedSnap,monitors);
                ok &= savedSnap.widgets.size()==1 && placed.size()==1 && changes()==1 && moving.hwnd==window &&
                    savedSnap.widgets[0].surface==source && savedSnap.widgets[0].positionReference=="screen" &&
                    savedSnap.widgets[0].x==16 && savedSnap.widgets[0].y==0 && EqualRect(&placed[0].rect,&frame);
            }
            add((std::string("dragSnapLiveCorner_")+source).c_str(),ok);
        }

        const auto siblingsFixture=R"({"version":1,"widgets":[{"id":"cpu","type":"cpu","surface":"desktop","x":60,"y":100,"width":120,"height":84},{"id":"cores","type":"cores","surface":"desktop","x":340,"y":195,"width":174,"height":113}]})";
        bool alignedPeers=false;
        if(writeAtomic(layoutFile,siblingsFixture) && reload() && tiles.size()==2){
            auto &cpu=*tiles[0],&cores=*tiles[1];window=cores.hwnd;
            auto dpi=monitors[cores.screen].dpi;
            SetWindowPos(window,nullptr,cores.rect.left,cores.rect.top,0,0,SWP_NOSIZE|SWP_NOZORDER|SWP_NOACTIVATE);
            POINT grab{cores.rect.left+24,cores.rect.top+22};
            POINT beside{cpu.rect.right+scaled(19,dpi)+24,cpu.rect.top+scaled(3,dpi)+22};
            beginPointer(cores,grab);trackPointer(cores,beside,KeepDesktop);
            RECT frame{};GetWindowRect(window,&frame);
            alignedPeers=frame.left==cpu.rect.right+scaled(16,dpi) && frame.top==cpu.rect.top;
            trackPointer(cores,beside,KeepDesktop|BypassSnap);
            RECT loose{};GetWindowRect(window,&loose);
            alignedPeers &= loose.left!=frame.left && loose.top!=frame.top;
            finishPointer(cores,beside,KeepDesktop);
            const auto savedPeers=profileFrom(currentBytes());
            auto placed=arrange(savedPeers,monitors);
            alignedPeers &= placed.size()==2 && EqualRect(&placed[1].rect,&frame) && changes()==1;
        }
        add("dragCpuAndCoresShareTopAndSiblingPadding",alignedPeers);

        // Joined cards (widget_joins_live.hpp): dragging one moves the group; Ctrl tears one off.
        const auto joinedFixture=R"({"version":1,"widgets":[{"id":"cpu","type":"cpu","surface":"desktop","x":60,"y":100,"width":120,"height":84},{"id":"cores","type":"cores","surface":"desktop","x":60,"y":184,"width":120,"height":113}]})";
        bool groupDrag=false,tornOff=false;
        if(writeAtomic(layoutFile,joinedFixture) && reload() && tiles.size()==2){
            auto &cpu=*tiles[0],&cores=*tiles[1];
            auto dpi=monitors[cpu.screen].dpi;
            groupDrag=cpu.joins.sides[JoinBottom].size()==1 && cores.joins.sides[JoinTop].size()==1;
            for(auto *t:{&cpu,&cores})SetWindowPos(t->hwnd,nullptr,t->rect.left,t->rect.top,0,0,SWP_NOSIZE|SWP_NOZORDER|SWP_NOACTIVATE);
            const RECT coresBefore=cores.rect;
            POINT grab{cpu.rect.left+scaled(20,dpi),cpu.rect.top+scaled(20,dpi)};
            POINT there{grab.x+scaled(200,dpi),grab.y+scaled(40,dpi)};
            window=cpu.hwnd;
            beginPointer(cpu,grab);trackPointer(cpu,there,KeepDesktop|BypassSnap);
            RECT live{};GetWindowRect(cores.hwnd,&live);
            groupDrag &= live.left==coresBefore.left+scaled(200,dpi) && live.top==coresBefore.top+scaled(40,dpi);
            finishPointer(cpu,there,KeepDesktop|BypassSnap);
            auto saved=profileFrom(currentBytes());
            groupDrag &= saved.widgets.size()==2 && saved.widgets[0].x==260 && saved.widgets[0].y==140 &&
                saved.widgets[1].x==260 && saved.widgets[1].y==224 && changes()==1 &&
                cpu.joins.any() && cores.joins.any() && cores.rect.top==cpu.rect.bottom;
            // Ctrl: only the grabbed card moves and the join ends.
            const RECT coresStay=cores.rect;
            grab={cpu.rect.left+scaled(20,dpi),cpu.rect.top+scaled(20,dpi)};
            there={grab.x+scaled(300,dpi),grab.y};
            beginPointer(cpu,grab);trackPointer(cpu,there,KeepDesktop|BypassSnap|DetachCard);
            finishPointer(cpu,there,KeepDesktop|BypassSnap|DetachCard);
            saved=profileFrom(currentBytes());
            tornOff=saved.widgets.size()==2 && saved.widgets[0].x==560 && saved.widgets[1].x==260 &&
                EqualRect(&cores.rect,&coresStay) && !cpu.joins.any() && !cores.joins.any() && changes()==1;
        }
        add("dragJoinedCardsMoveTogether",groupDrag);
        add("dragCtrlTearsJoinedCardOff",tornOff);

        const auto barFixture = R"({"version":1,"widgets":[{"id":"first","type":"cpu","surface":"top","width":60},{"id":"second","type":"memory","surface":"top","width":80}]})";
        bool reordered = false;
        if (writeAtomic(layoutFile, barFixture) && reload() && tiles.size() == 2)
        {
            const RECT moving = tiles[0]->rect, peer = tiles[1]->rect;
            window = tiles[0]->hwnd;
            SetWindowPos(window, nullptr, moving.left, moving.top, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
            const POINT destination{peer.right - 2, peer.top + heightOf(peer) / 2};
            sendPointer(WM_LBUTTONDOWN, {moving.left + 8, moving.top + 8});
            sendPointer(WM_MOUSEMOVE, destination);
            sendPointer(WM_LBUTTONUP, destination);
            const auto savedBar = profileFrom(currentBytes());
            reordered = savedBar.widgets.size() == 2 && savedBar.widgets[0].id == "second" &&
                        savedBar.widgets[1].id == "first" && changes() == 1;
        }
        add("dragReordersBarPeers", reordered);
    };
    try
    {
        run();
    }
    catch (const std::exception &)
    {
        add("dragFixture", false);
    }
    layoutFile = previousFile;
    DeleteFileW(fixture);
}
