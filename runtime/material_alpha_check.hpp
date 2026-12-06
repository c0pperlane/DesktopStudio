#pragma once

template<class Report> void checkWidgetBlurMask(Report add)
{
    auto saved=current;
    const bool wasContrast=contrast,wasTransparency=transparencyEffects;
    contrast=false;transparencyEffects=true;
    monitors.push_back({nullptr,{0,0,900,900},{0,0,900,900},96,L"Blur mask",false});
    IWICImagingFactory *wic=nullptr;
    CoCreateInstance(CLSID_WICImagingFactory,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&wic));
    bool matches=true;
    for(unsigned dpi:{96u,120u,144u})for(const std::string style:{"floating","flush","melt"})
    for(const std::string side:{"top","bottom","left","right"})for(unsigned ends:{0u,1u,3u}){
        current=Profile{};current.topBarEdgeStyle=current.dockEdgeStyle=style;current.dockEdge=side;
        const bool vertical=side=="left" || side=="right";
        Tile tile;tile.screen=monitors.size()-1;monitors.back().dpi=dpi;
        tile.w.surface=side=="top"?"top":"dock";tile.w.type="spacer";tile.dockBacking=true;
        current.theme.radius=24;current.theme.backgroundOpacity=100;
        current.topBarOpacity=current.dockOpacity=100;
        tile.rect={0,0,vertical?45:153,vertical?153:45};
        if(style=="melt"){tile.cornerEnds=ends;tile.returnPixels=ends?2:0;}
        auto bounds=tileWindowBounds(tile);
        HRGN region=tileBlurRegion(tile,tile.rect);
        std::vector<DWORD> pixels;
        if(!region || !EdgeChecks::raster(wic,tile,dpi,widthOf(bounds),heightOf(bounds),pixels))matches=false;
        else{
            const int width=widthOf(bounds),height=heightOf(bounds);
            auto alphaAt=[&](int x,int y)->unsigned{
                // Beyond the window the face continues (it is cut by the window edge, not by a curve).
                if(x<0 || y<0 || x>=width || y>=height)return 255;
                return pixels[size_t(y)*width+x]>>24;
            };
            for(int y=0;y<height;++y)for(int x=0;x<width;++x){
                unsigned alpha=alphaAt(x,y);
                const bool inside=PtInRegion(region,x,y)!=FALSE;
                // Blur must never sit behind the antialiased rim, where it shows outside the stroke.
                if(inside && alpha<250)matches=false;
                bool solid=alpha==255 && alphaAt(x-1,y)==255 && alphaAt(x+1,y)==255 &&
                           alphaAt(x,y-1)==255 && alphaAt(x,y+1)==255;
                if(solid && !inside)matches=false;
            }
        }
        if(region)DeleteObject(region);
    }
    add("widgetBlurMaskMatchesPaintAcrossEdgesDpiAndShortMeltReturns",matches);
    current=Profile{};current.theme.backdropBlur=true;current.theme.backgroundOpacity=100;
    Tile tile;tile.w.type="spacer";tile.w.surface="pinned";
    tile.screen=monitors.size()-1;tile.shellEdge.local={0,59,160,60};
    HRGN narrow=tileBlurRegion(tile,{0,0,80,60}),wide=tileBlurRegion(tile,{0,0,160,60});
    bool resizes=narrow && wide && !PtInRegion(narrow,125,30) && PtInRegion(wide,125,30) &&
        !PtInRegion(wide,80,59) && PtInRegion(wide,80,58);
    if(narrow)DeleteObject(narrow);
    if(wide)DeleteObject(wide);
    add("resizedWidgetBlurPreservesShellRevealStrip",resizes);
    bool eligible=!wantsBackdropBlur(tile);
    tile.w.hasTheme=true;tile.w.theme=current.theme;tile.w.theme.backgroundOpacity=40;
    eligible &= wantsBackdropBlur(tile);
    tile.w.surface="dock";current.dockBackdrop="continuous";
    eligible &= !wantsBackdropBlur(tile);
    tile.w.hasTheme=false;tile.dockBacking=true;current.dockOpacity=40;
    eligible &= wantsBackdropBlur(tile);
    current.dockOpacity=100;eligible &= !wantsBackdropBlur(tile);
    current.dockOpacity=40;transparencyEffects=false;eligible &= !wantsBackdropBlur(tile);
    transparencyEffects=true;contrast=true;eligible &= !wantsBackdropBlur(tile);
    add("onlyVisibleTranslucentSurfaceOwnerRequestsWidgetBlur",eligible);
    {
        // Frosted hover: an unblurred translucent item blurs only while hovered; a task strip only
        // while one of its buttons is hovered; opaque items never.
        current=Profile{};current.highlightBlur=true;
        contrast=false;transparencyEffects=true;
        Tile item;item.w.type="clock";item.w.surface="desktop";item.w.hasTheme=true;
        item.w.theme=current.theme;item.w.theme.backgroundOpacity=50;item.w.theme.backdropBlur=false;
        bool frost=!wantsBackdropBlur(item);
        item.hover=true;frost &= wantsBackdropBlur(item);
        item.w.theme.backgroundOpacity=100;frost &= !wantsBackdropBlur(item);
        item.w.theme.backgroundOpacity=50;item.w.type="tasks";frost &= !wantsBackdropBlur(item);
        item.hoveredTaskCell=1;frost &= wantsBackdropBlur(item);
        current.highlightBlur=false;frost &= !wantsBackdropBlur(item);
        add("frostedHoverBlursOnlyHoveredTranslucentItems",frost);
    }
    release(wic);monitors.pop_back();current=std::move(saved);
    contrast=wasContrast;transparencyEffects=wasTransparency;
}

