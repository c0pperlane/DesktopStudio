#pragma once

inline float cardContentPadding(float width,float height)
{
    return height<=46?std::min({12.f,height*.3125f,width*.16f})
                     :std::min({std::clamp(width*.06f,9.f,21.f),width*.13f,height*.17f});
}

inline float roundedCardInset(float border,float innerRadius)
{
    return border+innerRadius*(1.f-1.f/std::sqrt(2.f));
}

// These boxes are used for both rendering and measuring a complete group of readouts.
namespace ReadoutRows
{
constexpr float header=23, nameHeight=17, memoryHeight=16, gpuGap=5;
constexpr float systemBlock=55, systemGap=5, lineHeight=16, lineGap=1;
inline float gpuHeight(bool memory){return nameHeight+(memory?memoryHeight:0);}
inline float gpuTop(float pad,int index,bool memory){return pad+header+index*(gpuHeight(memory)+gpuGap);}
inline float systemTop(float pad,int index){return pad+header+systemBlock+systemGap+index*(lineHeight+lineGap);}
inline bool fits(float bottom,float height,float pad){return bottom+pad<=height+.0001f;}
inline bool gpuFits(float height,float pad,int index,bool memory)
{
    return fits(gpuTop(pad,index,memory)+gpuHeight(memory),height,pad);
}
inline bool systemFits(float height,float pad,int lines)
{
    return fits(lines?systemTop(pad,lines-1)+lineHeight:pad+header+systemBlock,height,pad);
}
}

struct ResizeCardBody {float w,h,pad;bool compact;};

// Lay out the optional per-core cells below the last complete System readout.
struct SystemCoreStrip
{
    int columns=0,rows=0;
    float heading=0,top=0,cell=0,bottom=0;
    static constexpr float gap=3;
    SystemCoreStrip(float width,float pad,int adapters,int count)
    {
        if(width<158 || count<1)return;
        float available=width-2*pad;
        columns=std::clamp(int((available+gap)/17),1,count);
        rows=(count+columns-1)/columns;
        cell=std::min(18.f,(available-(columns-1)*gap)/columns);
        heading=ReadoutRows::systemTop(pad,adapters+2)+5;
        top=heading+18;
        bottom=top+rows*(cell+gap)-gap;
    }
    bool fits(float height,float pad) const{return columns && ReadoutRows::fits(bottom,height,pad);}
};
inline int systemCoreCount(const Widget &widget)
{
    if(widget.systemCores=="off")return 0;
    if(sensors.coreMap.empty())sensors.topology();
    if(widget.systemCores=="physical")return int(sensors.coreMap.size());
    int count=0;
    for(const auto &physical:sensors.coreMap)count+=int(physical.size());
    return count;
}
inline const std::vector<double> &systemCoreValues(const Widget &widget)
{
    return widget.systemCores=="logical"?sensors.threads:sensors.cores;
}

inline ResizeCardBody measuredCardBody(const Profile &p,const Widget &w,float bw,float bh,unsigned dpi)
{
    const float scale=dpi/96.f;
    const auto &theme=w.hasTheme && !contrast?w.theme:p.theme;
    const float radius=edgeWidget(w)?float(barRadius(p,w)):p.systemCornerRadius>=0?float(p.systemCornerRadius):float(theme.radius);
    const bool melt=meltItem(p,w);
    if(melt){
        bool side=verticalDock(p,w.surface);
        float shoulder=meltShoulder(side?bh:bw,side?bw:bh,radius);
        if(side)bh-=2*shoulder;else bw-=2*shoulder;
    }
    float pad=cardContentPadding(bw,bh);
    if(!edgeWidget(w) && bh>46){
        bool inherited=w.finish!="tonal" && w.finish!="glass" && w.finish!="soft" && w.finish!="outline";
        const bool outline=contrast || (inherited?theme.finish:w.finish)=="outline";
        const float border=std::max(1.f,std::round((outline?2.f:1.5f)*scale))/scale;
        const float innerRadius=std::min({radius,bw/2,bh/2})-border;
        if(innerRadius>0)pad=std::max(pad,roundedCardInset(border,innerRadius));
    }
    return {bw,bh,pad,bh<=46 || (edgeWidget(w) && w.fitHeight) || (melt && meltCompact(w,bw,bh))};
}

inline ResizeCardBody resizeCardBody(const Profile &p,const Widget &w,int width,int height,unsigned dpi)
{
    return measuredCardBody(p,w,scaled(width,dpi)*96.f/dpi,scaled(height,dpi)*96.f/dpi,dpi);
}

inline int systemLineCapacity(ResizeCardBody body)
{
    if(body.compact || body.w<158 || body.h<91)return 0;
    float room=body.h-body.pad-ReadoutRows::systemTop(body.pad,0)+ReadoutRows::lineGap;
    return std::max(0,int(std::floor((room+.0001f)/(ReadoutRows::lineHeight+ReadoutRows::lineGap))));
}

