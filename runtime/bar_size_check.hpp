#pragma once

// Use ordinary profile parsing and renderer inputs. The harness owns its task list and HWNDs.
namespace BarSizeChecks
{
Profile profile(const std::string &widthMode, const std::string &heightMode, const std::string &edge,
                int width = 104, int height = 50)
{
    auto doc = json::parse(R"({"version":1,"widgets":[
        {"id":"apps","type":"tasks","surface":"dock","group":"center","width":104,"height":50},
        {"id":"peer","type":"spacer","surface":"dock","group":"right","width":45,"height":28}]})");
    auto &w = doc["widgets"].array[0];
    w["width"] = width;
    w["height"] = height;
    if (!widthMode.empty()) w["barWidthMode"] = widthMode;
    if (!heightMode.empty()) w["barHeightMode"] = heightMode;
    doc["dockEdgeStyle"] = "flush";
    doc["dockEdge"] = edge == "top" ? "bottom" : edge;
    if (edge == "top")
    {
        doc["topBarEdgeStyle"] = "flush";
        for (auto &entry : doc["widgets"].array) entry["surface"] = "top";
    }
    return profileFrom(json::dump(doc));
}

std::vector<Task> apps(int count, HMONITOR monitor)
{
    static const std::wstring names[]{L"Files", L"Notes", L"Browser", L"Mail", L"Music", L"Calendar"};
    std::vector<Task> result;
    for (int i = 0; i < count; ++i)
    {
        auto title = i < 6 ? names[i] : L"App " + std::to_wstring(i + 1);
        result.push_back({i == 0 ? control : nullptr, monitor, title, title + L".exe"});
    }
    return result;
}

bool noOverlap(const std::vector<Placed> &layout, const Display &display)
{
    if (layout.size() != 2) return false;
    for (const auto &slot : layout)
    {
        RECT clipped{};
        if (!IntersectRect(&clipped, &slot.rect, &display.work) || !EqualRect(&clipped, &slot.rect)) return false;
    }
    RECT overlap{};
    return !IntersectRect(&overlap, &layout[0].rect, &layout[1].rect);
}


// Use a negative monitor origin to ensure percentages are evaluated on extents.
Display display(int width, int height, unsigned dpi)
{
    return {nullptr, {-width,-90,0,height-90}, {-width,-90,0,height-90}, dpi, L"Sizing fixture", true};
}

std::vector<Placed> measured(Profile &p, const Display &screen, int count, const ReservedEdges &reserved = {})
{
    tasks = apps(count, screen.handle);
    measureBarPreferences(p,{screen},reserved);
    return arrange(p,{screen},reserved);
}

bool fixedAndContent(const Display &screen, const std::string &edge)
{
    const bool vertical = edge == "left" || edge == "right";
    auto old = profile("", "", edge);
    auto fixed = profile("fixed", "fixed", edge);
    const auto oldSlots = measured(old,screen,4), fixedSlots = measured(fixed,screen,4);
    if (!noOverlap(oldSlots,screen) || !noOverlap(fixedSlots,screen) ||
        !EqualRect(&oldSlots[0].rect,&fixedSlots[0].rect) ||
        widthOf(oldSlots[0].rect) != scaled(104,screen.dpi) || heightOf(oldSlots[0].rect) != scaled(50,screen.dpi))
        return false;
    auto fitWidth = profile("content", "fixed", edge);
    auto narrow = measured(fitWidth,screen,1), wide = measured(fitWidth,screen,6);
    if (!noOverlap(narrow,screen) || !noOverlap(wide,screen) ||
        heightOf(wide[0].rect) != scaled(50,screen.dpi) || widthOf(wide[0].rect) < widthOf(narrow[0].rect) ||
        (!vertical && widthOf(wide[0].rect) == widthOf(narrow[0].rect))) return false;
    auto fitHeight = profile("fixed", "content", edge);
    auto low = measured(fitHeight,screen,1), high = measured(fitHeight,screen,6);
    return noOverlap(low,screen) && noOverlap(high,screen) &&
           widthOf(high[0].rect) == scaled(104,screen.dpi) && heightOf(high[0].rect) > heightOf(low[0].rect) &&
           fitHeight.widgets[0].w == 104 && fitHeight.widgets[0].h == 50;
}

