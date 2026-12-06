#pragma once

struct TaskGrid
{
    int columns, rows, shown;
    float top, cellHeight;
    // Widest a button may grow (DIP); 0 lets buttons share the whole width.
    float span=0;
    float used(float width) const{return span>0?std::min(width,span*columns):width;}
    RECT cell(int i,float width,float scale,float x=0,float y=0) const
    {
        width=used(width);
        int col=i%columns,row=i/columns;
        return {LONG(std::lround((x+width*col/columns)*scale)),LONG(std::lround((y+top+row*cellHeight)*scale)),
                LONG(std::lround((x+width*(col+1)/columns)*scale)),LONG(std::lround((y+top+(row+1)*cellHeight)*scale))};
    }
    int hit(POINT pixel,int groups,float width,float scale=1,float x=0,float y=0) const
    {
        width=used(width);
        if(width<=0 || cellHeight<=0 || !shown)return -2;
        int col=std::clamp(int((pixel.x/scale-x)*columns/width),0,columns-1);
        int row=std::clamp(int((pixel.y/scale-y-top)/cellHeight),0,rows-1);
        // Rounding a boundary can move the containing pixel across one cell.
        auto guessed=cell(row*columns+col,width,scale,x,y);
        col+=(pixel.x>=guessed.right)-(pixel.x<guessed.left);
        row+=(pixel.y>=guessed.bottom)-(pixel.y<guessed.top);
        if(col<0 || col>=columns || row<0 || row>=rows)return -2;
        int index=row*columns+col;
        auto area=cell(index,width,scale,x,y);
        if(index>=shown || !PtInRect(&area,pixel))return -2;
        return index==shown-1 && groups>shown ? -1 : index;
    }
};
inline int taskCellWidth(const Widget &w,bool wrap)
{
    if(w.taskButtonStyle=="icon")return std::max(36,w.taskIconSize+12);
    int ideal=wrap?96:64;
    // A name length limit sizes the buttons so a name of that many characters fits: padding,
    // the icon and its gap, and an average 13 DIP Segoe UI character (with the trailing "…").
    if(w.taskLabelMaxChars>0){
        const int icon=w.taskButtonStyle=="label"?0:w.taskIconSize+6;
        ideal=std::max(ideal,int(std::lround(20+icon+w.taskLabelMaxChars*6.9)));
    }
    return w.taskButtonMaxWidth?std::min(ideal,w.taskButtonMaxWidth):ideal;
}
// Cuts a window title to at most `limit` characters, ending in "…"; 0 keeps it whole.
inline std::wstring shortTaskName(const std::wstring &title,int limit)
{
    if(limit<=0 || int(title.size())<=limit)return title;
    size_t keep=size_t(std::max(1,limit-1));
    if(keep<title.size() && IS_LOW_SURROGATE(title[keep]))--keep;
    while(keep && title[keep-1]==L' ')--keep;
    return title.substr(0,std::max<size_t>(keep,1))+L"…";
}
inline float taskButtonSpan(const Widget &w)
{
    return w.taskButtonStyle=="icon" || !w.taskButtonMaxWidth?0.f:float(w.taskButtonMaxWidth);
}
inline int taskMarkerLane(const Widget &w)
{
    return w.taskIndicator=="dot"?7:w.taskIndicator=="underline"?5:0;
}
inline int taskCellHeight(const Widget &w)
{
    return w.taskButtonStyle=="label"?36:std::max(36,w.taskIconSize+10+taskMarkerLane(w));
}
inline TaskGrid taskGrid(int groups, float bodyWidth, float bodyHeight, bool fitHeight,const Widget *widget=nullptr,bool packIcons=false)
{
    int idealWidth=widget?taskCellWidth(*widget,fitHeight):(fitHeight?96:64);
    int idealHeight=widget?taskCellHeight(*widget):36;
    int columns = std::min(std::max(1,groups),std::max(1,int((bodyWidth+.01f)/idealWidth)));
    int needed = std::max(1,(groups+columns-1)/columns);
    int minRow=packIcons && widget && widget->taskButtonStyle=="icon"?widget->taskIconSize+10+taskMarkerLane(*widget):idealHeight;
    int rows = fitHeight ? std::min(needed,std::max(1,int((bodyHeight+.5f)/minRow))) : 1;
    const float cell=fitHeight?std::min(float(idealHeight),bodyHeight/rows):bodyHeight;
    return {columns,rows,std::min(groups,columns*rows),(bodyHeight-cell*rows)*.5f,cell,widget?taskButtonSpan(*widget):0.f};
}
inline TaskGrid widgetTaskGrid(const Profile &p,const Widget &w,int count,float width,float height)
{
    bool side=meltItem(p,w) && verticalDock(p,w.surface);
    bool wrap=edgeWidget(w)?w.fitHeight || w.heightPercent:w.freeFitHeight || w.freeHeightPercent;
    return taskGrid(count,width,height,side || wrap,&w,side && !wrap);
}
inline std::wstring compactValue(const Widget &w, const Content &c)
{
    if(w.type=="network" && w.networkValue=="both")return c.main+L"   "+c.sub;
    if(w.type=="nowPlaying" && w.mediaCompactSubtitle && !c.sub.empty() && !helpers.mediaState.get("title").str().empty())
        return c.main+L" · "+c.sub;
    if(w.type=="activeWindow" && !c.sub.empty())return c.main+L" · "+c.sub;
    if(w.type=="vpn" && !c.compact.empty())return c.compact; // "Connected · Frankfurt"
    if((w.type=="privacy" || w.type=="lockKeys") && !c.compact.empty())return c.compact; // "Mic · Teams", "ENG UK · Caps"
    if (w.type=="lyrics")
    {
        const auto &state=helpers.mediaState;
        const auto mode=state.get("lyricMode").str();
        if (mode=="plain" || mode=="no-timeline") return L"Untimed · "+c.main;
        if (!state.get("lyricGap").str().empty() && !c.sub.empty()) return c.main+L" · "+c.sub;
    }
    return c.main;
}
inline bool appWidget(const Widget &w){return w.type=="activeWindow" || w.type=="launcher";}inline bool meltAction(const Widget &w)
{
    return appWidget(w) || w.type=="startMenu" || w.type=="notifications" || w.type=="brightness" || w.type=="volume";
}
// A bar button whose label is switched off shows only its centred icon.
inline bool iconOnlyItem(const Widget &w)
{
    return !w.showLabel && meltAction(w) && edgeWidget(w) && !(appWidget(w) && w.appIconMode=="hidden");
}
// "Show icon" on a bar readout (responsiveReadout): off leaves only its text in the bar row.
// A button showing only its icon ("Show label" off) keeps the icon; desktop cards are unchanged.
inline bool responsiveReadout(const std::string &type);
inline bool barReadoutIcon(const Widget &w)
{
    return w.showIcon || !edgeWidget(w) || !responsiveReadout(w.type) || iconOnlyItem(w);
}
inline float iconOnlySize(const Widget &w,float height)
{
    return appWidget(w)?float(w.appIconSize):std::clamp(std::round(height*.4f),14.f,24.f);
}
inline bool meltCompact(const Widget &w,float width,float height)
{
    return w.fitHeight || height<=64 || (width<=64 && meltAction(w));
}
inline int compactMinHeight(const Widget &w)
{
    return appWidget(w) && w.appIconMode!="hidden" ? std::max(36,w.appIconSize+8) : 36;
}

