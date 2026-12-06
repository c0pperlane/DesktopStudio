#pragma once

// Coordinates in these checks run along the selected monitor edge and inward from it.
// The expected sample points do not use the renderer's path builder.
namespace EdgeChecks
{
POINT samplePoint(const std::string &edge, int width, int height, int along, int inward)
{
    if (edge == "bottom") return {along, height - 1 - inward};
    if (edge == "left") return {inward, along};
    if (edge == "right") return {width - 1 - inward, along};
    return {along, inward};
}

bool raster(IWICImagingFactory *factory, Tile &tile, unsigned dpi, int width, int height, std::vector<DWORD> &pixels,
            ULONGLONG frameTime=GetTickCount64())
{
    IWICBitmap *image = nullptr;
    if (!factory || FAILED(factory->CreateBitmap(width, height, GUID_WICPixelFormat32bppPBGRA, WICBitmapCacheOnLoad, &image)))
        return false;
    auto props = D2D1::RenderTargetProperties(D2D1_RENDER_TARGET_TYPE_SOFTWARE,
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED), float(dpi), float(dpi));
    HRESULT hr = d2d->CreateWicBitmapRenderTarget(image, props, &tile.target);
    if (SUCCEEDED(hr)) hr = tile.target->CreateSolidColorBrush(rgb(0), &tile.brush);
    if (SUCCEEDED(hr))
    {
        tile.target->BeginDraw();
        tile.target->Clear(D2D1::ColorF(0, 0.f));
        Card(tile, 96.f * width / dpi, 96.f * height / dpi,frameTime).draw();
        hr = tile.target->EndDraw();
    }
    if (SUCCEEDED(hr))
    {
        pixels.resize(size_t(width) * height);
        hr = image->CopyPixels(nullptr, width * 4, UINT(pixels.size() * 4), reinterpret_cast<BYTE *>(pixels.data()));
    }
    release(image);
    return SUCCEEDED(hr);
}

// A 32-bit top-down BMP preserves the actual sampled Direct2D pixels for inspecting an
// acceptance failure or composing the comparison image outside the resident process.
bool writeSample(const std::wstring &path, const std::vector<DWORD> &pixels, int width, int height)
{
    BITMAPFILEHEADER file{};
    BITMAPV4HEADER info{};
    file.bfType = 0x4d42;
    file.bfOffBits = sizeof(file) + sizeof(info);
    file.bfSize = file.bfOffBits + DWORD(pixels.size() * 4);
    info.bV4Size = sizeof(info);
    info.bV4Width = width;
    info.bV4Height = -height;
    info.bV4Planes = 1;
    info.bV4BitCount = 32;
    info.bV4V4Compression = BI_BITFIELDS;
    info.bV4SizeImage = DWORD(pixels.size() * 4);
    info.bV4RedMask = 0xff0000; info.bV4GreenMask = 0xff00; info.bV4BlueMask = 0xff; info.bV4AlphaMask = 0xff000000;
    info.bV4CSType = LCS_sRGB;
    std::string bytes(reinterpret_cast<char *>(&file), sizeof(file));
    bytes.append(reinterpret_cast<char *>(&info), sizeof(info));
    bytes.append(reinterpret_cast<const char *>(pixels.data()), pixels.size() * 4);
    return writeAtomic(path, bytes);
}

