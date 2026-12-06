#pragma once
#include "content_resize_check.hpp"

template<class Report> void checkWidgetReadouts(const std::wstring &dir,Report add)
{
    const bool wasGallery=galleryMode;
    checkContentResizeRows(add);
    galleryMode=true; // November 21, 2026, 09:41 in en-GB.
    auto widget=[](const char *type,const char *key,const Value &value){
        auto doc=json::parse(R"({"version":1,"widgets":[{"id":"readout","type":"clock","surface":"desktop"}]})");
        auto &w=doc["widgets"].array.front();w["type"]=type;
        if(key)w[key]=value;
        return profileFrom(json::dump(doc)).widgets.front();
    };
    const auto presetClock=widget("clock",nullptr,"");
    const auto am=content(widget("clock","clockFormat","12h")).main;
    const auto military=content(widget("clock","clockFormat","24h")).main;
    add("readoutClockFormats",am.find(L"9:41")!=std::wstring::npos && military==L"09:41" && am!=military &&
        content(presetClock).main==clockText(false));
    add("readoutDateFormats",content(widget("date","dateFormat","short")).main==clockText(true) &&
        content(widget("date","dateFormat","iso")).main==L"2026-11-21" &&
        content(widget("date","dateFormat","weekday")).main==L"Saturday" &&
        content(widget("date","dateFormat","long")).main.find(L"November")!=std::wstring::npos);

    const auto used=sensors.mem,total=sensors.memTotal,up=sensors.up,down=sensors.down,cpu=sensors.cpu;
    const auto threads=sensors.threads,cores=sensors.cores;
    sensors.mem=4096;sensors.memTotal=16384;sensors.down=4096;sensors.up=8192;
    auto mem=[&](const char *mode){return content(widget("memory","memoryValue",mode));};
    bool memory=mem("used").main==bytes(4096) && mem("available").main==bytes(12288) &&
            mem("available").fraction==.75 && mem("percent").main==L"25%";
    sensors.mem=sensors.memTotal=0;
    memory&=!std::isfinite(mem("percent").fraction) && mem("percent").main.find(L"%")==std::wstring::npos;
    add("readoutMemoryModes",memory);
    auto rx=widget("network","networkValue","receive"),tx=widget("network","networkValue","send"),both=widget("network","networkValue","both");
    auto received=compactValue(rx,content(rx)),sent=compactValue(tx,content(tx)),joined=compactValue(both,content(both));
    add("readoutNetworkDirections",received==L"\u2193 "+bytes(4096,true) && sent==L"\u2191 "+bytes(8192,true) &&
        joined.find(received)!=joined.npos && joined.find(sent)!=joined.npos && joined.find(sent)==joined.rfind(sent));
    Tile compact;compact.w=rx;compact.w.surface="top";compact.w.fitHeight=true;
    auto rxSignature=sampleSignature(compact);sensors.up*=2;
    bool ignoreInvisible=sampleSignature(compact)==rxSignature;
    compact.w.networkValue="both";auto bothSignature=sampleSignature(compact);sensors.up*=2;
    compact.w.type="cores";sensors.cpu=25;auto coreSignature=sampleSignature(compact);
    sensors.cores={10,40};sensors.threads={10,10,40,40};
    ignoreInvisible&=sampleSignature(compact)==coreSignature;
    compact.w.type="network";
    add("readoutVisibleChangesOnly",ignoreInvisible && sampleSignature(compact)!=bothSignature &&
        neededSensors({presetClock.type}).empty() && neededSensors({"cores"})==std::set<std::string>{"cpu"} &&
        clockDelay(widgetTime(),true)==60000);
    IWICImagingFactory *factory=nullptr;
    bool imaging=SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&factory)));
    auto raster=[&](Widget w,std::vector<DWORD>& pixels) {
        Tile t;t.screen=0;t.w=std::move(w);t.rect={0,0,320,150};
        return imaging && EdgeChecks::raster(factory,t,96,320,150,pixels);
    };
    std::vector<DWORD> a,b,c;
    // Keep overall CPU and both adapter readings constant; only a per-core cell should move.
    {
        Tile summary;summary.screen=0;summary.rect={0,0,340,304};
        summary.w=widget("system","systemCores","physical");
        auto originalGpu=sensors.gpu;
        sensors.gpu={{L"Integrated",L"0",33,128,512},{L"Discrete",L"1",14,829,16384}};
        sensors.cores.assign(16,20);sensors.threads.assign(32,25);
        auto capture=[&](std::vector<DWORD> &out){return EdgeChecks::raster(factory,summary,96,340,304,out);};
        auto key=sampleSignature(summary);
        bool first=imaging && capture(a);sensors.cores[4]=90;
        bool updated=key!=sampleSignature(summary) && first && capture(b) && a!=b;
        summary.w=widget("system","systemCores","logical");
        bool logicalView=capture(c) && c!=b;
        summary.w=widget("system","systemCores","off");
        bool optional=capture(a) && a!=c;
        sensors.gpu=originalGpu;
        add("combinedSystemTracksCoreAndThreadCellsAlongsideTwoAdapters",updated && logicalView && optional);
    }
    auto clockChanged=[&](const char *face){
        auto normal=presetClock,hidden=widget("clock","clockShowDate",false);
        normal.style=hidden.style=face;
        return raster(normal,a) && raster(hidden,b) && a!=b;
    };
    add("readoutClockDateVisibility",clockChanged("digital") && clockChanged("minimal") && clockChanged("analog"));
    sensors.cpu=50;sensors.cores={23,75};sensors.threads={10,36,52,98};
    auto coreWidget=widget("cores","coreLabels","index");
    bool labels=raster(coreWidget,a) && raster(widget("cores","coreLabels","usage"),b) && a!=b &&
        raster(widget("cores","coreLabels","none"),c) && b!=c && a!=c;
    add("readoutCoreLabels",labels && EdgeChecks::writeSample(join(dir,L"core-usage-labels.bmp"),b,320,150));
    auto logical=widget("cores","logicalThreads",true);
    add("readoutProcessorSource",raster(logical,b) && a!=b);
    release(factory);
    auto rejected=[&](const char *type,const char *key,const Value &v){
        try{widget(type,key,v);return false;}catch(const std::runtime_error&){return true;}
    };
    add("readoutRejectsInvalidSettings",rejected("clock","clockFormat",false) &&
        rejected("date","dateFormat","garbage") && rejected("clock","clockShowDate","false") &&
        rejected("cores","coreLabels","bad") && rejected("memory","memoryValue",12) && rejected("network","networkValue","net"));
    sensors.cpu=cpu;sensors.cores=cores;sensors.threads=threads;sensors.mem=used;sensors.memTotal=total;
    sensors.up=up;sensors.down=down;galleryMode=wasGallery;
}
