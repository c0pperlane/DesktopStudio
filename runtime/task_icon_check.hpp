#pragma once

namespace TaskIconChecks
{
static WNDPROC previousWindowProc=nullptr;
static UINT requestedDpi=0;
LRESULT CALLBACK watchIconMessage(HWND window,UINT message,WPARAM wp,LPARAM lp)
{
    if(message==WM_GETICON)requestedDpi=UINT(lp);
    return CallWindowProcW(previousWindowProc,window,message,wp,lp);
}

TaskPixels waitForIcon(const Task &task,int size,UINT dpi=96)
{
    const ULONGLONG start=GetTickCount64();
    do{
        if(auto pixels=taskIcons.get(task,size,dpi))return pixels;
        // Deliver the worker's WM_GETICON to our own hidden fixture window.
        MSG msg;
        PeekMessageW(&msg,nullptr,WM_NULL,WM_NULL,PM_NOREMOVE);
        Sleep(4);
    }while(GetTickCount64()-start<3500);
    return {};
}
}
template <class Report> void checkTaskIcons(Report add)
{
    auto doc=json::parse(R"({"version":1,"widgets":[{"id":"apps","surface":"dock","type":"tasks"}]})");
    auto defaults=profileFrom(json::dump(doc)).widgets[0];
    auto &data=doc["widgets"].array[0];
    data["taskButtonStyle"]="icon";data["taskIconSize"]=32;data["taskLabelAlignment"]="right";
    data["taskIndicator"]="dot";data["taskMenuDetail"]="status";data["taskMenuDensity"]="compact";
    auto icons=profileFrom(json::dump(doc)).widgets[0];
    auto grid=taskGrid(4,88,98,true,&icons);
    add("taskButtonSizingAndSettings",defaults.taskButtonStyle=="icon-label" && defaults.taskIndicator=="underline" &&
        defaults.taskLabelAlignment=="center" && icons.taskLabelAlignment=="right" &&
        taskCellWidth(defaults,true)==96 && taskCellHeight(defaults)==36 &&
        icons.taskMenuDetail=="status" && icons.taskMenuDensity=="compact" && icons.taskIndicator=="dot" &&
        taskCellWidth(icons,true)==44 && taskCellHeight(icons)==49 && grid.columns==2 && grid.rows==2 &&
        grid.hit({65,65},4,88)==3);
    bool rejects=true;
    for(std::string bad:{"taskButtonStyle","taskIconSize","taskLabelAlignment","taskIndicator","taskMenuDetail","taskMenuDensity"}){
        auto copy=doc;copy["widgets"].array[0][bad]="unknown";
        try{profileFrom(json::dump(copy));rejects=false;}catch(const std::runtime_error &){}
    }
    add("taskButtonRejectsInvalidOptions",rejects);
    {
        auto combo=json::parse(R"({"version":1,"widgets":[{"id":"c","surface":"top","type":"combo","parts":["clock","date"],"iconPart":1,"iconPlacement":"middle"}]})");
        auto parsed=profileFrom(json::dump(combo)).widgets;
        bool refused=true;
        for(auto bad:{R"(["clock"])",R"(["clock","tasks"])",R"(["clock","date","cpu","memory","disk"])"}){
            auto copy=combo;copy["widgets"].array[0]["parts"]=json::parse(bad);
            try{profileFrom(json::dump(copy));refused=false;}catch(const std::runtime_error &){}
        }
        auto joined=parsed.empty()?std::wstring():content(parsed[0]).main;
        add("combinedWidgetJoinsParts",parsed.size()==1 && parsed[0].parts.size()==2 && parsed[0].iconPart==1 &&
            parsed[0].iconPlacement=="middle" && joined.find(L" · ")!=std::wstring::npos &&
            widgetKinds(parsed[0])==std::vector<std::string>{"clock","date"} && refused);
    }
    {
        // An executable that only calls itself "WhatsApp.Root" still finds the "WhatsApp" button,
        // and never one whose name merely contains a generic prefix.
        auto names=trayButtonCandidates(L"C:\\Missing\\WhatsApp.Root.exe",L"");
        add("trayInternalNamesMatchButtons",trayButtonMatch({L"",L"Legion Space",L"WhatsApp"},names)==2 &&
            trayButtonMatch({L"Microsoft Teams"},trayButtonCandidates(L"C:\\Missing\\Microsoft.Helper.exe",L""))<0);
    }
    {
        // Auto is Live on power and Desktop on battery; an explicit choice holds on battery too.
        auto blur=json::parse(R"({"version":1,"blurMode":"live","widgets":[]})");
        bool parsed=profileFrom(json::dump(blur)).blurMode=="live" && profileFrom(R"({"version":1,"widgets":[]})").blurMode=="auto";
        bool refused=false;
        try{blur["blurMode"]="sometimes";profileFrom(json::dump(blur));}catch(const std::runtime_error &){refused=true;}
        add("blurSourceFollowsPower",parsed && refused && liveBlurFor("auto",true) && !liveBlurFor("auto",false) &&
            liveBlurFor("live",false) && !liveBlurFor("desktop",true));
    }
    {
        // One taskbar on the primary display of three: "auto" collects windows from the two displays
        // without a taskbar, "display" keeps only its own, "all" shows every display.
        Profile p;Widget bar;bar.type="tasks";bar.monitor=0;p.widgets.push_back(bar);
        std::vector<Display> screens(3);
        for(int i=0;i<3;++i){screens[i].handle=reinterpret_cast<HMONITOR>(INT_PTR(0x100+i));screens[i].primary=i==0;}
        const auto autoShown=taskDisplays(p,screens,bar,0);
        bar.taskWindows="display";const auto own=taskDisplays(p,screens,bar,0);
        Widget second;second.type="tasks";second.monitor=2;p.widgets.push_back(second);
        bar.taskWindows="auto";const auto shared=taskDisplays(p,screens,bar,0),secondShown=taskDisplays(p,screens,second,2);
        bar.taskWindows="all";const auto every=taskDisplays(p,screens,bar,0);
        bool refused=false;
        try{profileFrom(R"({"version":1,"widgets":[{"id":"t","type":"tasks","surface":"dock","taskWindows":"sometimes"}]})");}catch(const std::runtime_error &){refused=true;}
        add("taskbarCollectsWindowsFromDisplaysWithoutOne",autoShown.size()==3 && own.size()==1 && shared.size()==2 &&
            !shared.count(screens[2].handle) && secondShown.size()==1 && every.size()==3 && refused);
    }
    add("noteBulletsReadAsMiddleDots",noteDisplayText(L"- milk\n  - eggs\nwell-known - fine\n-x")==
        L"· milk\n  · eggs\nwell-known · fine\n-x");
    {
        // A 1920x1080 display at 150%: the brightness flyout sits low and small; Quick Settings is large.
        RECT screen{0,0,1920,1080};
        add("nativeFlyoutMatch",OsdGuard::flyoutShape({810,960,1110,1032},screen,144,true) &&
            !OsdGuard::flyoutShape({810,960,1110,1032},screen,144,false) &&
            !OsdGuard::flyoutShape({1300,300,1900,1030},screen,144,true) &&
            !OsdGuard::flyoutShape({810,400,1110,470},screen,144,true) &&
            OsdGuard::shellProcess(L"ShellHost.exe") && !OsdGuard::shellProcess(L"Runtime.exe"));
    }
    {
        auto limited=doc;auto &l=limited["widgets"].array[0];
        l["taskButtonStyle"]="icon-label";l["taskLabelMaxChars"]=8;l["taskButtonMaxWidth"]=120;
        auto w=profileFrom(json::dump(limited)).widgets[0];
        auto capped=taskGrid(2,800,36,false,&w);
        bool badLimits=true;
        for(auto bad:{std::pair<const char*,double>{"taskLabelMaxChars",3},{"taskLabelMaxChars",65},{"taskButtonMaxWidth",47},{"taskButtonMaxWidth",401}}){
            auto copy=limited;copy["widgets"].array[0][bad.first]=bad.second;
            try{profileFrom(json::dump(copy));badLimits=false;}catch(const std::runtime_error &){}
        }
        add("taskNameAndWidthLimits",w.taskLabelMaxChars==8 && w.taskButtonMaxWidth==120 &&
            shortTaskName(L"Visual Studio Code",8)==L"Visual…" && shortTaskName(L"Files",8)==L"Files" &&
            shortTaskName(L"Visual Studio Code",0)==L"Visual Studio Code" &&
            capped.columns==2 && capped.cell(1,800,1).right==240 && capped.hit({500,18},2,800)==-2 &&
            capped.hit({200,18},2,800)==1 && taskCellWidth(w,true)==113 && badLimits &&
            // Fit content makes room for the whole name limit: 20 characters beside a 16 DIP icon.
            [&]{auto twenty=w;twenty.taskLabelMaxChars=20;twenty.taskButtonMaxWidth=0;twenty.taskIconSize=16;return taskCellWidth(twenty,false)==180;}());
        auto start=json::parse(R"({"version":1,"widgets":[{"id":"s","surface":"dock","type":"startMenu","showLabel":false},
            {"id":"c","surface":"dock","type":"clock","showLabel":false},{"id":"v","surface":"top","type":"volume"}]})");
        auto bars=profileFrom(json::dump(start)).widgets;
        add("barButtonLabelCanHide",bars.size()==3 && iconOnlyItem(bars[0]) && !iconOnlyItem(bars[1]) && !iconOnlyItem(bars[2]) &&
            MeltRow(bars[0],200,40).iconOnly && !MeltRow(bars[2],200,40).iconOnly);
    }
    const auto saved=tasks;
    auto originalApp=lastApp;
    wchar_t system[MAX_PATH]={},windows[MAX_PATH]={};
    GetSystemDirectoryW(system,MAX_PATH);GetWindowsDirectoryW(windows,MAX_PATH);
    auto monitor=monitors.front().handle;
    tasks={{nullptr,monitor,L"Files",join(windows,L"explorer.exe")},
           {nullptr,monitor,L"Terminal",join(system,L"cmd.exe")},
           {nullptr,monitor,L"Task Manager",join(system,L"Taskmgr.exe")}};
    {
        auto pinDoc=json::parse(R"({"version":1,"widgets":[{"id":"p1","surface":"dock","type":"launcher"}]})");
        pinDoc["widgets"].array[0]["path"]=utf8(tasks[0].path);
        auto pins=profileFrom(json::dump(pinDoc));
        Task uwp{nullptr,monitor,L"Settings",join(system,L"ApplicationFrameHost.exe")};
        add("taskAppMenuDetails",taskAppLaunchable(tasks[0]) && !taskAppLaunchable(uwp) &&
            taskAppName(tasks[0]).size()>=3 && pinnedLauncherFor(pins,0,tasks[0].path)=="p1" &&
            pinnedLauncherFor(pins,0,tasks[1].path).empty() && pinnedLauncherFor(pins,1,tasks[0].path).empty());
    }
    auto small=TaskIconChecks::waitForIcon(tasks[0],16);
    auto large=TaskIconChecks::waitForIcon(tasks[0],32);
    auto shell=TaskIconChecks::waitForIcon(tasks[1],16);
    TaskIconChecks::waitForIcon(tasks[2],16);
    auto savedIcon=reinterpret_cast<HICON>(SendMessageW(control,WM_SETICON,ICON_BIG,(LPARAM)LoadIconW(nullptr,IDI_INFORMATION)));
    Task fromWindow{control,monitor,L"Window icon",L"fixture-window"};
    TaskIconChecks::previousWindowProc=reinterpret_cast<WNDPROC>(SetWindowLongPtrW(control,GWLP_WNDPROC,
        reinterpret_cast<LONG_PTR>(&TaskIconChecks::watchIconMessage)));
    auto windowIcon=TaskIconChecks::waitForIcon(fromWindow,32,192);
    if(TaskIconChecks::previousWindowProc)SetWindowLongPtrW(control,GWLP_WNDPROC,reinterpret_cast<LONG_PTR>(TaskIconChecks::previousWindowProc));
    SendMessageW(control,WM_SETICON,ICON_BIG,(LPARAM)savedIcon);
    add("taskWindowAndExecutableIcons",small && large && shell && windowIcon &&
        TaskIconChecks::requestedDpi==192 && small->size==16 && large->size==32 && small->bgra!=shell->bgra &&
        taskIcons.get(tasks[0],16)==small);
    HBITMAP bitmap=small?taskMenuBitmap(*small):nullptr;
    BITMAP bmp{};
    add("taskPopupIconPixels",bitmap && GetObjectW(bitmap,sizeof(bmp),&bmp)>0 && bmp.bmBitsPixel==32 &&
        bmp.bmWidth==16 && bmp.bmBits && std::memcmp(bmp.bmBits,small->bgra.data(),16*16*4)==0);
    if(bitmap)DeleteObject(bitmap);

    IWICImagingFactory *factory=nullptr;
    CoCreateInstance(CLSID_WICImagingFactory,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&factory));
    if(factory){
        // The AppsFolder icon has a solid blue plate. Its thumbnail has a transparent
        // corner, a straight-alpha coral edge and a genuinely blue interior pixel.
        TaskIconPixels logo;logo.size=4;logo.bgra.assign(16,0xFF0078D4);
        TaskIconPixels plate=logo;
        logo.bgra[0]=0;logo.bgra[1]=0x41DB7956;
        std::vector<SIIGBF> requests;
        auto read=[&](const TaskIconPixels *thumbnail){
            requests.clear();
            return shellTaskArtwork(factory,4,[&](SIIGBF kind,HBITMAP *bitmap)->HRESULT{
                requests.push_back(kind);
                if(kind==SIIGBF_THUMBNAILONLY && !thumbnail)return E_FAIL;
                *bitmap=taskMenuBitmap(kind==SIIGBF_THUMBNAILONLY?*thumbnail:plate);
                return *bitmap?S_OK:E_OUTOFMEMORY;
            });
        };
        auto artwork=read(&logo);
        bool alpha=artwork && requests==std::vector<SIIGBF>{SIIGBF_THUMBNAILONLY};
        if(alpha){
            auto edge=artwork->bgra[1];
            auto nearChannel=[&](int shift,int expected){return std::abs(int((edge>>shift)&255)-expected)<=1;};
            alpha=artwork->bgra[0]==0 && artwork->bgra[2]==0xFF0078D4 &&
                  (edge>>24)==65 && nearChannel(16,56) && nearChannel(8,31) && nearChannel(0,22);
        }
        add("packagedTaskLogoPreservesTransparentCornersAndBlueArtwork",alpha);
        const std::vector<SIIGBF> fallbackOrder={SIIGBF_THUMBNAILONLY,SIIGBF_ICONONLY};
        auto missing=read(nullptr);
        bool fallback=missing && missing->bgra==plate.bgra && requests==fallbackOrder;
        std::fill(logo.bgra.begin(),logo.bgra.end(),0);
        auto empty=read(&logo);
        add("packagedTaskLogoFallsBackForMissingOrEmptyArtwork",
            fallback && empty && empty->bgra==plate.bgra && requests==fallbackOrder);
    }else{
        add("packagedTaskLogoPreservesTransparentCornersAndBlueArtwork",false);
        add("packagedTaskLogoFallsBackForMissingOrEmptyArtwork",false);
    }
    auto draw=[&](const Widget &config,std::vector<DWORD> &out){
        Tile tile;tile.w=config;tile.screen=0;tile.rect={0,0,312,44};
        return EdgeChecks::raster(factory,tile,96,312,44,out);
    };
    std::vector<DWORD> normal,only,labels,dot,none;
    tasks.insert(tasks.begin()+1,{control,monitor,L"Second Files window",tasks[0].path});
    lastApp=control;
    auto config=defaults;
    bool rendered=draw(config,normal);
    config.taskButtonStyle="icon";rendered&=draw(config,only);
    config.taskButtonStyle="label";rendered&=draw(config,labels);
    config.taskIndicator="dot";rendered&=draw(config,dot);
    config.taskIndicator="none";rendered&=draw(config,none);
    add("taskButtonStylePixels",rendered && normal!=only && labels!=only && labels!=normal && labels!=dot && dot!=none);
    if(rendered){
        EdgeChecks::writeSample(join(home,L"task-buttons-icon-label.bmp"),normal,312,44);
        EdgeChecks::writeSample(join(home,L"task-buttons-icon.bmp"),only,312,44);
        EdgeChecks::writeSample(join(home,L"task-buttons-label.bmp"),labels,312,44);
    }
    tasks={{nullptr,monitor,L"",L"unavailable"}};
    config.taskButtonStyle="icon";draw(config,only);
    config.taskButtonStyle="label";draw(config,labels);
    add("taskButtonFallbackPixels",!only.empty() && only!=labels);
    {
        // A tall bar readout shows its detail on a second line (rows near the bottom carry text).
        const bool savedGallery=galleryMode;galleryMode=true;
        Widget readout;readout.type="bluetooth";readout.surface="top";readout.id="readout";
        auto band=[&](int height){
            Tile tile;tile.w=readout;tile.screen=0;tile.rect={0,0,320,height};
            std::vector<DWORD> pixels;
            if(!EdgeChecks::raster(factory,tile,96,320,height,pixels) || pixels.empty())return -1;
            std::set<DWORD> colours;
            for(int y=int(height*.70f);y<int(height*.86f);++y)for(int x=40;x<280;++x)colours.insert(pixels[size_t(y)*320+x]);
            return int(colours.size());
        };
        const int tall=band(64),plain=band(36);
        galleryMode=savedGallery;
        add("tallBarReadoutShowsDetail",tall>8 && plain>=0 && responsiveReadout("battery") && !responsiveReadout("clock"));
    }
    release(factory);
    tasks=saved;lastApp=originalApp;
}