enum ReadoutDemand {AdapterLoads=1,AdapterMemory=2,DiskRate=4,NetworkRate=8,CpuHistory=16,AlbumArt=32};
inline unsigned readoutDemand(const Widget &w,ResizeCardBody body,int gpuCount)
{
    unsigned demand=0;
    if(w.type=="gpu" && w.gpuShowMemory && !body.compact && ReadoutRows::gpuFits(body.h,body.pad,0,true))
        demand|=AdapterMemory;
    if(w.type=="system"){
        int lines=systemLineCapacity(body);
        if(lines>0)demand|=AdapterLoads;
        if(lines>gpuCount)demand|=DiskRate;
        if(lines>gpuCount+1)demand|=NetworkRate;
    }
    if(w.type=="cpu" && w.cpuChart=="history" && !body.compact && body.h>100)demand|=CpuHistory;
    if(w.type=="nowPlaying" && w.mediaArtwork && !body.compact && body.w>=188 && body.h>=80 &&
       ReadoutRows::fits(body.pad+24+29,body.h,body.pad))demand|=AlbumArt;
    return demand;
}
inline std::set<std::string> readoutSensors(const Widget &w,unsigned demand)
{
    auto kinds=neededSensors(widgetKinds(w));
    if(demand&AdapterLoads)kinds.insert("gpu");
    if(demand&AdapterMemory)kinds.insert("vram");
    if(demand&DiskRate)kinds.insert("disk");
    if(demand&NetworkRate)kinds.insert("network");
    return kinds;
}
inline std::set<std::string> readoutSensors(const Widget &w,ResizeCardBody body,int gpuCount)
{
    return readoutSensors(w,readoutDemand(w,body,gpuCount));
}

inline std::vector<int> contentHeightStops(const Profile &p,const Widget &w,int width,unsigned dpi,int gpuCount)
{
    std::vector<int> stops;
    if(width<=0 || !dpi || (edgeWidget(w) && w.fitHeight))return stops;
    const auto &kind=w.type;
    if(kind!="gpu" && kind!="system" && kind!="nowPlaying" && kind!="clock" && kind!="lyrics" &&
       kind!="cpu" && !(kind=="activeWindow" && w.activeText=="both") &&
       !(kind=="network" && w.networkValue=="both"))return stops;
    stops.push_back(36);
    auto addFirstFit=[&](auto fits) {
        // Integer layout DIPs are rounded to whole monitor pixels before Direct2D sees the card.
        // Search that same grid, including the width/height dependent padding and Melt shoulders.
        auto accepts=[&](int h){auto b=resizeCardBody(p,w,width,h,dpi);return !b.compact && fits(b);};
        int low=47,high=4320;
        if(!accepts(high))return;
        while(low<high){
            int mid=low+(high-low)/2;
            if(accepts(mid))high=mid;else low=mid+1;
        }
        stops.push_back(low);
    };
    auto atHeight=[&](float minimum){addFirstFit([&](ResizeCardBody b){return b.h>=minimum;});};
    if(kind=="gpu"){
        for(int n=0;n<gpuCount;++n)
            addFirstFit([&](ResizeCardBody b){return ReadoutRows::gpuFits(b.h,b.pad,n,w.gpuShowMemory);});
    }else if(kind=="system"){
        for(int lines=0;lines<=gpuCount+2;++lines)
            addFirstFit([&](ResizeCardBody b){return b.w>=158 && b.h>=91 && ReadoutRows::systemFits(b.h,b.pad,lines);});
        int count=systemCoreCount(w);
        if(count)addFirstFit([&](ResizeCardBody b){return SystemCoreStrip(b.w,b.pad,gpuCount,count).fits(b.h,b.pad);});
    }else if(kind=="cpu"){
        atHeight(84);
        if(w.cpuChart!="none")atHeight(86);
        if(w.cpuChart=="history")addFirstFit([](ResizeCardBody b){return b.h>100;});
    }else if(kind=="lyrics")atHeight(118);
    else if(kind=="activeWindow" || kind=="network")atHeight(84);
    else if(kind=="nowPlaying"){
        if(w.mediaArtwork){
            for(bool full:{false,true})addFirstFit([&](ResizeCardBody b){
                const float side=std::min(76.f,b.w*.29f);
                return b.w>=188 && b.h>=80 && side>=29 && ReadoutRows::fits(b.pad+24+(full?side:29.f),b.h,b.pad);
            });
        }else addFirstFit([](ResizeCardBody b){return b.w>=188 && b.h>=80;});
    }else if(kind=="clock" && w.style!="analog" && w.style!="minimal"){
        addFirstFit([](ResizeCardBody b){return b.w>=260 && b.h>=94;});
        if(edgeWidget(w) || w.clockShowDate)atHeight(100);
    }
    std::sort(stops.begin(),stops.end());
    stops.erase(std::unique(stops.begin(),stops.end()),stops.end());
    return stops;
}
