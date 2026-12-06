#pragma once

// Change only the second adapter name; the bitmap will change exactly when its row is visible.
template<class Report> void checkContentResizeRows(Report add)
{
    IWICImagingFactory *factory=nullptr;
    bool pixels=SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&factory)));
    auto saved=sensors.gpu;
    sensors.gpu={{L"Integrated graphics",L"0",18,512,1024},{L"Discrete graphics",L"1",72,1024,2048}};
    bool exact=true,systemRows=true,sampling=true;
    auto savedDisk=sensors.disk;
    for(unsigned dpi:{96u,120u,144u,192u}){
        Widget widget;widget.type="gpu";widget.surface="desktop";widget.hasTheme=true;widget.theme.radius=18;
        auto render=[&](int height,std::vector<DWORD> &pixels){
            Tile tile;tile.w=widget;
            int width=scaled(240,dpi),pxHeight=scaled(height,dpi);
            tile.rect={0,0,width,pxHeight};
            return EdgeChecks::raster(factory,tile,dpi,width,pxHeight,pixels);
        };
        auto secondVisible=[&](int height){
            std::vector<DWORD> first,second;
            sensors.gpu[1].name=L"Discrete graphics";
            if(!render(height,first))return false;
            sensors.gpu[1].name=L"Other adapter";
            return render(height,second) && first!=second;
        };
        pixels&=!secondVisible(106) && secondVisible(124);
        widget.gpuShowMemory=false;
        pixels&=!secondVisible(85) && secondVisible(92);
        for(bool memory:{false,true})for(int radius:{0,22,80}){
            widget.gpuShowMemory=memory;widget.theme.radius=radius;
            auto stops=contentHeightStops(current,widget,240,dpi,2);
            exact&=stops.size()==3 && !secondVisible(stops.back()-1) && secondVisible(stops.back());
        }
        widget.type="system";
        auto stops=contentHeightStops(current,widget,240,dpi,2);
        auto diskVisible=[&](int height){
            std::vector<DWORD> first,second;
            sensors.disk=2048;
            if(!render(height,first))return false;
            sensors.disk=100000000;
            return render(height,second) && first!=second;
        };
        systemRows&=stops.size()==6 && !diskVisible(stops[4]-1) && diskVisible(stops[4]) &&
                    contentHeightStops(current,widget,150,dpi,2).size()==1;
        for(size_t i=1;i<stops.size();++i){
            auto body=resizeCardBody(current,widget,240,stops[i],dpi);
            auto kinds=readoutSensors(widget,body,2);
            sampling&=(kinds.count("gpu")!=0)==(i>=2) && (kinds.count("disk")!=0)==(i>=4) &&
                      (kinds.count("network")!=0)==(i>=5);
        }
    }
    {
        const auto coreMap=sensors.coreMap;
        sensors.coreMap.clear();for(int i=0;i<16;i++)sensors.coreMap.push_back({i*2,i*2+1});
        bool fit=true;
        for(unsigned dpi:{96u,120u,144u,168u,192u})for(int width:{240,257,276}){
            Display screen{};screen.dpi=dpi;screen.work=screen.monitor={0,0,1920,1080};
            Widget item;item.type="system";item.surface="desktop";item.systemCores="logical";
            item.w=width;item.freeFitHeight=true;
            measureFreeCard(current,item,screen);
            auto body=resizeCardBody(current,item,width,item.freeNaturalHeight,dpi);
            SystemCoreStrip grid(body.w,body.pad,2,32);
            fit &= grid.fits(body.h,body.pad);
            auto stops=contentHeightStops(current,item,width,dpi,2);
            fit &= !stops.empty() && stops.back()==item.freeNaturalHeight;
        }
        sensors.coreMap=coreMap;
        add("fitCombinedSystemIncludesEveryCoreAtFractionalDpi",fit);
    }
    sensors.gpu=std::move(saved);sensors.disk=savedDisk;
    release(factory);
    add("resizeGpuRowsAlwaysFullyPadded",pixels);
    add("resizeGpuStopsMatchPixelsAcrossRadiiAndDpi",exact);
    add("resizeSystemStopsMatchInstalledAdaptersDiskAndNetwork",systemRows);
    add("resizeSensorDemandMatchesVisibleRows",sampling);
    bool square=true;
    Widget grid;grid.type="cores";grid.surface="desktop";
    for(int count:{8,12,17,32,96})for(unsigned dpi:{96u,120u,144u,192u}){
        int hits=0;
        for(int raw=87;raw<340;raw++){
            int w=304,h=raw;
            snapCoreGrid(current,grid,dpi,count,false,true,w,h,900,650);
            if(h==raw)continue;
            const auto cells=coreGridMetrics(resizeCardBody(current,grid,w,h,dpi),count);
            square&=w==304 && std::abs(h-raw)<=6 && std::abs(cells.width-cells.height)*dpi/96.f<=1;
            hits++;
        }
        square&=hits>0;
    }
    add("coreGridResizeSnapsToSquareCells",square);
    Sensors grouped;
    grouped.setCoreMap({{64,65},{0,1},{2,3}});
    grouped.acceptCpuReadings({{L"1,0",70},{L"1,1",90},{L"0,0",10},{L"0,1",20},{L"0,2",30},{L"0,3",40},
                               {L"1,_Total",99},{L"_Total",43}});
    add("processorGroupsKeepIndependentThreadAndCoreValues",grouped.groupedProcessors && grouped.cpu==43 &&
        grouped.threads==std::vector<double>({10,20,30,40,70,90}) && grouped.cores==std::vector<double>({80,15,35}));
    Display display{};display.work={100,50,1100,850};display.monitor={0,0,1200,900};display.dpi=96;
    Widget note;note.surface="desktop";note.type="note";note.w=178;note.h=71;
    note.fitWidth=note.fitHeight=true;
    auto legacy=freeSize(note,display.work,display.dpi);
    note.freeWidthPercent=25;note.freeFitHeight=true;note.noteText=L"First line";
    measureFreeCard(current,note,display);
    auto first=freeSize(note,display.work,display.dpi);
    note.noteText=std::wstring(300,L'M');
    measureFreeCard(current,note,display);
    auto wrapped=freeSize(note,display.work,display.dpi);
    add("freeContentAndPercentagePreserveLegacyBarModes",legacy.cx==178 && legacy.cy==71 &&
        first.cx==250 && wrapped.cx==250 && wrapped.cy>first.cy);
}
