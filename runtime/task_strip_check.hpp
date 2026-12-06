#pragma once

bool taskLabelPixels(IWICImagingFactory *wic,unsigned dpi,int count,int widthDip,int rows)
{
    auto doc=BarSizeChecks::profile("fixed",rows==1?"fixed":"content","bottom").doc;
    auto &widget=doc["widgets"].array[0];
    widget["taskButtonStyle"]="label";
    tasks=BarSizeChecks::apps(count,monitors[0].handle);lastApp=control;
    int width=scaled(widthDip,dpi),height=scaled(36*rows,dpi);
    // Ink bounds are measured independently of the text layout and of the indicator.
    for(std::string alignment:{"default","left","right","center"}){
        if(alignment!="default")widget["taskLabelAlignment"]=alignment;
        current=profileFrom(json::dump(doc));current.theme.text=current.theme.muted=0x00ff00;
        Tile tile;tile.screen=0;tile.w=current.widgets[0];tile.rect={0,0,width,height};
        std::vector<DWORD> pixels;
        if(!EdgeChecks::raster(wic,tile,dpi,width,height,pixels))return false;
        auto grid=taskGrid(std::max(1,count),width*96.f/dpi,height*96.f/dpi,rows!=1,&tile.w);
        for(int i=0;i<grid.shown;++i){
            RECT cell=grid.cell(i,width*96.f/dpi,dpi/96.f);
            LONG first=cell.right,last=cell.left-1;
            for(LONG y=cell.top;y<cell.bottom;++y)for(LONG x=cell.left;x<cell.right;++x){
                DWORD color=pixels[size_t(y)*width+x];
                if(int((color>>8)&255)>96+int((color>>16)&255)){
                    first=std::min(first,x);last=std::max(last,x);
                }
            }
            if(last<first)return false;
            int imbalance=(first-cell.left)-(cell.right-1-last);
            if(alignment=="left"){if(imbalance>=-scaled(4,dpi))return false;}
            else if(alignment=="right"){if(imbalance<=scaled(4,dpi))return false;}
            else if(std::abs(imbalance)>scaled(3,dpi))return false;
        }
    }
    return true;
}