Profile percentage(const std::string &widthMode,const std::string &heightMode,const std::string &edge)
{
    auto doc = profile("", "", edge).doc;
    auto &widget = doc["widgets"].array[0];
    widget["barWidthMode"] = widthMode;
    widget["barHeightMode"] = heightMode;
    widget["barWidthPercent"] = 40;
    widget["barHeightPercent"] = 25;
    return profileFrom(json::dump(doc));
}

bool withinPixel(int actual, int expected) { return std::abs(actual-expected) <= 1; }

bool meltFit(const Display &screen,const std::string &edge)
{
    const bool side=edge=="left" || edge=="right";
    auto p=profile("content","content",edge);
    p.topBarEdgeStyle=p.dockEdgeStyle="melt";
    auto &w=p.widgets.front();
    w.type="launcher";w.appIconMode="symbol";w.appIconSize=32;w.caption=L"Documents";
    auto slots=measured(p,screen,0);
    if(slots.empty())return false;
    float scale=screen.dpi/96.f,outerW=widthOf(slots.front().rect)/scale,outerH=heightOf(slots.front().rect)/scale;
    auto face=attachedFace(p,w);
    EdgeShape shape(face,outerW,outerH,float(p.theme.radius),true);
    float width=outerW-(side?0:2*shape.shoulder),height=outerH-(side?2*shape.shoulder:0);
    auto px=[&](float dip){return LONG(std::lround(dip*scale));};
    RECT body{px(side?0:shape.shoulder),px(side?shape.shoulder:0),px(side?outerW:outerW-shape.shoulder),px(side?outerH-shape.shoulder:outerH)};
    MeltRow row(w,width,height);
    RECT icon=row.iconBox(face,body,shape.radius,scale);
    float labelWidth=(body.right-px(row.inset)-icon.right-px(6))/scale;
    float full=barTextMetrics(w,p.theme,w.caption,65536,false).widthIncludingTrailingWhitespace;
    if(row.iconOnly || widthOf(icon)<px(32)-1 || labelWidth+.03f<full || std::abs(height-40)>1)return false;
    w.fitWidth=false;w.w=44;w.measuredAtWidth=0;w.caption=L"A deliberately long caption for a narrow action";
    auto narrow=measured(p,screen,0);
    if(narrow.empty() || heightOf(narrow.front().rect)>px(side?55:41))return false;
    if(!side)return true;
    w.type="tasks";w.fitHeight=false;w.taskButtonStyle="icon";w.taskIconSize=16;
    auto grid=widgetTaskGrid(p,w,3,44,100);
    return grid.rows==3 && grid.shown==3 && grid.hit({px(22),px(97)},3,44,scale)==2;
}

bool textChanges(const Display &screen)
{
    auto saved = foregroundWindow.title;
    auto w = profile("content","fixed","top"), h = profile("fixed","content","top");
    w.widgets[0].type = h.widgets[0].type = "activeWindow";
    foregroundWindow.title = L"Mail";
    auto one = measured(w,screen,0), low = measured(h,screen,0);
    foregroundWindow.title = L"Quarterly review of applications and services available across all Windows workspaces";
    auto wide = measured(w,screen,0), high = measured(h,screen,0);
    foregroundWindow.title = L"Mail";
    auto small = measured(w,screen,0);
    foregroundWindow.title = saved;
    return noOverlap(one,screen) && noOverlap(low,screen) && noOverlap(wide,screen) && noOverlap(high,screen) &&
        noOverlap(small,screen) && widthOf(wide[0].rect)>widthOf(one[0].rect) && heightOf(high[0].rect)>heightOf(low[0].rect) &&
        EqualRect(&one[0].rect,&small[0].rect);
}