bool shape(IWICImagingFactory *factory, const std::wstring &dir, const std::string &edge,
           const std::string &style, unsigned dpi)
{
    bool lateral = edge == "left" || edge == "right";
    int extent = scaled(170, dpi), depth = scaled(42, dpi);
    int width = lateral ? depth : extent, height = lateral ? extent : depth;
    current.topBarEdgeStyle = current.dockEdgeStyle = style;
    current.dockEdge = edge == "top" ? "bottom" : edge;
    Tile tile;
    tile.screen = monitors.size() - 1;
    monitors.back().dpi = dpi;
    tile.rect = {0, 0, width, height};
    tile.w.type = "spacer";
    tile.w.surface = edge == "top" ? "top" : "dock";
    tile.w.finish = "soft";
    tile.w.hasTheme = true;
    tile.w.theme.radius = 16;
    tile.w.theme.bg = tile.w.theme.panel = 0x151515;
    tile.w.theme.border = 0xa4a4a4;

    std::vector<DWORD> pixels;
    if (!raster(factory, tile, dpi, width, height, pixels)) return false;
    auto alpha = [&](int along, int inward) {
        auto point = samplePoint(edge, width, height, along, inward);
        return pixels[size_t(point.y) * width + point.x] >> 24;
    };
    bool ok = alpha(extent / 2, 0) == 255 && alpha(extent / 2, depth / 2) == 255;
    // The free corners belong to the wallpaper in every mode.
    ok &= alpha(1, depth - 2) < 16 && alpha(extent - 2, depth - 2) < 16;
    if (dpi == 144 && edge == "top")
    {
        Tile example;
        example.screen = tile.screen;
        example.w = tile.w;
        example.w.type = "launcher";
        example.w.caption = L"Desktop Studio";
        example.rect = tile.rect;
        std::vector<DWORD> rendered;
        ok &= raster(factory, example, dpi, width, height, rendered) &&
              writeSample(join(dir, L"edge-" + wide(style) + L".bmp"), rendered, width, height);
    }
    if (style == "floating") return ok && alpha(1, 1) < 16;
    auto color = [&](int along, int inward) {
        auto p = samplePoint(edge, width, height, along, inward);
        return pixels[size_t(p.y) * width + p.x];
    };
    // The middle of the shared screen edge is a continuous fill, without an outline seam.
    ok &= color(extent / 2, 0) == color(extent / 2, depth / 2);
    auto cornerProbe = scaled(3, dpi);
    ok &= style == "flush" ? alpha(cornerProbe, cornerProbe) == 255 : alpha(cornerProbe, cornerProbe) < 32;
    // Along both ends of a melt the surface widens close to the screen frame.
    if (style == "melt")
    {
        const auto offset = scaled(8, dpi);
        for (int along : {offset, extent - 1 - offset})
            ok &= alpha(along, 0) > 220 && alpha(along, scaled(8, dpi)) < 32;
    }

    HWND window = CreateWindowExW(WS_EX_NOACTIVATE, L"STATIC", nullptr, WS_POPUP,
                                  0, 0, width, height, nullptr, nullptr, instance, nullptr);
    HRGN region = CreateRectRgn(0, 0, 0, 0);
    Value reason;
    reason["paint"] = ok;
    int lostAlpha=0, lostX=0, lostY=0;
    if (window && region)
        for (bool composed : {true, false})
        {
            applyTileShape(tile, window, tile.rect, scaled(tile.w.theme.radius, dpi), composed);
            ok &= GetWindowRgn(window, region) != ERROR;
            if (composed)
                for (int y = 0; y < height; ++y)
                    for (int x = 0; x < width; ++x)
                        if (int(pixels[size_t(y)*width+x] >> 24) > lostAlpha && !PtInRegion(region,x,y))
                        {
                            lostAlpha = int(pixels[size_t(y)*width+x] >> 24); lostX=x; lostY=y;
                        }
            auto hits = [&](int along, int inward) {
                auto p = samplePoint(edge, width, height, along, inward);
                return PtInRegion(region, p.x, p.y) != FALSE;
            };
            ok &= hits(extent / 2, 0) && hits(extent / 2, depth / 2) && !hits(1, depth - 2);
            if (style == "flush") ok &= hits(cornerProbe, cornerProbe);
            else ok &= !hits(scaled(2, dpi), scaled(8, dpi)) && hits(scaled(13, dpi), scaled(2, dpi));
            reason[composed ? "alphaHit" : "fallbackHit"] = ok;
        }
    else ok = false;
    if (region) DeleteObject(region);
    if (window) DestroyWindow(window);
    ok &= lostAlpha == 0;
    if (!ok)
    {
        reason["clippedAlpha"]=lostAlpha; reason["clippedX"]=lostX; reason["clippedY"]=lostY;
        writeAtomic(join(dir,wide("failure-"+style+"-"+edge+"-"+std::to_string(dpi)+".json")),json::dump(reason));
    }
    return ok;
}