template<class Report> void checkTaskStrip(const std::wstring &dir,Report add)
{
    const auto previous=current;const auto previousTasks=tasks;const auto previousApp=lastApp;
    bool oldContrast=contrast;contrast=false;
    IWICImagingFactory *wic=nullptr;
    CoCreateInstance(CLSID_WICImagingFactory,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&wic));
    bool raster=wic!=nullptr,shapes=raster,hits=true,proof=raster;
    for(unsigned dpi:{96u,120u,144u,192u}){
        add(("taskLabelAlignmentPixels_"+std::to_string(dpi)).c_str(),taskLabelPixels(wic,dpi,3,313,1) &&
            taskLabelPixels(wic,dpi,4,209,2) && taskLabelPixels(wic,dpi,4,191,1) &&
            taskLabelPixels(wic,dpi,0,137,1));
        auto px=[&](int dip){return scaled(dip,dpi);};
        for(std::string side:{"floating","top","bottom","left","right","melt","shared"}){
            bool top=side=="top";
            current=BarSizeChecks::profile("fixed","content",top?"top":side=="left"||side=="right"?side:"bottom");
            current.dockEdgeStyle=side=="floating"?"floating":side=="melt"?"melt":"flush";
            current.dockBackdrop=side=="shared"?"continuous":"islands";
            Tile tile;tile.screen=0;tile.w=current.widgets[0];tile.w.taskButtonStyle="label";
            current.theme.radius=22;current.theme.bg=0x101010;current.theme.accent=0xeeeeee;
            tasks=BarSizeChecks::apps(1,monitors[0].handle);lastApp=control;
            int width=px(96),height=px(36);tile.rect={0,0,width,height};
            std::vector<DWORD> pixels;
            if(!wic || !EdgeChecks::raster(wic,tile,dpi,width,height,pixels)){raster=shapes=false;continue;}
            const int mx=width/2,gap=px(4),markEnd=height-gap-px(2);
            auto rgbAt=[&](int x,int y){return pixels[size_t(y)*width+x]&0xffffff;};
            unsigned highlight=blend(current.theme.bg,current.theme.accent,.13f);
            raster &= rgbAt(mx,gap)==highlight && rgbAt(mx,gap-1)!=highlight &&
                      rgbAt(mx,markEnd-1)==current.theme.accent && rgbAt(mx,markEnd)==highlight &&
                      rgbAt(mx,height-gap-1)==highlight && rgbAt(mx,height-gap)!=highlight;
            const auto &shape=tile.taskHighlight.previous;
            const auto &corner=shape.corners;
            bool square[]={side=="top"||side=="left",side=="top"||side=="right",
                           side=="bottom"||side=="melt"||side=="right",side=="bottom"||side=="melt"||side=="left"};
            float expected=(side=="floating"||side=="left"||side=="right")?14.f:18.f;
            for(int k=0;k<4;++k){
                shapes &= std::abs(corner[k]-(side=="shared"?6.f:square[k]?0.f:expected))<.001f;
                bool left=k==0||k==3,upper=k<2;
                D2D1_POINT_2F nearCorner{left?shape.box.left+.5f:shape.box.right-.5f,
                                         upper?shape.box.top+.5f:shape.box.bottom-.5f};
                BOOL inside=FALSE;
                shapes &= tile.taskHighlight.path &&
                          SUCCEEDED(tile.taskHighlight.path->FillContainsPoint(nearCorner,nullptr,&inside)) &&
                          bool(inside)==(side!="shared" && square[k]);
            }
            if(side=="shared")raster &= pixels[mx]==0 && pixels.back()==0;
        }
        // A fractional origin models a Melt shoulder. Compare every pixel, including
        // odd widths and half-pixel row/column boundaries, to the snapped anchor rectangles.
        for(int count:{3,4,5}){
            TaskGrid grid{2,2,std::min(4,count),.4f,36};
            float scale=dpi/96.f,start=.5f,w=203;
            for(int y=0;y<=px(74);++y)for(int x=0;x<=px(205);++x){
                int expect=-2;
                for(int i=0;i<grid.shown;++i){
                    auto cell=grid.cell(i,w,scale,start,start);
                    if(PtInRect(&cell,{x,y}))expect=(i==grid.shown-1 && count>grid.shown)?-1:i;
                }
                hits &= grid.hit({x,y},count,w,scale,start,start)==expect;
            }
        }
        if(dpi==120 && wic)for(int sample=0;sample<3;++sample){
            current=BarSizeChecks::profile("content","content","bottom");
            tasks=BarSizeChecks::apps(sample==0?1:4,monitors[0].handle);lastApp=control;
            Tile tile;tile.screen=0;tile.w=current.widgets[0];tile.w.taskButtonStyle="label";
            int width=px(sample==0?96:sample==1?384:204),height=px(sample==2?72:36);
            tile.rect={0,0,width,height};
            std::vector<DWORD> pixels;
            std::wstring name=sample==0?L"one":sample==1?L"four":L"wrap";
            proof &= EdgeChecks::raster(wic,tile,dpi,width,height,pixels) &&
                     EdgeChecks::writeSample(join(dir,L"task-strip-120-"+name+L".bmp"),pixels,width,height);
        }
    }
    release(wic);current=previous;tasks=previousTasks;lastApp=previousApp;contrast=oldContrast;
    add("taskStripPhysicalInsetsAndMarkerClearance",raster);
    add("taskStripConcentricAndAttachedCorners",shapes);
    add("taskStripHitMatchesPixelAnchors",hits);
    add("taskStripFractionalDpiExamples",proof);
}