template<class Report> void checkBackgroundOpacity(Report add)
{
    auto saved=current;
    IWICImagingFactory *wic=nullptr;
    CoCreateInstance(CLSID_WICImagingFactory,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&wic));
    bool faces=true,foreground=true;
    for(const std::string &style:{"floating","flush","melt"}){
        for(const std::string &finish:{"soft","glass","outline","tonal"}){
            for(int percent:{0,35,100}){
                current=profileFrom("{\"version\":1,\"theme\":{\"backgroundOpacity\":"+std::to_string(percent)+
                    "},\"widgets\":[{\"id\":\"alpha\",\"type\":\"spacer\",\"surface\":\"desktop\"}]}");
                current.dockEdgeStyle=style;
                Tile tile;
                tile.w=current.widgets.front();tile.w.finish=finish;
                tile.w.surface=style=="floating"?"desktop":"dock";
                std::vector<DWORD> pixels;
                if(!EdgeChecks::raster(wic,tile,120,200,72,pixels)){faces=false;continue;}
                const int expected=MulDiv(percent,255,100);
                const auto alpha=pixels[36*200+100]>>24;
                faces &= std::abs(int(alpha)-expected)<=1 && (pixels[0]>>24)<5;
                faces &= std::none_of(pixels.begin(),pixels.end(),[&](DWORD c){return int(c>>24)>expected+1;});
            }
        }
    }
    current=profileFrom(R"({"version":1,"theme":{"backgroundOpacity":0},"widgets":[{"id":"alpha","type":"clock","surface":"desktop","width":280,"height":130}]})");
    Tile clock;
    clock.w=current.widgets.front();
    std::vector<DWORD> textPixels;
    foreground=EdgeChecks::raster(wic,clock,96,280,130,textPixels) &&
        std::count_if(textPixels.begin(),textPixels.end(),[](DWORD c){return (c>>24)>245;})>30 &&
        textPixels[65*280+2]==0;
    current.dockOpacity=50;
    current.theme.backgroundOpacity=70;
    Tile backing;
    backing.dockBacking=true;backing.w.type="spacer";backing.w.surface="dock";
    std::vector<DWORD> backingPixels;
    const bool combined=EdgeChecks::raster(wic,backing,96,200,72,backingPixels) &&
        std::abs(int(backingPixels[36*200+100]>>24)-89)<=1 &&
        std::none_of(backingPixels.begin(),backingPixels.end(),[](DWORD c){return (c>>24)>90;});
    add("dockOpacityComposesOnceInBackdropPixels",combined);
    add("backgroundOpacityCoversFillAndStrokeOnce",faces);
    add("transparentCardKeepsClockOpaque",foreground);
    auto material=profileFrom(R"({"version":1,"theme":{"backgroundOpacity":80,"backdropBlur":true},"topBarOpacity":5,"dockOpacity":15,"topBarMaterialOpacity":50,"dockMaterialOpacity":75,"topBarBlur":true,"dockBlur":false,"widgets":[]})");
    const bool wasContrast=contrast,wasTransparency=transparencyEffects;
    contrast=false;transparencyEffects=true;
    bool barPixels=true,blurOwners=true;
    for(const std::string shape:{"floating","flush","melt"})for(const std::string surface:{"top","dock"})
    for(bool shared:{false,true}){
        current=material;
        current.topBarEdgeStyle=current.dockEdgeStyle=shape;
        current.topBarBackdrop=current.dockBackdrop=shared?"continuous":"islands";
        Tile face;face.w.type="spacer";face.w.surface=surface;face.dockBacking=shared;
        if(!shared){face.w.hasTheme=true;face.w.theme=current.theme;face.w.theme.backgroundOpacity=60;face.w.theme.backdropBlur=false;}
        // A bar's own opacity is absolute: the widget style's 80% or 60% no longer scales it.
        const int expected=surface=="top"?50:75;
        std::vector<DWORD> rendered;
        barPixels &= EdgeChecks::raster(wic,face,96,200,72,rendered) &&
                     std::abs(int(rendered[36*200+100]>>24)-MulDiv(expected,255,100))<=1;
        blurOwners &= wantsBackdropBlur(face)==(surface=="top");
        if(shared){
            face.dockBacking=false;
            blurOwners &= !wantsBackdropBlur(face);
        }
    }
    add("customBarOpacityComposesOnceAcrossAllBarShapes",barPixels);
    add("customBarBlurSelectsOnlyItsOwnPaintedFace",blurOwners);
    auto legacy=material.doc;
    for(const auto key:{"topBarMaterialOpacity","dockMaterialOpacity","topBarBlur","dockBlur"})legacy.object.erase(key);
    current=profileFrom(json::dump(legacy));
    Tile island;island.w.surface="top";island.w.type="spacer";
    bool inherits=materialFaceOpacity(island)==80 && wantsBackdropBlur(island);
    island.dockBacking=true;current.topBarBackdrop="continuous";
    inherits &= materialFaceOpacity(island)==4 && wantsBackdropBlur(island);
    island.dockBacking=false;island.w.surface="desktop";current=material;
    inherits &= materialFaceOpacity(island)==80 && wantsBackdropBlur(island);
    add("legacyBarMaterialAndDesktopOpacityPreserved",inherits);
    bool rejectsInvalid=true;
    for(const auto key:{"topBarMaterialOpacity","dockMaterialOpacity","topBarBlur","dockBlur"}){
        auto bad=material.doc;bad[key]=std::string("true");
        try{profileFrom(json::dump(bad));rejectsInvalid=false;}catch(const std::runtime_error &){}
    }
    add("barMaterialOverridesValidateProfileTypes",rejectsInvalid);
    contrast=wasContrast;transparencyEffects=wasTransparency;
    release(wic);
    current=std::move(saved);
}