// Check the perpendicular return in screen-axis coordinates, including the
// clear area between two tails, the border-free wall and both region modes.
bool cornerReturns(IWICImagingFactory *factory,unsigned dpi,const std::string &edge)
{
    const bool side=edge=="left" || edge=="right";
    auto display=monitors.back();
    auto &d=monitors.back();
    d.dpi=dpi;d.monitor=d.sizingWork=d.work={-1900,-880,-700,-80};
    current.topBarEdgeStyle=current.dockEdgeStyle="melt";
    current.dockEdge=edge=="top"?"bottom":edge;
    auto oldBacking=current.dockBackdrop;
    bool ok=true;
    for(unsigned ends:{1u,2u,3u}){
        Tile tile;tile.screen=monitors.size()-1;tile.w.type="spacer";
        tile.w.surface=edge=="top"?"top":"dock";tile.w.finish="soft";
        tile.w.hasTheme=true;tile.w.theme.radius=22;tile.w.theme.bg=0x141414;tile.w.theme.border=0xaaaaaa;
        // A full-width shared backing encounters both walls.
        tile.dockBacking=ends==3 && edge!="top";
        current.dockBackdrop=tile.dockBacking?"continuous":"islands";
        RECT logical=d.monitor;
        int length=scaled(100,dpi),depth=scaled(40,dpi);
        if(ends==1){if(side)logical.bottom=logical.top+length;else logical.right=logical.left+length;}
        if(ends==2){if(side)logical.top=logical.bottom-length;else logical.left=logical.right-length;}
        if(edge=="left")logical.right=logical.left+depth;
        if(edge=="right")logical.left=logical.right-depth;
        if(edge=="top")logical.bottom=logical.top+depth;
        if(edge=="bottom")logical.top=logical.bottom-depth;
        tile.rect=logical;updateCornerEnds(tile,logical);
        auto window=tileWindowBounds(tile);
        int width=widthOf(window),height=heightOf(window);
        if(tile.cornerEnds!=ends || !tile.returnPixels){ok=false;continue;}
        EdgeShape shape(attachedFace(current,tile.w),float(widthOf(logical)),float(heightOf(logical)),
                        tileTheme(tile.w).radius*dpi/96.f,true,dpi/96.f,tile.dockBacking,ends);
        std::vector<DWORD> pixels;
        if(!raster(factory,tile,dpi,width,height,pixels)){ok=false;continue;}
        auto color=[&](int u,int v){
            auto point=samplePoint(edge,width,height,u,v);
            return pixels[size_t(point.y)*width+point.x];
        };
        int extent=side?height:width;
        for(unsigned bit:{1u,2u}){
            int wall=bit==1?0:extent-1;
            if(ends&bit){
                ok &= color(wall,depth/2)==color(extent/2,depth/2);
                ok &= (color(wall,depth+tile.returnPixels/3)>>24)>180;
            }else ok &= color(wall,depth-2)==0;
        }
        ok &= color(extent/2,depth+1)==0;
        HRGN alpha=shape.region(true),binary=shape.region(false);
        ok &= alpha && binary;
        if(alpha && binary)for(int y=0;y<height;++y)for(int x=0;x<width;++x){
            bool inside=shape.contains(x+.5f-(logical.left-window.left),y+.5f-(logical.top-window.top));
            ok &= inside==(PtInRegion(binary,x,y)!=FALSE);
            if(pixels[size_t(y)*width+x]>>24)ok &= PtInRegion(alpha,x,y)!=FALSE;
        }
        if(alpha)DeleteObject(alpha);if(binary)DeleteObject(binary);
    }
    current.dockBackdrop=oldBacking;d=display;
    return ok;
}
bool cornerWindow()
{
    auto &d=monitors.back();auto display=d;
    d.dpi=120;d.monitor=d.work=d.sizingWork={-2000,-1000,-1200,-400};
    current.dockEdge="bottom";current.dockEdgeStyle="melt";
    auto backing=current.dockBackdrop;current.dockBackdrop="islands";
    Tile tile;tile.screen=monitors.size()-1;tile.w.type="tasks";tile.w.surface="dock";
    tile.rect={d.work.left,d.work.bottom-50,d.work.left+240,d.work.bottom};
    tileWindow(tile,false);
    bool ok=tile.hwnd && tile.cornerEnds==1 && tile.returnPixels>0;
    if(ok){
        RECT client{};GetClientRect(tile.hwnd,&client);
        ok &= heightOf(client)==heightOf(tile.rect)+tile.returnPixels;
        TaskButtonLayout tasks(tile,2);
        auto cell=tasks.cell(0),window=tileWindowBounds(tile);
        POINT centre{(cell.left+cell.right)/2,(cell.top+cell.bottom)/2};
        ok &= cell.top>=tile.returnPixels && tasks.hit(centre,2)==0;
        POINT hit{0,tile.returnPixels*2/3},miss{widthOf(client)/2,1};
        ClientToScreen(tile.hwnd,&hit);ClientToScreen(tile.hwnd,&miss);
        ok &= SendMessageW(tile.hwnd,WM_NCHITTEST,0,MAKELPARAM(hit.x,hit.y))!=HTTRANSPARENT;
        ok &= SendMessageW(tile.hwnd,WM_NCHITTEST,0,MAKELPARAM(miss.x,miss.y))==HTTRANSPARENT;
        // Use an off-monitor hidden window. Moving along its bar must return
        // the painted client to its logical depth, then restore the tail.
        moveTileWindow(tile,{tile.rect.left+30,tile.rect.top});GetClientRect(tile.hwnd,&client);
        ok &= !tile.cornerEnds && heightOf(client)==heightOf(tile.rect);
        moveTileWindow(tile,{tile.rect.left,tile.rect.top});GetClientRect(tile.hwnd,&client);
        ok &= tile.cornerEnds==1 && heightOf(client)==heightOf(window);
        d.autoHideEdges|=1u<<ABE_LEFT;
        positionTileWindow(tile,tile.rect,true,true);GetClientRect(tile.hwnd,&client);
        ok &= !tile.cornerEnds && heightOf(client)==heightOf(tile.rect);
    }
    current.dockBackdrop=backing;d=display;
    return ok;
}