struct MeltRow
{
    float inset,icon;
    bool iconOnly;
    MeltRow(const Widget &w,float width,float height)
    {
        // Use the same nominal row for measurement and drawing when a label wraps.
        float nominal=w.fitHeight?float(compactMinHeight(w)):height;
        // Both ends of a tab meet a rounded corner: keep text and icons clear of the curve.
        inset=std::min({12.f,width*.14f,nominal*.30f});
        float desired=appWidget(w) ? (w.appIconMode=="hidden"?0.f:float(w.appIconSize))
                                   : barReadoutIcon(w)?std::clamp(std::round(nominal*.48f),16.f,22.f):0.f;
        icon=std::max(0.f,std::min({desired,width-4,height-4}));
        bool narrow=width-2*inset-icon-6<24;
        iconOnly=icon>0 && (narrow || iconOnlyItem(w)) && meltAction(w);
        if(narrow && !iconOnly)icon=0;
    }
    RECT iconBox(EdgeFace face,const RECT &body,float actualRadius,float scale) const
    {
        auto px=[&](float dip){return LONG(std::lround(dip*scale));};
        LONG size=px(icon),margin=px(inset);
        LONG x=iconOnly?body.left+(body.right-body.left-size+1)/2:body.left+margin;
        LONG y=body.top+(body.bottom-body.top-size+1)/2;
        RECT room=body;
        if(!iconOnly)room.right-=margin+px(30);
        // The leading edge of a right-hand row is the exposed rounded edge.
        // Use available width before reducing the configured app icon.
        if(!iconOnly && face==EdgeFace::right){
            LONG gap=(body.bottom-body.top-size)/2;
            x=std::max(x,body.left+iconCornerInset(actualRadius*scale,float(gap),px(2)));
        }
        return meltIconBox(face,body,room,{x,y,x+size,y+size},actualRadius*scale,px(2));
    }
    float chrome(EdgeFace face,float width,float height,float radius,float scale) const
    {
        const bool side=face==EdgeFace::left || face==EdgeFace::right;
        const float length=side?height:width,depth=side?width:height;
        float wing=std::min({10.f,radius,length/6,depth/4});
        RECT body{0,0,LONG(std::lround(width*scale)),LONG(std::lround(height*scale))};
        LONG margin=LONG(std::lround(inset*scale));
        if(!icon || iconOnly)return 2*margin/scale;
        auto box=iconBox(face,body,std::min({radius,length/2,depth-wing}),scale);
        LONG start=IsRectEmpty(&box)?margin:box.right+LONG(std::lround(6*scale));
        return (start+margin)/scale;
    }
};
inline int barContentChrome(const Widget &w,float rowHeight=36)
{
    if(appWidget(w))return 24+(w.appIconMode=="hidden"?0:w.appIconSize+7);
    if(!barReadoutIcon(w))return 24;
    // Padding on both sides, plus the icon and its half-size gap: 14 + 7 DIP in a 36 DIP row,
    // growing with a taller bar as the readout row draws it (Card::contents).
    if(edgeWidget(w) && responsiveReadout(w.type)){
        const float icon=std::clamp(std::round(rowHeight*.4f),14.f,24.f);
        return 24+int(icon+std::round(icon*.5f));
    }
    return 45;
}
inline float fitTextSize(const Widget &w) { return w.type=="clock" ? 16.f : 14.f; }
inline bool fitTextBold(const Widget &w) { return w.type=="clock" || w.type=="date"; }

