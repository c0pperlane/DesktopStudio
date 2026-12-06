#pragma once

// With "Sit on the Windows taskbar line", a floating bottom dock that reaches the screen edge is
// centered on Explorer's taskbar band. Items thicker than that band, or a dock above a reserved
// taskbar, keep the floating gap. Without it (the default) the dock keeps its gap from the edge.
bool nativeLineCheck()
{
    {
        auto plain=profileFrom(R"({"version":1,"dockEdgeStyle":"floating","widgets":[{"id":"v","type":"volume","surface":"dock","group":"right","width":100,"height":40}]})");
        Display d{};d.monitor=d.work=d.sizingWork={0,0,1200,800};d.dpi=96;d.primary=true;
        d.nativeTaskbarEdge=ABE_BOTTOM;d.nativeTaskbarPixels=48;
        if(arrange(plain,{d})[0].rect.bottom!=794)return false;
    }
    for(int height:{48,40,60}){
        auto profile=profileFrom(std::string(R"({"version":1,"dockOnTaskbarLine":true,"dockEdgeStyle":"floating","widgets":[{"id":"v","type":"volume","surface":"dock","group":"right","width":100,"height":)")+
                                 std::to_string(height)+"}]}");
        Display d{};d.monitor=d.work=d.sizingWork={0,0,1200,800};d.dpi=96;d.primary=true;
        d.nativeTaskbarEdge=ABE_BOTTOM;d.nativeTaskbarPixels=48;
        auto slots=arrange(profile,{d});
        if(slots.size()!=1)return false;
        const LONG expected=height==48?800:height==40?796:794;
        if(slots[0].rect.bottom!=expected || heightOf(slots[0].rect)!=height)return false;
        d.nativeTaskbarPixels=0;
        if(height<=48 && arrange(profile,{d})[0].rect.bottom!=794)return false;
        d.nativeTaskbarPixels=48;d.work.bottom=752;d.sizingWork=d.work;
        if(arrange(profile,{d})[0].rect.bottom!=746)return false;
    }
    return true;
}