bool meltControls(IWICImagingFactory *factory,unsigned dpi,const std::string &edge)
{
    if(!factory)return false;
    bool side=edge=="left" || edge=="right";
    current.topBarEdgeStyle=current.dockEdgeStyle="melt";
    current.dockEdge=edge=="top"?"bottom":edge;
    monitors.back().dpi=dpi;
    Widget config;config.surface=edge=="top"?"top":"dock";
    config.type="launcher";config.caption=L"Desktop Studio";config.appIconMode="symbol";
    config.hasTheme=true;config.theme.iconColor=0x00ff00;config.theme.text=0xff0000;
    config.theme.bg=config.theme.border=config.theme.accent=0x151515;config.finish="soft";
    auto draw=[&](int widthDip,int heightDip,int size,RECT &icon,RECT &label){
        int width=scaled(widthDip,dpi),height=scaled(heightDip,dpi);
        Tile tile;tile.w=config;tile.screen=monitors.size()-1;
        tile.rect={0,0,width,height};tile.w.appIconSize=size;
        std::vector<DWORD> pixels;
        if(!raster(factory,tile,dpi,width,height,pixels))return false;
        icon=label={width,height,0,0};
        for(int y=0;y<height;++y)for(int x=0;x<width;++x){
            unsigned c=pixels[size_t(y)*width+x];
            int red=(c>>16)&255,green=(c>>8)&255,blue=c&255;
            RECT *area=green-std::max(red,blue)>100?&icon:red-std::max(green,blue)>100?&label:nullptr;
            if(area){
                area->left=std::min(area->left,LONG(x));area->right=std::max(area->right,LONG(x+1));
                area->top=std::min(area->top,LONG(y));area->bottom=std::max(area->bottom,LONG(y+1));
            }
        }
        return true;
    };
    RECT small{},large{},label{};
    int w=side?54:72,h=side?72:44;
    if(!draw(w,h,12,small,label) || !draw(w,h,32,large,label) || !IsRectEmpty(&label))return false;
    if(widthOf(large)<scaled(24,dpi) || widthOf(large)<2*widthOf(small) ||
       std::abs(large.left+large.right-scaled(w,dpi))>scaled(2,dpi) ||
       std::abs(large.top+large.bottom-scaled(h,dpi))>scaled(2,dpi))return false;
    config.appIconMode="hidden";
    if(!draw(w,h,32,small,label) || IsRectEmpty(&label) || !IsRectEmpty(&small))return false;
    config.type="startMenu";
    if(!draw(48,36,16,small,label) || !IsRectEmpty(&label) || IsRectEmpty(&small))return false;
    return true;
}

Profile profile(const std::string &style, const std::string &edge)
{
    auto doc = json::parse(R"({"version":1,"widgets":[
        {"id":"top","type":"spacer","surface":"top","group":"center","monitorDevice":"B","width":120,"height":36},
        {"id":"start","type":"launcher","surface":"dock","group":"left","monitorDevice":"B","width":80,"height":32},
        {"id":"middle","type":"clock","surface":"dock","group":"center","monitorDevice":"B","width":95,"height":40},
        {"id":"end","type":"spacer","surface":"dock","group":"right","monitorDevice":"B","width":70,"height":28},
        {"id":"other","type":"cpu","surface":"desktop","monitorDevice":"A","x":20,"y":70,"width":160,"height":80}]})");
    if (!style.empty()) doc["topBarEdgeStyle"] = doc["dockEdgeStyle"] = style;
    if (!edge.empty()) doc["dockEdge"] = edge;
    return profileFrom(json::dump(doc));
}

bool placement(const std::string &style, const std::string &edge, unsigned dpi)
{
    const Display a{nullptr, {0,0,1280,720}, {0,0,1280,680}, 96, L"A", true};
    const Display b{nullptr, {-1920,-240,0,960}, {-1900,-212,-20,928}, dpi, L"B", false};
    auto layout = profile(style,edge);
    auto placed = arrange(layout,{a,b});
    if (placed.size() != 5) return false;
    bool nativeDock = edge == "left" || edge == "right";
    bool floating = style == "floating" || style.empty();
    int gap = floating ? scaled(6, dpi) : 0;
    RECT previous{};
    int dockCount = 0;
    for (const auto &entry : placed)
    {
        RECT r = entry.rect, clipped{};
        if (entry.w->id == "other")
        {
            if (entry.monitor != 0 || r.left != 20 || r.top != 70) return false;
            continue;
        }
        if (entry.monitor != 1 || !IntersectRect(&clipped, &r, &b.work) || !EqualRect(&clipped,&r)) return false;
        if (entry.w->surface == "top")
        {
            if (r.top != b.work.top + gap) return false;
            continue;
        }
        // Floating items thinner than the bar are centred across it; attached items touch the edge.
        const int band = barBandPixels(layout, 1, b, "dock");
        const int natural = barCrossPixels(layout, *entry.w, b, nativeDock);
        const int centre = floating && band > natural ? (band - natural) / 2 : 0;
        if ((edge == "left" && r.left != b.work.left + gap + centre) ||
            (edge == "right" && r.right != b.work.right - gap - centre) ||
            (!nativeDock && r.bottom != b.work.bottom - gap - centre)) return false;
        if (dockCount++ && (nativeDock ? previous.bottom >= r.top : previous.right >= r.left)) return false;
        previous = r;
    }
    return dockCount == 3;
}

