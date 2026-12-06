#pragma once
#include "content_resize.hpp"

struct CoreGridMetrics
{
    int columns=0,rows=0;
    float width=0,height=0,gap=0;
    bool labelsFit(const std::string &mode) const
    {
        return mode=="none" || (width>(mode=="usage"?24:19) && height>15);
    }
};

// "Show label" on a desktop readout card: off hides its caption row (glyph, name and, for the
// processor grid, the total) and the reading moves up into that space. Bars keep their own meaning.
inline bool cardCaptionShown(const Widget &w)
{
    if(w.showLabel || edgeWidget(w))return true;
    const auto &t=w.type;
    return t!="cores" && t!="cpu" && t!="memory" && t!="network" && t!="storage" && t!="battery";
}

// Height of the caption row ("Logical processors" and the total) above the cells.
constexpr float CoreGridCaption=25;

// Width and height are the cell pitch: each cell is pitch-gap wide, so the last column and row end
// exactly at the inner edge and the trailing inset matches the leading one.
inline CoreGridMetrics coreGridMetrics(ResizeCardBody body,int count,bool caption=true)
{
    const float innerW=body.w-2*body.pad,innerH=body.h-2*body.pad-(caption?CoreGridCaption:0);
    if(body.compact || count<=0 || innerW<5 || innerH<5)return {};
    int cols=std::clamp(int(std::ceil(std::sqrt(count*innerW/innerH))),1,count);
    for(int factor=cols;factor>=std::max(1,cols/2);--factor){
        if(count%factor==0 && innerH/(count/factor)>=13){cols=factor;break;}
    }
    int rows=(count+cols-1)/cols;
    const float gap=std::min(4.f,std::min(innerW/cols,innerH/rows)*.15f);
    return {cols,rows,(innerW+gap)/cols,(innerH+gap)/rows,gap};
}

// Find a sign change between adjacent persisted DIPs in the same grid layout.
// When the exact square is between two values, choose the closer rendering.
inline void snapCoreGrid(const Profile &profile,const Widget &widget,unsigned dpi,int count,
                         bool horizontal,bool vertical,int &width,int &height,int maxWidth,int maxHeight)
{
    if(count<1)return;
    const int rawW=width,rawH=height,tolerance=6;
    int bestDistance=tolerance+1;
    float bestError=INFINITY;
    for(bool x:{false,true}){
        if(x?!horizontal:!vertical)continue;
        const int raw=x?rawW:rawH,limit=x?maxWidth:maxHeight;
        CoreGridMetrics previous;
        for(int v=std::max(16,raw-tolerance-1);v<=std::min(limit,raw+tolerance+1);++v){
            const auto now=coreGridMetrics(resizeCardBody(profile,widget,x?v:rawW,x?rawH:v,dpi),count,cardCaptionShown(widget));
            float error=now.width-now.height,prior=previous.width-previous.height;
            if(now.columns && now.labelsFit(widget.coreLabels) && (std::abs(error)<.0001f ||
               (previous.columns==now.columns && previous.labelsFit(widget.coreLabels) && prior*error<=0))){
                int stop=v;
                if(std::abs(prior)<std::abs(error) && previous.columns==now.columns){--stop;error=prior;}
                const int distance=std::abs(raw-stop);
                if(distance<=tolerance && (distance<bestDistance || (distance==bestDistance && std::abs(error)<bestError))){
                    bestDistance=distance;bestError=std::abs(error);
                    width=x?stop:rawW;height=x?rawH:stop;
                }
            }
            previous=now;
        }
    }
}
