#pragma once

// Measure card content only when the selected profile has an intrinsic axis.
// The same sizing is used for free windows, desktop cards and pinned cards.
bool measureFreeCard(const Profile &profile,Widget &w,const Display &display,int assignedWidth=0)
{
    if(!w.freeFitWidth && !w.freeFitHeight)return false;
    const auto &kind=w.type;
    auto &theme=w.hasTheme && !contrast?w.theme:profile.theme;
    const auto &area=freePlacementArea(w.positionReference,display);
    float naturalW=208,naturalH=92;
    auto textWidth=[&](const std::wstring &s){return barTextMetrics(w,theme,s,65536,false).widthIncludingTrailingWhitespace;};
    int count=0,cell=0,apps=0,adapters=0;
    if(kind=="tasks"){
        apps=std::max(1,int(tileGroupsOn(tasks,w,display.handle).size()));
        naturalW=float(apps*taskCellWidth(w,true));naturalH=float(taskCellHeight(w));
    }else if(kind=="clock"){
        naturalW=w.style=="analog"?160:w.style=="minimal"?232:352;
        naturalH=w.style=="analog"?160:w.clockShowDate?152:104;
    }else if(kind=="gpu" || kind=="system"){
        adapters=std::max(1,int(sensors.gpu.size()));
        naturalW=kind=="gpu"?236:276;
        if(kind=="gpu")for(const auto &gpu:sensors.gpu)naturalW=std::max(naturalW,textWidth(gpu.name)+86);
    }else if(kind=="cores"){
        if(sensors.coreMap.empty())sensors.topology();
        count=w.logical?0:int(sensors.coreMap.size());
        if(w.logical)for(const auto &core:sensors.coreMap)count+=int(core.size());
        count=std::max(1,count);cell=w.coreLabels=="usage"?40:w.coreLabels=="none"?26:32;
        naturalW=std::max(168,int(std::ceil(std::sqrt(count*1.7)))*cell+32);
    }else if(kind=="spacer"){naturalW=32;naturalH=32;}
    else if(kind=="visualizer"){naturalW=256;naturalH=112;}
    else if(kind=="nowPlaying"){naturalW=w.mediaArtwork?344:276;naturalH=128;}
    else if(kind=="lyrics"){naturalW=344;naturalH=w.lyricContext=="current"?124:168;}
    else if(kind=="cpu"){naturalW=216;naturalH=w.cpuChart=="history"?128:96;}
    else if(kind=="note")naturalW=std::max(180.f,textWidth(w.noteText.empty()?L"Click to write":w.noteText)+40);
    else if(kind=="launcher" || kind=="activeWindow" || kind=="date" || kind=="startMenu" ||
            kind=="tray" || kind=="uptime" || kind=="notifications" || kind=="brightness"){
        naturalW=std::max(144.f,textWidth(compactValue(w,content(w)))+barContentChrome(w)+24);
        naturalH=kind=="activeWindow" && w.activeText=="both"?104:86;
    }
    const int oldW=w.freeNaturalWidth,oldH=w.freeNaturalHeight;
    w.freeNaturalWidth=std::min(640,int(std::ceil(naturalW)));
    int widthDip=assignedWidth>0?assignedWidth:freeSize(w,area,display.dpi).cx;
    float width=std::max(1,std::min(scaled(widthDip,display.dpi),widthOf(area)))*96.f/display.dpi;
    float pad=measuredCardBody(profile,w,width,4320,display.dpi).pad;
    if(kind=="tasks"){
        int columns=std::max(1,int(width/taskCellWidth(w,true)));
        naturalH=float(taskCellHeight(w)*((apps+columns-1)/columns));
    }else if(kind=="gpu")naturalH=2*pad+23+adapters*(w.gpuShowMemory?38:22)-5;
    else if(kind=="system"){
        int gpuCount=int(sensors.gpu.size());
        naturalH=2*pad+23+55+5+(gpuCount+2)*17-1;
        SystemCoreStrip strip(width,pad,gpuCount,systemCoreCount(w));
        if(strip.columns)naturalH=strip.bottom+pad;
    }
    else if(kind=="cores"){
        int columns=std::max(1,int((width-2*pad)/cell));
        naturalH=2*pad+25+float((count+columns-1)/columns*cell);
    }else if(kind=="note"){
        auto metrics=barTextMetrics(w,theme,w.noteText.empty()?L"Click to write":w.noteText,std::max(1.f,width-2*pad),true);
        naturalH=std::max(88.f,2*pad+23+metrics.height);
    }
    int heightDip=int(std::ceil(naturalH));
    if(scaled(heightDip,display.dpi)*96.f/display.dpi+.0001f<naturalH)++heightDip;
    else if(heightDip>1 && scaled(heightDip-1,display.dpi)*96.f/display.dpi+.0001f>=naturalH)--heightDip;
    w.freeNaturalHeight=std::min(4320,heightDip);
    return (w.freeFitWidth && oldW!=w.freeNaturalWidth) || (w.freeFitHeight && oldH!=w.freeNaturalHeight);
}