// A floating dock with its own gap from the screen edge, a 56 DIP thickness and 32 DIP items:
// the items are 32 DIP, centred inside the 56 DIP band, which sits the gap above the edge.
bool barSpacing()
{
    const Display d{nullptr,{0,0,1200,800},{0,0,1200,800},144,L"S",true};
    auto doc=json::parse(R"({"version":1,"dockEdgeGap":20,"dockItemHeight":32,"dockThickness":56,"widgets":[
        {"id":"a","type":"spacer","surface":"dock","group":"left","width":80,"height":56},
        {"id":"b","type":"spacer","surface":"dock","group":"right","width":80,"height":40}]})");
    auto layout=profileFrom(json::dump(doc));
    auto placed=arrange(layout,{d});
    if(placed.size()!=2)return false;
    const int item=scaled(32,144),band=scaled(56,144),gap=scaled(20,144);
    for(const auto &entry:placed)
        if(heightOf(entry.rect)!=item || entry.rect.bottom!=d.work.bottom-gap-(band-item)/2)return false;
    if(edgeBandSize(layout,0,d,"dock")!=band+scaled(40,144))return false;
    // A bar's own corner radius applies to everything on it; Auto follows the widget style.
    auto rounded=profileFrom(R"({"version":1,"dockRadius":4,"theme":{"radius":22},"widgets":[
        {"id":"d","type":"spacer","surface":"dock","width":80,"height":40},
        {"id":"t","type":"spacer","surface":"top","width":80,"height":40}]})");
    Widget back;back.surface="dock";back.type="spacer";
    if(barRadius(rounded,rounded.widgets[0])!=4 || barRadius(rounded,rounded.widgets[1])!=22 ||
       barRadius(rounded,back,true)!=4 || surfaceRadius(rounded,"top")!=22)return false;
    rounded.systemCornerRadius=0;
    if(barRadius(rounded,rounded.widgets[0])!=0)return false;
    for(const char *bad:{R"("dockEdgeGap":-1)",R"("dockEdgeGap":65)",R"("dockItemHeight":8)",R"("topBarItemHeight":12.5)",R"("dockRadius":65)"}){
        try{profileFrom(std::string(R"({"version":1,)")+bad+R"(,"widgets":[]})");return false;}
        catch(const std::runtime_error &){}
    }
    return true;
}

bool reservedPlacement()
{
    const Display a{nullptr, {0,0,1280,720}, {0,0,1280,680}, 96, L"A", true};
    const Display b{nullptr, {-1920,-240,0,960}, {-1920,-186,-144,926}, 144, L"B", false};
    RECT upper{-1920,-240,0,-186}, right{-144,-186,0,926};
    auto layout = profile("melt","right");
    auto placed = arrange(layout,{a,b},{{{1,"top"},upper},{{1,"dock"},right}});
    if (placed.size() != 5) return false;
    for (const auto &entry : placed)
    {
        if (entry.w->surface == "top" && entry.rect.top != upper.top) return false;
        if (entry.w->surface == "dock" && (entry.rect.right != right.right || entry.rect.top <= upper.bottom)) return false;
    }
    return true;
}