inline IDWriteTextLayout *barTextLayout(const Widget &w, const Theme &theme, const std::wstring &text,
                                        float width, float height, bool wrap)
{
    auto style=font(theme.font,fitTextSize(w),fitTextBold(w));
    IDWriteTextLayout *layout=nullptr;
    if (style && SUCCEEDED(dw->CreateTextLayout(text.data(),UINT32(std::min<size_t>(w.type=="note"?16384:2048,text.size())),
                    style,std::max(1.f,width),std::max(1.f,height),&layout)) && layout){
        layout->SetWordWrapping(wrap ? DWRITE_WORD_WRAPPING_WRAP : DWRITE_WORD_WRAPPING_NO_WRAP);
        if(w.type=="note"){
            DWRITE_TRIMMING plain{DWRITE_TRIMMING_GRANULARITY_NONE,0,0};
            layout->SetTrimming(&plain,nullptr);
        }
    }
    return layout;
}
inline DWRITE_TEXT_METRICS barTextMetrics(const Widget &w, const Theme &theme, const std::wstring &text,
                                         float width, bool wrap)
{
    DWRITE_TEXT_METRICS metrics{};
    if (auto layout=barTextLayout(w,theme,text,width,8192,wrap))
    {
        layout->GetMetrics(&metrics);
        layout->Release();
    }
    return metrics;
}
inline int meltLengthPadding(float body,float cross,float radius)
{
    // length = body + 2*shoulder; length/8 at this fixed point is body/6.
    return int(std::ceil(2*std::min({10.f,radius,cross/4,body/6})));
}

