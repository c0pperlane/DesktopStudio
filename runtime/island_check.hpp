#pragma once

bool islandPlacementCheck()
{
    auto profile=profileFrom(R"({"version":1,"dynamicIsland":{"enabled":true},"widgets":[{"id":"left","type":"clock","surface":"top","group":"left","width":80,"height":36},{"id":"mid","type":"clock","surface":"top","group":"center","width":80,"height":36}]})");
    auto old=profileFrom(R"({"version":1,"widgets":[]})");
    if(!profile.islandEnabled || profile.islandSignature.empty() || old.islandEnabled || !old.islandSignature.empty())return false;
    try{profileFrom(R"({"version":1,"dynamicIsland":{"notifications":1},"widgets":[]})");return false;}catch(const std::runtime_error&){}
    // Hover-dashboard options restart the island host, so they are part of its signature.
    auto hover=profileFrom(R"({"version":1,"dynamicIsland":{"enabled":true,"expandOnHover":true,"dashboard":{"size":"large"}},"widgets":[]})");
    auto hoverMedium=profileFrom(R"({"version":1,"dynamicIsland":{"enabled":true,"expandOnHover":true,"dashboard":{"size":"medium"}},"widgets":[]})");
    auto plain=profileFrom(R"({"version":1,"dynamicIsland":{"enabled":true},"widgets":[]})");
    if(hover.islandSignature==plain.islandSignature || hover.islandSignature==hoverMedium.islandSignature)return false;
    for(unsigned dpi:{96u,120u,144u,192u}){
        Display monitor{};monitor.monitor={-300,-90,1700,990};monitor.work=monitor.monitor;monitor.dpi=dpi;
        for(bool primary:{false,true})for(const char *style:{"melt","flush","floating"}){
            monitor.primary=primary;profile.topBarEdgeStyle=style;
            auto slots=arrange(profile,{monitor});
            // The island grows out of the bar's lower edge, so it no longer pushes centre items down
            // or thickens the bar on the primary display.
            int margin=profile.topBarEdgeStyle=="floating"?scaled(6,dpi):0;
            if(slots.size()!=2 || slots[0].rect.top!=monitor.monitor.top+margin ||
               slots[1].rect.top!=monitor.monitor.top+margin)return false;
            int padding=profile.topBarEdgeStyle=="floating"?scaled(12,dpi):0;
            if(edgeBandSize(profile,0,monitor,"top")!=scaled(36,dpi)+padding)return false;
        }
        monitor.work.top+=scaled(60,dpi);profile.topBarEdgeStyle="melt";
        if(arrange(profile,{monitor})[1].rect.top!=monitor.work.top)return false;
    }
    return true;
}