bool shellReveal(const std::string &edge)
{
    const bool lateral=edge=="left" || edge=="right";
    const UINT side=edge=="top"?ABE_TOP:edge=="bottom"?ABE_BOTTOM:edge=="left"?ABE_LEFT:ABE_RIGHT;
    const char *surface=edge=="top"?"top":"dock";
    Profile p=profileFrom(R"({"version":1,"widgets":[
        {"id":"first","type":"spacer","surface":"dock","monitor":0,"width":100,"height":34},
        {"id":"second","type":"spacer","surface":"dock","monitor":1,"width":100,"height":34}]})");
    p.dockEdge=edge=="top"?"bottom":edge;
    for(auto &w:p.widgets)w.surface=surface;
    auto outerGap=[&](RECT screen,RECT band){
        switch(side){
        case ABE_LEFT:return band.left-screen.left;
        case ABE_TOP:return band.top-screen.top;
        case ABE_RIGHT:return screen.right-band.right;
        default:return screen.bottom-band.bottom;
        }
    };
    for(const std::string style:{"floating","flush","melt"})for(unsigned dpi:{96u,120u,144u,192u})
    for(int existing:{0,1,2,3,40}){
        p.dockEdgeStyle=p.topBarEdgeStyle=style;
        bool attached=style!="floating";
        Display a{nullptr,{0,0,1600,1000},{0,0,1600,1000},96,L"A",true};
        Display b{nullptr,{-1920,-200,0,880},{-1920,-200,0,880},dpi,L"B",false,1u<<side};
        if(side==ABE_LEFT)b.work.left+=existing;
        if(side==ABE_TOP)b.work.top+=existing;
        if(side==ABE_RIGHT)b.work.right-=existing;
        if(side==ABE_BOTTOM)b.work.bottom-=existing;
        b.sizingWork=b.work;
        const int padding=attached?0:scaled(6,dpi);
        const int expectedGap=attached&&existing<=2?0:existing;
        const int depth=scaled(lateral?100:34,dpi);
        const int authored=edgeBandSize(p,1,b,surface);
        if(authored!=depth+(attached?0:scaled(12,dpi)))return false;
        APPBARDATA band{sizeof(band)};
        band.rc=b.work;
        band.uEdge=side;
        setQueriedBandDepth(band,p,b,surface,authored);
        // Explorer and Studio together reserve precisely through the inner edge.
        LONG reservedDepth=lateral?widthOf(band.rc):heightOf(band.rc);
        if(reservedDepth+existing!=authored+expectedGap)return false;
        for(bool reserve:{false,true})for(const std::string backdrop:{"islands","continuous"}){
            p.dockBackdrop=backdrop;
            ReservedEdges bands;
            if(reserve)bands[{1,surface}]=band.rc;
            auto placed=arrange(p,{a,b},bands);
            if(placed.size()!=2)return false;
            const RECT r=placed.back().rect;
            if(outerGap(b.monitor,r)!=expectedGap+padding || (lateral?widthOf(r):heightOf(r))!=depth ||
                outerGap(a.monitor,placed.front().rect)!=(attached?0:6))return false;
            if(reserve && (side==ABE_LEFT?r.right>band.rc.right:side==ABE_TOP?r.bottom>band.rc.bottom:
                side==ABE_RIGHT?r.left<band.rc.left:r.top<band.rc.top))return false;
            if(edge!="top" && backdrop=="continuous"){
                RECT backing=continuousBand(p,1,b,bands,placed);
                if(outerGap(b.monitor,backing)!=expectedGap+padding)return false;
            }
            // The same work-area inset belongs to another appbar when auto-hide is off.
            auto other=b;other.autoHideEdges=0;
            if(outerGap(other.monitor,arrange(p,{a,other}).back().rect)!=existing+padding)return false;
        }
    }
    return true;
}

// A per-widget icon color may change glyph pixels only. Read a real profile and draw
// separate targets so a cached brush cannot make the two sampled surfaces identical.
bool scopedIconColor(IWICImagingFactory *factory)
{
    auto doc=json::parse(R"({"version":1,"widgets":[{"id":"sample","type":"launcher","surface":"top","label":"Launch","theme":{"font":"Segoe UI","accent":"#909090"}}]})");
    current.topBarEdgeStyle="floating";
    auto render=[&](std::vector<DWORD> &pixels) {
        Tile tile;
        tile.screen=int(monitors.size()-1);
        tile.w=profileFrom(json::dump(doc)).widgets.front();
        tile.rect={0,0,180,36};
        return raster(factory,tile,96,180,36,pixels);
    };
    std::vector<DWORD> before,after;
    if (!render(before)) return false;
    doc["widgets"].array[0]["theme"]["iconColor"]="#FF2828";
    if (!render(after)) return false;
    int changed=0;
    for (int y=0;y<36;++y) for (int x=0;x<180;++x)
    {
        size_t pos=y*180+x;
        if (before[pos]==after[pos]) continue;
        if (x<9 || x>28 || y<8 || y>27) return false;
        ++changed;
    }
    if (changed<10) return false;
    doc["widgets"].array[0]["type"]="spacer";
    if (!render(after)) return false;
    doc["widgets"].array[0]["theme"].object.erase("iconColor");
    if (!render(before) || before!=after) return false;
    doc["widgets"].array[0]["type"]="launcher";
    bool originalContrast=contrast;
    contrast=true;
    bool ok=render(before);
    doc["widgets"].array[0]["theme"]["iconColor"]="#FF2828";
    ok=ok && render(after) && before==after;
    contrast=originalContrast;
    return ok;
}

bool reloadAndReorder(const std::wstring &dir)
{
    const auto originalFile = layoutFile;
    const auto originalBytes = lastProfile;
    auto originalTheme = configuredTheme;
    layoutFile = join(dir,L"edge-reload-fixture.json");
    auto doc = json::parse(R"({"version":1,"dockEdge":"left","dockEdgeStyle":"melt","widgets":[
        {"id":"upper","type":"spacer","surface":"dock","group":"center","width":100,"height":36},
        {"id":"lower","type":"spacer","surface":"dock","group":"center","width":100,"height":36}]})");
    auto run = [&]() {
        if (!writeAtomic(layoutFile,json::dump(doc)) || !reload() || tiles.size() != 2) return false;
        auto display = monitors[tiles[0]->screen];
        if (tiles[0]->rect.left != attachedPaintArea(current,display,"dock",display.work).left) return false;
        doc["dockEdge"] = "right";
        doc["dockEdgeStyle"] = "flush";
        if (!writeAtomic(layoutFile,json::dump(doc)) || !reload() || tiles.size() != 2) return false;
        auto &moving = *tiles[0];
        auto r = moving.rect, peer = tiles[1]->rect;
        display = monitors[moving.screen];
        if (!moving.hwnd || r.right != attachedPaintArea(current,display,"dock",display.work).right || r.bottom >= peer.top ||
            IsWindowVisible(moving.hwnd) || !SetWindowPos(moving.hwnd,nullptr,r.left,r.top,0,0,
                SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE)) return false;
        const auto window = moving.hwnd;
        auto send = [&](UINT msg,POINT point) {
            ScreenToClient(window,&point);
            SendMessageW(window,msg,msg == WM_LBUTTONUP ? 0 : MK_LBUTTON,MAKELPARAM(point.x,point.y));
        };
        // X is before the peer's horizontal midpoint, Y is after its vertical midpoint.
        POINT to{peer.left+widthOf(peer)/3,peer.bottom-3};
        send(WM_LBUTTONDOWN,{r.left+widthOf(r)/3,r.top+heightOf(r)/3});
        send(WM_MOUSEMOVE,to);
        send(WM_LBUTTONUP,to);
        if (!reload() || tiles.size() != 2) return false;
        return tiles[0]->w.id == "lower" && tiles[1]->w.id == "upper" &&
               tiles[1]->w.surface == "dock" && tiles[1]->w.group == "center" &&
               current.dockEdge == "right" && current.dockEdgeStyle == "flush";
    };
    bool ok = run();
    MSG msg{};
    while (PeekMessageW(&msg,control,Changed,Changed,PM_REMOVE)) {}
    DeleteFileW(layoutFile.c_str());
    layoutFile = originalFile;
    lastProfile = originalBytes;
    configuredTheme = originalTheme;
    return ok;
}
}