#include "free_card_sizing.hpp"

// Single readouts that show more in a bar when given more room (see Card::contents).
inline bool responsiveReadout(const std::string &type)
{
    for(auto kind:{"battery","batteryRate","wifi","bluetooth","microphone","memory","cpu","disk","gpu","volume","brightness","uptime",
                    "vpn","privacy","lockKeys","storage","fans"})
        if(type==kind)return true;
    return false;
}
// The System area, left to right: notification icons (with the overflow arrow), a status cluster
// (Wi-Fi, volume, battery) that opens the control center, and the time above the date.
struct SystemAreaParts
{
    float tray = 0, cluster = 0, clock = 0, icon = 16, gap = 8;
    bool twoLines = false;
    std::wstring time, date;
    float total() const { return tray + cluster + clock; }
};
inline float measureLine(const std::wstring &family, const std::wstring &text, float size, bool bold)
{
    float width = 0;
    IDWriteTextLayout *layout = nullptr;
    auto style = font(family, size, bold);
    if (style && !text.empty() && SUCCEEDED(dw->CreateTextLayout(text.data(), UINT32(text.size()), style, 4096, 256, &layout)))
    {
        DWRITE_TEXT_METRICS m{};
        if (SUCCEEDED(layout->GetMetrics(&m))) width = m.widthIncludingTrailingWhitespace;
        layout->Release();
    }
    return width;
}
inline SystemAreaParts systemAreaParts(const Widget &w, const Theme &theme, float height)
{
    SystemAreaParts p;
    const int icons = galleryMode ? 0 : int(trayIcons.icons.size());
    if (icons > 0) p.tray = TrayRow::width(height, icons, trayArrowVisible());
    p.icon = std::clamp(std::round(height * .4f), 14.f, 20.f);
    p.gap = std::round(p.icon * .6f);
    p.cluster = 3 * p.icon + 2 * p.gap + 20;
    Widget clock = w, date = w;
    clock.type = "clock";
    date.type = "date";
    date.dateFormat = "short";
    p.time = content(clock).main;
    p.date = content(date).main;
    p.twoLines = height >= 34;
    p.clock = std::ceil(std::max(measureLine(theme.font, p.time, 12.5f, false),
                                 p.twoLines ? measureLine(theme.font, p.date, 12.f, false) : 0.f)) + 22;
    return p;
}

