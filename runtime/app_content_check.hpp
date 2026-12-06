#pragma once

template<class Report> void checkAppContent(const std::wstring &dir,Report add)
{
    auto doc=json::parse(R"({"version":1,"widgets":[{"id":"app","type":"launcher","surface":"top","label":"Terminal","barWidthMode":"content","barHeightMode":"content"}]})");
    auto &entry=doc["widgets"].array.front();
    wchar_t system[MAX_PATH]{};
    GetSystemDirectoryW(system,MAX_PATH);
    std::wstring executable=join(system,L"cmd.exe");
    entry["path"]=utf8(executable);
    Task sample{nullptr,nullptr,L"Terminal",executable};
    IWICImagingFactory *factory=nullptr;
    CoCreateInstance(CLSID_WICImagingFactory,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&factory));
    auto pixels=[&](int width,int height,std::vector<DWORD> &out){
        Tile tile;tile.w=profileFrom(json::dump(doc)).widgets.front();tile.screen=0;tile.rect={0,0,width,height};
        return EdgeChecks::raster(factory,tile,96,width,height,out);
    };
    bool ok=bool(TaskIconChecks::waitForIcon(sample,16));
    std::vector<DWORD> app,symbol,hidden;
    ok &= pixels(172,36,app);
    entry["appIconMode"]="symbol";
    ok &= pixels(172,36,symbol);
    entry["appIconMode"]="hidden";
    ok &= pixels(172,36,hidden);
    add("launcherNativeIconModes",ok && app!=symbol && symbol!=hidden && app!=hidden);
    if(ok)EdgeChecks::writeSample(join(dir,L"launcher-application-icon.bmp"),app,172,36);
    bool rejects=true;
    for(auto key:{"appIconMode","appIconSize"}){
        auto bad=doc;bad["widgets"].array.front()[key]="wrong";
        try{profileFrom(json::dump(bad));rejects=false;}catch(const std::runtime_error &){}
    }
    add("appContentRejectsInvalidSettings",rejects);
    // Exercise two independent native window handles with identical captions and
    // different class icons. Neither belongs to a Running apps group.
    Task saved=foregroundWindow;
    auto previousTasks=std::move(tasks);
    tasks.clear();
    HWND first=CreateWindowExW(0,L"STATIC",L"Same document",WS_POPUP,0,0,64,64,nullptr,nullptr,instance,nullptr);
    HWND second=CreateWindowExW(0,L"STATIC",L"Same document",WS_POPUP,0,0,64,64,nullptr,nullptr,instance,nullptr);
    bool tracking=first && second;
    bool nativeIcons=false, sameTitle=false, textModes=false, noTint=false, fitted=false;
    if(tracking){
        SendMessageW(first,WM_SETICON,ICON_SMALL,reinterpret_cast<LPARAM>(LoadIconW(nullptr,IDI_INFORMATION)));
        SendMessageW(second,WM_SETICON,ICON_SMALL,reinterpret_cast<LPARAM>(LoadIconW(nullptr,IDI_ERROR)));
        entry["type"]="activeWindow";entry["appIconMode"]="app";
        tracking=updateForegroundWindow(first) && !updateForegroundWindow(first);
        auto firstIcon=TaskIconChecks::waitForIcon(foregroundWindow,16);
        std::vector<DWORD> firstRow,secondRow,comparison;
        bool drew=pixels(230,36,firstRow);
        sameTitle=updateForegroundWindow(second) && !updateForegroundWindow(second);
        auto secondIcon=TaskIconChecks::waitForIcon(foregroundWindow,16);
        drew&=pixels(230,36,secondRow);
        nativeIcons=drew && tasks.empty() && firstIcon && secondIcon && firstIcon->bgra!=secondIcon->bgra && firstRow!=secondRow;
        if(nativeIcons)EdgeChecks::writeSample(join(dir,L"active-window-application-icon.bmp"),secondRow,230,36);
        entry["theme"]["iconColor"]="#FF00FF";
        noTint=pixels(230,36,comparison) && secondRow==comparison;
        auto w=profileFrom(json::dump(doc)).widgets.front();
        auto appName=activeApplicationName(foregroundWindow);
        bool title=content(w).main==L"Same document";
        w.activeText="app";
        bool name=appName!=L"Application" && content(w).main==appName;
        w.activeText="both";
        bool both=compactValue(w,content(w))==L"Same document · "+appName;
        SetWindowTextW(second,(L"Same document — "+appName).c_str());
        updateForegroundWindow(second);
        both &= content(w).sub.empty();
        SetWindowTextW(second,L"");
        updateForegroundWindow(second);
        textModes=title && name && both && content(w).main==appName && content(w).sub.empty();
        entry["appIconSize"]=32;
        SetWindowTextW(second,L"An informative window caption");
        updateForegroundWindow(second);
        auto full=profileFrom(json::dump(doc));
        entry["appIconMode"]="hidden";
        auto blank=profileFrom(json::dump(doc));
        measureBarPreferences(full,monitors);measureBarPreferences(blank,monitors);
        fitted=full.widgets[0].preferredWidth==blank.widgets[0].preferredWidth+39 &&
            full.widgets[0].preferredHeight>=40;
        entry["surface"]="desktop";entry["appIconMode"]="symbol";
        bool large=pixels(250,96,app);
        entry["appIconMode"]="hidden";large&=pixels(250,96,hidden);
        fitted&=large && app!=hidden;
        entry["activeText"]="invalid";
        try{profileFrom(json::dump(doc));textModes=false;}catch(const std::runtime_error &){}
    }
    updateForegroundWindow(nullptr);
    Widget empty;empty.type="activeWindow";
    add("foregroundWindowTracking",tracking && sameTitle && content(empty).main==L"Desktop");
    add("foregroundApplicationIconWithoutTasks",nativeIcons && noTint);
    add("foregroundApplicationText",textModes);
    add("applicationCardAndFitGeometry",fitted);
    // A representative foreground snapshot uses the shell's installed application
    // artwork for the gallery image, without activating an external window.
    wchar_t windows[MAX_PATH]{};
    GetWindowsDirectoryW(windows,MAX_PATH);
    foregroundWindow={nullptr,nullptr,L"Documents",join(windows,L"explorer.exe")};
    entry["surface"]="desktop";entry["barHeightMode"]="fixed";entry["appIconMode"]="app";
    entry["appIconSize"]=32;entry["activeText"]="both";entry.object.erase("theme");
    bool painted=bool(TaskIconChecks::waitForIcon(foregroundWindow,32)) && pixels(286,112,app);
    if(painted)EdgeChecks::writeSample(join(dir,L"foreground-card.bmp"),app,286,112);
    bool savedContrast=contrast;
    contrast=true;
    bool hc=pixels(286,112,app);
    entry["appIconMode"]="symbol";hc&=pixels(286,112,symbol);
    entry["appIconMode"]="hidden";hc&=pixels(286,112,hidden);
    contrast=savedContrast;
    add("foregroundSystemContrast",hc && app==symbol && app!=hidden);
    foregroundWindow=std::move(saved);
    tasks=std::move(previousTasks);
    if(first)DestroyWindow(first);
    if(second)DestroyWindow(second);
    release(factory);
}