#include "shell_edge_hit_check.hpp"
// Compare the OS hit response and per-item hover pixels to the bar that was
// actually rasterized, including a negative screen origin and an interior seam.
inline bool checkBarHoverCoverage(IWICImagingFactory *factory)
{
    const auto screen=monitors.size()-1;
    auto saved=current;
    current=Profile{};
    current.dockBackdrop=current.topBarBackdrop="continuous";current.theme.radius=22;
    bool result=true;
    for(unsigned dpi:{96u,120u,144u})for(std::string edge:{"top","bottom","left","right"})
    for(std::string style:{"floating","flush","melt"}){
        auto &display=monitors[screen];display.dpi=dpi;
        current.dockEdge=edge=="top"?"bottom":edge;
        current.topBarEdgeStyle=current.dockEdgeStyle=style;
        const std::string surface=edge=="top"?"top":"dock";
        const bool side=edge=="left" || edge=="right";
        const int width=scaled(side?38:108,dpi),height=scaled(side?108:38,dpi);
        const int sw=side?width:width/2,sh=side?height/2:height;
        auto key=std::make_pair(screen,surface);
        auto &back=dockBackings[key];back=std::make_unique<Tile>();
        back->screen=screen;back->dockBacking=true;back->w.surface=surface;back->w.type="spacer";
        back->rect={-350,-160,-350+width,-160+height};
        Tile item;item.screen=screen;item.w=back->w;item.glow=1;
        item.rect={-350,-160,-350+sw,-160+sh};
        tileWindow(item,false);
        std::vector<DWORD> face,hovered;
        bool drawn=item.hwnd && EdgeChecks::raster(factory,*back,dpi,width,height,face) &&
                   EdgeChecks::raster(factory,item,dpi,sw,sh,hovered);
        if(drawn){
            const int inset=scaled(4,dpi);
            HRGN osRegion=CreateRectRgn(0,0,0,0);
            bool hasRegion=GetWindowRgn(item.hwnd,osRegion)!=ERROR;
            for(int y:{0,sh/2,sh-1})for(int x:{0,sw/2,sw-1}){
                POINT at{x,y};
                bool inside=tileContainsClient(item,at);
                ClientToScreen(item.hwnd,&at);
                bool receives=SendMessageW(item.hwnd,WM_NCHITTEST,0,MAKELPARAM(at.x,at.y))!=HTTRANSPARENT;
                result &= receives==inside && (!hasRegion || bool(PtInRegion(osRegion,x,y))==inside);
            }
            DeleteObject(osRegion);
            for(int y=0;y<sh;++y)for(int x=0;x<sw;++x){
                const int alpha=face[y*width+x]>>24,selected=hovered[y*sw+x]>>24;
                bool hit=tileContainsClient(item,{x,y});
                if(alpha==0 && (hit || selected>1))result=false;
                if(alpha==255 && !hit)result=false;
                // Include the flat join to the neighboring item. Its last pixel
                // should still highlight even at the top of a rounded bar.
                if(x>=inset && y>=inset && x+inset<width && y+inset<height &&
                   (face[(y-inset)*width+x-inset]>>24)==255 && (face[(y-inset)*width+x+inset]>>24)==255 &&
                   (face[(y+inset)*width+x-inset]>>24)==255 && (face[(y+inset)*width+x+inset]>>24)==255 &&
                   !selected)result=false;
            }
        }else result=false;
        dockBackings.erase(key);
    }
    current=saved;
    return result;
}
inline bool checkIslandInputRegion()
{
    auto saved=current;
    current=Profile{};current.theme.radius=21;
    const auto screen=monitors.size()-1;
    bool ok=true;
    for(unsigned dpi:{96u,120u,144u})for(std::string edge:{"top","bottom","left","right"})
    for(std::string style:{"floating","flush","melt"}){
        monitors[screen].dpi=dpi;current.dockEdge=edge=="top"?"bottom":edge;
        current.topBarEdgeStyle=current.dockEdgeStyle=style;
        Tile item;item.screen=screen;item.w.type="launcher";item.w.surface=edge=="top"?"top":"dock";
        const bool side=edge=="left" || edge=="right";
        int w=scaled(side?42:111,dpi),h=scaled(side?111:42,dpi);
        item.rect={-410,-300,-410+w,-300+h};
        tileWindow(item,false);
        auto mask=CreateRectRgn(0,0,0,0);
        bool installed=mask && item.hwnd && GetWindowRgn(item.hwnd,mask)!=ERROR;
        ok &= installed;
        if(installed){
            // In particular, this visits pixels immediately beyond an antialiased
            // corner that used to be included by the two-pixel paint allowance.
            for(int y=0;y<h;++y)for(int x=0;x<w;++x)
                if(bool(PtInRegion(mask,x,y))!=tileContainsClient(item,{x,y}))ok=false;
        }
        if(mask)DeleteObject(mask);
    }
    current=saved;
    return ok;
}
template <class Report> void checkEdgeStyleCoverage(const std::wstring &dir, Report add)
{
    auto saved = current;
    auto oldContrast = contrast;
    contrast = false;
    monitors.push_back({nullptr,{0,0,1200,800},{0,0,1200,800},96,L"QA",false});
    add("attachedHotEdgeExcludedFromHWNDs",checkShellEdgeInput());
    IWICImagingFactory *factory = nullptr;
    CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, __uuidof(IWICImagingFactory),
                     reinterpret_cast<void **>(&factory));
    add("sharedHoverAndHitFollowPaintOnAllEdges",checkBarHoverCoverage(factory));
    add("independentWindowsPassExteriorRimToOtherProcesses",checkIslandInputRegion());
    for (unsigned dpi : {96u, 120u, 144u, 192u})
    {
        bool rendered = true, placed = true;
        for (std::string edge : {"top", "bottom", "left", "right"})
        {
            for (std::string style : {"floating", "flush", "melt"})
            {
                bool check = EdgeChecks::shape(factory, dir, edge, style, dpi);
                rendered &= check;
                if (!check) add(("edgeRaster_" + style + "_" + edge + "_" + std::to_string(dpi)).c_str(), false);
                if (edge != "top") placed &= EdgeChecks::placement(style, edge, dpi);
            }
            add(("meltControlIcon_"+edge+"_"+std::to_string(dpi)).c_str(),EdgeChecks::meltControls(factory,dpi,edge));
            add(("meltCornerRasterAndRegion_"+edge+"_"+std::to_string(dpi)).c_str(),EdgeChecks::cornerReturns(factory,dpi,edge));
        }
        add(("edgeShapeAndInput_" + std::to_string(dpi)).c_str(), rendered);
        add(("splitDockAndMonitor_" + std::to_string(dpi)).c_str(), placed);
    }
    add("scopedWidgetIconColor",EdgeChecks::scopedIconColor(factory));
    add("meltCornerWindowAndHitAnchors",EdgeChecks::cornerWindow());
    add("existingEdgeLayout", EdgeChecks::placement("","",96) && EdgeChecks::placement("","",144));
    add("reservedCornerClearance", EdgeChecks::reservedPlacement());
    add("barGapItemSizeAndCentering", EdgeChecks::barSpacing());
    add("shellRevealLeft", EdgeChecks::shellReveal("left"));
    add("shellRevealBottom", EdgeChecks::shellReveal("bottom"));
    add("shellRevealTop", EdgeChecks::shellReveal("top"));
    add("shellRevealRight", EdgeChecks::shellReveal("right"));
    release(factory);
    monitors.pop_back();
    add("sideDockReloadAndReorder", EdgeChecks::reloadAndReorder(dir));
    current = std::move(saved);
    reflow(false);
    contrast = oldContrast;
}