// Width is resolved first. Wrapped text and app rows are then measured against the width
// the layout actually granted, including pressure from neighbouring widgets.
bool measureBarPreferences(Profile &p,const std::vector<Display> &displays,const ReservedEdges &bands={},
                           const std::set<std::string> *dirty=nullptr)
{
    bool changed=false,hasContent=false;
    for (auto &w:p.widgets)
    {
        if(!edgeWidget(w)){
            if((w.freeFitWidth || w.freeFitHeight) && (!dirty || dirty->count(w.id)))
                for(size_t i=0;i<displays.size();++i)if(onDisplay(w,int(i),displays[i])){
                    changed|=measureFreeCard(p,w,displays[i]);break;
                }
            continue;
        }
        if (!w.fitWidth && !w.fitHeight) continue;
        hasContent=true;
        if (dirty && !dirty->count(w.id)) continue;
        for (size_t i=0;i<displays.size();++i)
        {
            const auto &d=displays[i];
            if (!onDisplay(w,int(i),d)) continue;
            auto &theme=w.hasTheme && !contrast ? w.theme : p.theme;
            const bool vertical=verticalDock(p,w.surface);
            const bool melt=meltItem(p,w);
            float rowHeight=w.fitHeight ? float(w.type=="tasks"?taskCellHeight(w):compactMinHeight(w))
                                        : barPixels(w,d,false,vertical)*96.f/d.dpi;
            if(!vertical && w.surface=="dock" && p.matchWindowsTaskbarSize && d.nativeTaskbarPixels)
                rowHeight=w.fitHeight?std::max(rowHeight,d.nativeTaskbarPixels*96.f/d.dpi):d.nativeTaskbarPixels*96.f/d.dpi;
            if(!vertical && barItemSize(p,w.surface))rowHeight=float(barItemSize(p,w.surface));
            if(vertical && melt && !w.fitHeight)
                rowHeight-=2*meltShoulder(rowHeight,640,float(barRadius(p,w)));
            int bodyWidth=0;
            auto previousLabel=w.measuredLabel;
            int previousGroups=w.measuredGroups;
            if (w.type=="tasks")
            {
                w.measuredGroups=int(tileGroupsOn(tasks,w,d.handle).size());
                bodyWidth=taskCellWidth(w,true)*std::clamp(w.measuredGroups,1,256);
            }
            else if (w.type=="spacer" || w.type=="visualizer") bodyWidth=w.type=="spacer"?24:144;
            else if (w.type=="tray" && !galleryMode && !trayIcons.icons.empty())
            {
                // The row needs one cell for the overflow arrow and one per icon.
                const bool arrow=trayArrowVisible();
                w.measuredLabel=L"tray icons "+std::to_wstring(trayIcons.icons.size())+(arrow?L" arrow":L"");
                if (dirty && w.measuredLabel==previousLabel && w.measuredAtWidth>0) break;
                bodyWidth=std::clamp(TrayRow::width(rowHeight,int(trayIcons.icons.size()),arrow),24,640);
            }
            else if (w.type=="systemArea")
            {
                auto &theme=w.hasTheme && !contrast ? w.theme : p.theme;
                const auto parts=systemAreaParts(w,theme,rowHeight);
                w.measuredLabel=L"system area "+std::to_wstring(int(parts.total()))+L" "+parts.time+L" "+parts.date;
                if (dirty && w.measuredLabel==previousLabel && w.measuredAtWidth>0) break;
                bodyWidth=std::clamp(int(std::ceil(parts.total())),64,900);
            }
            else if (w.type=="mediaProgress")
            {
                // The track has no natural length; fit content gives it a comfortable default.
                w.measuredLabel=L"playback progress";
                if (dirty && w.measuredLabel==previousLabel && w.measuredAtWidth>0) break;
                bodyWidth=220;
            }
            else if (iconOnlyItem(w))
            {
                w.measuredLabel=L"icon only";
                if (dirty && w.measuredLabel==previousLabel && w.measuredAtWidth>0) break;
                bodyWidth=std::max(36,int(std::ceil(iconOnlySize(w,rowHeight)+2*std::min(12.f,rowHeight*.3f))));
            }
            else
            {
                w.measuredLabel=compactValue(w,content(w)).substr(0,2048);
                if (dirty && w.measuredLabel==previousLabel && w.measuredAtWidth>0) break;
                float chrome=float(barContentChrome(w,w.fitHeight?36.f:rowHeight));
                if(melt && meltCompact(w,640,rowHeight)){
                    MeltRow row(w,640,rowHeight);
                    chrome=row.chrome(attachedFace(p,w),640,rowHeight,float(barRadius(p,w)),d.dpi/96.f);
                }
                // Now playing keeps room for its previous / play / next buttons inside the bar.
                const bool mediaButtons=w.type=="nowPlaying" && w.mediaBarControls && rowHeight>=30 && !melt &&
                                        !helpers.mediaState.get("title").str().empty();
                if(mediaButtons)chrome+=104;
                bodyWidth=std::clamp(int(std::ceil(barTextMetrics(w,theme,w.measuredLabel,65536,false).widthIncludingTrailingWhitespace+chrome)),
                                     mediaButtons?200:64,mediaButtons?744:640);
            }
            if (!dirty || previousLabel!=w.measuredLabel || previousGroups!=w.measuredGroups)
                w.measuredAtWidth=0;
            if (w.fitWidth)
            {
                int outer=bodyWidth;
                if (!vertical && melt)
                    outer+=meltLengthPadding(float(bodyWidth),rowHeight,float(barRadius(p,w)));
                changed |= w.preferredWidth!=outer;
                w.preferredWidth=outer;
            }
            break;
        }
    }
    if (!hasContent) return changed;
    for (auto &slot:arrange(p,displays,bands))
    {
        // Every Placed pointer is to an element of p.widgets.
        Widget &w=p.widgets[size_t(slot.w-p.widgets.data())];
        if (!edgeWidget(w) || !w.fitHeight) continue;
        const auto &d=displays[slot.monitor];
        bool vertical=verticalDock(p,w.surface);
        int pixels=vertical ? std::min(barCrossPixels(p,w,d,true),int(widthOf(IsRectEmpty(&d.sizingWork)?d.work:d.sizingWork)))
                            : widthOf(slot.rect);
        if (w.measuredAtWidth==pixels) continue;
        w.measuredAtWidth=pixels;
        auto &theme=w.hasTheme && !contrast ? w.theme : p.theme;
        float width=pixels*96.f/d.dpi;
        bool melt=meltItem(p,w);
        const int minHeight=w.type=="tasks"?taskCellHeight(w):compactMinHeight(w);
        auto heightAt=[&](float bodyWidth){
            if(w.type=="tasks"){
                int columns=std::max(1,int((bodyWidth+.01f)/taskCellWidth(w,true)));
                return taskCellHeight(w)*std::max(1,(w.measuredGroups+columns-1)/columns);
            }
            if(w.type=="visualizer" || w.type=="spacer")return w.type=="spacer"?32:36;
            if(w.type=="tray" && !galleryMode && !trayIcons.icons.empty())return minHeight;
            if(iconOnlyItem(w) || w.type=="systemArea")return minHeight;
            float chrome=float(barContentChrome(w));
            if(melt){
                MeltRow row(w,bodyWidth,float(minHeight));
                if(row.iconOnly)return minHeight;
                chrome=row.chrome(attachedFace(p,w),bodyWidth,float(minHeight),float(barRadius(p,w)),d.dpi/96.f);
            }
            auto metrics=barTextMetrics(w,theme,w.measuredLabel,std::max(1.f,bodyWidth-chrome),true);
            return std::clamp(int(std::ceil(metrics.height))+14,minHeight,120);
        };
        float wing=(!vertical && melt)?meltShoulder(width,float(minHeight),float(barRadius(p,w))):0.f;
        int height=heightAt(width-2*wing);
        if(wing>0 && height>minHeight){
            float actual=meltShoulder(width,float(height),float(barRadius(p,w)));
            if(actual!=wing){
                // At a label/icon breakpoint the taller shoulder may select the
                // compact icon. Keep enough depth to retain that measured state.
                height=std::max(std::min(40,height),heightAt(width-2*actual));
            }
        }
        w.wrappedBarContent=height>minHeight;
        if (vertical && melt) height+=meltLengthPadding(float(height),width,float(barRadius(p,w)));
        if (w.type=="tasks" && !vertical)
        {
            auto base=attachedPaintArea(p,d,w.surface,IsRectEmpty(&d.sizingWork)?d.work:d.sizingWork);
            int available=heightOf(base);
            if (surfaceEdgeStyle(p,w.surface)=="floating") available-=scaled(12,d.dpi);
            height=std::min(height,std::max(1,int(available*96./d.dpi)));
        }
        changed |= w.preferredHeight!=height;
        w.preferredHeight=height;
    }
    return changed;
}