bool percentages(Display screen, const std::string &edge)
{
    const auto nativeWork = screen.work;
    auto p = percentage("percent","percent",edge);
    const auto slots = measured(p,screen,4);
    if (!noOverlap(slots,screen)) return false;
    const auto &r = slots[0].rect;
    const int width = MulDiv(widthOf(nativeWork),40,100), height = MulDiv(heightOf(nativeWork),25,100);
    if (!withinPixel(widthOf(r),width) || !withinPixel(heightOf(r),height)) return false;
    auto mixed = percentage("percent","content",edge);
    const auto one = measured(mixed,screen,1), many = measured(mixed,screen,24);
    if (!noOverlap(one,screen) || !noOverlap(many,screen) || !withinPixel(widthOf(one[0].rect),width) ||
        !withinPixel(widthOf(many[0].rect),width) || heightOf(many[0].rect) <= heightOf(one[0].rect)) return false;

    // Simulate the shell after reserving this very dock. Repeated measurement uses
    // the OS work area from before our reservation, including any existing taskbar.
    const bool side = edge == "left" || edge == "right";
    RECT band = nativeWork;
    if (edge == "left") {band.right = r.right; screen.work.left = band.right;}
    else if (edge == "right") {band.left = r.left; screen.work.right = band.left;}
    else if (edge == "top") {band.bottom = r.bottom; screen.work.top = band.bottom;}
    else {band.top = r.top; screen.work.bottom = band.top;}
    screen.sizingWork = nativeWork;
    const auto surface = side || edge == "bottom" ? "dock" : "top";
    for (int pass = 0; pass != 3; ++pass)
    {
        const auto after = measured(p,screen,4,{{{0,surface},band}});
        if (after.size()!=2 || !EqualRect(&r,&after[0].rect)) return false;
    }
    return true;
}

bool invalidSizeProfiles()
{
    for (std::string axis : {"barWidth","barHeight"})
    {
        auto doc = profile("fixed", "fixed", "bottom").doc;
        auto &widget = doc["widgets"].array[0];
        for (Value bad : {Value(0),Value(101),Value("30"),Value(1.5)})
        {
            widget[axis+"Mode"] = "percent";
            widget[axis+"Percent"] = bad;
            bool rejected = false;
            try { profileFrom(json::dump(doc)); } catch (const std::exception &) { rejected = true; }
            if (!rejected) return false;
        }
        widget[axis+"Percent"] = 50;
        widget[axis+"Mode"] = "stretchy";
        bool rejected = false;
        try { profileFrom(json::dump(doc)); } catch (const std::exception &) { rejected = true; }
        if (!rejected) return false;
    }
    return true;
}

bool separateDisplays()
{
    auto doc = percentage("percent","percent","bottom").doc;
    auto second = doc["widgets"].array[0];
    second["id"] = "second dock";
    second["monitor"] = 1;
    doc["widgets"].array.push_back(second);
    auto desktop = second;
    desktop["id"] = "desktop widget";
    desktop["surface"] = "desktop";
    doc["widgets"].array.push_back(desktop);
    auto p = profileFrom(json::dump(doc));
    Display a{nullptr, {0,0,1000,820}, {0,0,1000,800}, 96, L"A",true};
    Display b{nullptr, {-1660,-300,0,740}, {-1600,-260,0,740}, 144, L"B",false};
    const auto placed = arrange(p,{a,b});
    if (placed.size()!=4) return false;
    for (const auto &entry : placed)
    {
        if (entry.w->id=="apps" && (entry.monitor!=0 || widthOf(entry.rect)!=400 || heightOf(entry.rect)!=200)) return false;
        if (entry.w->id=="second dock" && (entry.monitor!=1 || widthOf(entry.rect)!=640 || heightOf(entry.rect)!=250)) return false;
        if (entry.w->id=="desktop widget" && (widthOf(entry.rect)!=scaled(104,b.dpi) || heightOf(entry.rect)!=scaled(50,b.dpi))) return false;
    }
    return true;
}

bool fullSpan(const std::string &edge)
{
    const bool side = edge=="left" || edge=="right";
    auto screen = display(1250,910,144);
    for (std::string style : {"floating","flush","melt"})
    {
        auto doc = percentage(side?"fixed":"percent",side?"percent":"fixed",edge).doc;
        doc[edge=="top"?"topBarEdgeStyle":"dockEdgeStyle"] = style;
        doc["widgets"].array[0][side?"barHeightPercent":"barWidthPercent"] = 100;
        const auto group = profileFrom(json::dump(doc));
        const auto withPeer = arrange(group,{screen});
        if (!noOverlap(withPeer,screen) ||
            (side?heightOf(withPeer[1].rect):widthOf(withPeer[1].rect))!=scaled(side?28:45,144)) return false;
        doc["widgets"].array.pop_back();
        auto lone = profileFrom(json::dump(doc));
        const auto single = arrange(lone,{screen});
        if (single.size()!=1) return false;
        const int gap = style=="floating" ? scaled(6,screen.dpi) : 0;
        const RECT r = single[0].rect;
        if (side && (r.top!=screen.work.top+gap || r.bottom!=screen.work.bottom-gap)) return false;
        if (!side && (r.left!=screen.work.left+gap || r.right!=screen.work.right-gap)) return false;
    }
    return true;
}

// Count actual Win32 moves, including redundant SetWindowPos calls which would be
// invisible to a comparison of the final rectangle alone.
WNDPROC observedProcedure = nullptr;
int positionChanges = 0;
LRESULT CALLBACK observeSize(HWND window, UINT message, WPARAM wParam, LPARAM lParam)
{
    if (message == WM_WINDOWPOSCHANGED) ++positionChanges;
    return CallWindowProcW(observedProcedure, window, message, wParam, lParam);
}

bool capture(const std::wstring &dir, const wchar_t *name, const Tile &live)
{
    IWICImagingFactory *factory = nullptr;
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                                __uuidof(IWICImagingFactory), reinterpret_cast<void **>(&factory)))) return false;
    // Draw the measured live tile into WIC using its actual monitor DPI and runtime state.
    Tile sample;
    sample.screen = live.screen;
    sample.w = live.w;
    sample.rect = live.rect;
    std::vector<DWORD> pixels;
    const int width = widthOf(live.rect), height = heightOf(live.rect);
    bool saved = EdgeChecks::raster(factory, sample, monitors[live.screen].dpi, width, height, pixels) &&
                 EdgeChecks::writeSample(join(dir, name), pixels, width, height);
    release(factory);
    return saved;
}

template <class Report> void live(const std::wstring &dir, Report add)
{
    const auto saved = current;
    const auto savedTasks = tasks;
    const auto savedApp = lastApp;
    auto monitor = monitors.front().handle;
    current = profile("content", "content", "bottom");
    tasks = apps(1, monitor);
    lastApp = control;
    reflow(false);
    if (tiles.size() == 2 && tiles[0]->hwnd && tiles[1]->hwnd && !IsWindowVisible(tiles[0]->hwnd))
    {
        auto renderedAtSize = [](Tile &tile) {
            const auto previousPaints = tile.redraws;
            paintHiddenTile(tile);
            if (!tile.target || !tile.brush || tile.redraws <= previousPaints) return false;
            const auto pixels = tile.target->GetPixelSize();
            return int(pixels.width) == widthOf(tile.rect) && int(pixels.height) == heightOf(tile.rect);
        };
        bool rendered = renderedAtSize(*tiles[0]);
        HWND window = tiles[0]->hwnd, peer = tiles[1]->hwnd;
        bool painted = capture(dir, L"bar-size-one.bmp", *tiles[0]);
        const RECT one = tiles[0]->rect;
        observedProcedure = reinterpret_cast<WNDPROC>(SetWindowLongPtrW(window, GWLP_WNDPROC,
            reinterpret_cast<LONG_PTR>(&observeSize)));
        auto deliver = [&]() {
            markType("tasks", "size check");
            controlProc(control, WM_TIMER, TimerContentSize, 0);
        };
        tasks = apps(4,monitor);
        deliver();
        rendered &= renderedAtSize(*tiles[0]);
        RECT many = tiles[0]->rect, client{};
        GetClientRect(window, &client);
        add("barSizeLiveGrowth", widthOf(many) > widthOf(one) && widthOf(client) == widthOf(many) &&
            heightOf(many) == heightOf(one) && tiles[0]->hwnd == window && tiles[1]->hwnd == peer);
        painted &= capture(dir,L"bar-size-four.bmp",*tiles[0]);
        // Another window from the same executable and a group on a different monitor
        // must not consume extra space in this tile's monitor-local group list.
        tasks.push_back(tasks.front());
        tasks.back().title = L"Second window";
        tasks.push_back({nullptr, nullptr, L"Elsewhere", L"other.exe"});
        int previousChanges = positionChanges;
        deliver();
        add("barSizeStableOnDuplicateGroup", observedProcedure && EqualRect(&many,&tiles[0]->rect) &&
            previousChanges == positionChanges && !timers[TimerContentSize]);
        tasks = apps(1,monitor);
        deliver();
        rendered &= renderedAtSize(*tiles[0]);
        add("barSizeLiveRenderTarget", rendered && tiles[0]->hwnd == window);
        add("barSizeLiveShrink", EqualRect(&one,&tiles[0]->rect) && tiles[0]->hwnd == window &&
            current.widgets[0].w == 104 && current.widgets[0].h == 50 && !timers[TimerContentSize]);
        if (observedProcedure && IsWindow(window)) SetWindowLongPtrW(window,GWLP_WNDPROC,reinterpret_cast<LONG_PTR>(observedProcedure));
        observedProcedure = nullptr;
        current = profile("fixed", "content", "bottom", 204);
        tasks = apps(4,monitor);
        reflow(false);
        painted &= tiles.size() == 2 && capture(dir,L"bar-size-wrap.bmp",*tiles[0]);
        add("barSizeRenderedExamples",painted);
    }
    else add("barSizeLiveFixture",false);
    tasks = savedTasks;
    lastApp = savedApp;
    current = saved;
    reflow(false);
}
}

template <class Report> void checkBarSizeCoverage(const std::wstring &dir, Report add)
{
    const auto savedTasks = tasks;
    for (const unsigned dpi : {96u,120u,144u,192u})
    {
        auto screen = BarSizeChecks::display(scaled(1300,dpi),scaled(780,dpi),dpi);
        bool fits = true, percentages = true;
        for (std::string edge : {"top","bottom","left","right"})
        {
            fits &= BarSizeChecks::fixedAndContent(screen,edge);
            percentages &= BarSizeChecks::percentages(screen,edge);
            add(("meltFits_"+edge+"_"+std::to_string(dpi)).c_str(),BarSizeChecks::meltFit(screen,edge));
        }
        add(("barFits_"+std::to_string(dpi)).c_str(),fits);
        add(("barPercentages_"+std::to_string(dpi)).c_str(),percentages);
    }
    auto p = BarSizeChecks::percentage("percent","fixed","bottom");
    auto a = BarSizeChecks::display(1080,720,96), b = BarSizeChecks::display(1500,860,96);
    auto first = BarSizeChecks::measured(p,a,2), second = BarSizeChecks::measured(p,b,2);
    add("barPercentResizesWithWorkArea", first.size()==2 && second.size()==2 &&
        BarSizeChecks::withinPixel(widthOf(first[0].rect),432) && BarSizeChecks::withinPixel(widthOf(second[0].rect),600) &&
        heightOf(first[0].rect)==heightOf(second[0].rect));
    auto small = BarSizeChecks::display(245,260,96);
    add("barSizeMeasuresAndWrapsTitles",BarSizeChecks::textChanges(a));
    auto packed = BarSizeChecks::profile("content","content","top");
    auto crowded = BarSizeChecks::measured(packed,small,12);
    add("barFitsConstrainedScreen",BarSizeChecks::noOverlap(crowded,small));
    auto tall = BarSizeChecks::profile("fixed","content","bottom",204);
    {
        bool geometry=true,contact=true;
        for(unsigned dpi:{96u,120u,144u,192u}){
            auto display=BarSizeChecks::display(scaled(1300,dpi),scaled(780,dpi),dpi);
            const int thickness=scaled(48,dpi)+1; // Preserve a non-integral DIP measurement.
            display.nativeTaskbarPixels=thickness;
            for(std::string edge:{"bottom","left","right","top"}){
                auto sample=BarSizeChecks::profile("fixed","fixed",edge,104,40);
                sample.doc["matchWindowsTaskbarSize"]=true;
                sample=profileFrom(json::dump(sample.doc));
                auto slots=BarSizeChecks::measured(sample,display,1);
                const bool side=edge=="left" || edge=="right";
                const int expected=edge=="top"?scaled(40,dpi):thickness;
                geometry &= slots.size()==2 && (side?widthOf(slots[0].rect):heightOf(slots[0].rect))==expected;
                if(edge!="top")geometry &= edgeBandSize(sample,0,display,"dock")==thickness;
            }
            auto rows=BarSizeChecks::profile("fixed","content","bottom",204);
            auto joined=rows;joined.matchWindowsTaskbarSize=true;joined.dockEdgeStyle="melt";joined.dockBackdrop="continuous";
            auto groups=BarSizeChecks::measured(joined,display,1);
            auto face=continuousBand(joined,0,display,{},groups);
            geometry &= heightOf(face)+meltReturnPixels(joined,joined.widgets.front(),display,face,true)==thickness &&
                        face.bottom==display.monitor.bottom;
            rows.matchWindowsTaskbarSize=true;
            auto wrapped=BarSizeChecks::measured(rows,display,8);
            geometry &= wrapped.size()==2 && heightOf(wrapped[0].rect)==scaled(144,dpi);
            display.nativeTaskbarPixels=scaled(32,dpi);
            auto single=BarSizeChecks::measured(rows,display,1);
            geometry &= single.size()==2 && heightOf(single[0].rect)==display.nativeTaskbarPixels;
            auto sidebar=BarSizeChecks::profile("content","content","left");
            sidebar.matchWindowsTaskbarSize=true;
            auto sideSlots=BarSizeChecks::measured(sidebar,display,4);
            geometry &= sideSlots.size()==2 && widthOf(sideSlots[0].rect)==display.nativeTaskbarPixels &&
                        heightOf(sideSlots[0].rect)==scaled(144,dpi);
            display.nativeTaskbarOwned=true;display.nativeTaskbarEdge=ABE_BOTTOM;display.work.bottom-=display.nativeTaskbarPixels;
            contact &= edgeArea(rows,0,display,"dock",{}).bottom==display.monitor.bottom;
            display.work.bottom-=scaled(10,dpi);
            contact &= edgeArea(rows,0,display,"dock",{}).bottom==display.work.bottom;
            display.nativeTaskbarAutoHide=true;display.work.bottom=display.monitor.bottom-2;
            contact &= edgeArea(rows,0,display,"dock",{}).bottom==display.monitor.bottom;
            auto offscreen=display.monitor;offscreen.top=display.monitor.bottom-2;offscreen.bottom=offscreen.top+thickness;
            contact &= nativeBarThickness(offscreen,display.monitor,ABE_BOTTOM)==thickness;
            offscreen.bottom=display.monitor.bottom;
            contact &= nativeBarThickness(offscreen,display.monitor,ABE_BOTTOM)==0;
        }
        add("replacementTaskbarUsesPhysicalMonitorThicknessAndFitsExtraRows",geometry);
        add("replacementTaskbarReclaimsOnlyOwnedExplorerReservation",contact);
    }
    auto fourRows = BarSizeChecks::measured(tall,a,8);
    add("barHeightSupportsFourAppRows",fourRows.size()==2 && heightOf(fourRows[0].rect)==144);
    const auto wrapped = taskGrid(4,204,72,true), overflow = taskGrid(5,204,72,true);
    add("barSizeWrappedTaskClicks",wrapped.hit({52,18},4,204)==0 && wrapped.hit({52,54},4,204)==2 &&
        wrapped.hit({152,54},4,204)==3 && overflow.hit({152,54},5,204)==-1 && wrapped.hit({-1,18},4,204)==-2);
    add("barSizeProfileValidation",BarSizeChecks::invalidSizeProfiles());
    add("barPercentPerDisplayAndDesktop",BarSizeChecks::separateDisplays());
    add("barPercentFullAttachedSpan",BarSizeChecks::fullSpan("top") && BarSizeChecks::fullSpan("bottom") &&
        BarSizeChecks::fullSpan("left") && BarSizeChecks::fullSpan("right"));
    tasks = savedTasks;
    BarSizeChecks::live(dir,add);
}
