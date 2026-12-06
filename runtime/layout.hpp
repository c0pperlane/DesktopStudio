#pragma once
#include "platform.hpp"
#include "drag_snap_math.hpp"
#include "edge_insets.hpp"
#include <optional>
using json::Value;
struct Theme
{
    std::wstring font = L"Segoe UI Variable Text";
    unsigned bg = 0x161616, panel = 0x202020, text = 0xf2f2f2, muted = 0xb7b7b7, border = 0x454545;
    unsigned accent = 0xcecece, accent2 = 0x989898;
    // Values above RGB's range mean each glyph follows its widget's normal accent.
    unsigned iconColor = 0x1000000;
    std::string finish = "soft";
    int radius = 22;
    int backgroundOpacity = 100;
    bool backdropBlur = false;
};
struct Widget
{
    std::string id, type, surface, group, addonId;
    std::string positionReference = "work";
    std::wstring path, caption, monitorDevice;
    int monitor = 0, x = 24, y = 64, w = 160, h = 32;
    bool allMonitors = false;
    bool logical = false, through = false;
    bool allowDrag = true, animate = true, brightnessShowPercent = true, showLabel = true, showIcon = true;
    std::string hoverExpansion = "off";
    int expandedWidth = 320, expandedHeight = 180;
    std::wstring noteText;
    bool clockShowDate = true;
    std::string systemCores = "off";
    std::string clockFormat="system",dateFormat="short",coreLabels="index",memoryValue="used",networkValue="receive";
    bool fitWidth = false, fitHeight = false;
    int widthPercent = 0, heightPercent = 0;
    bool freeFitWidth=false,freeFitHeight=false;
    int freeWidthPercent=0,freeHeightPercent=0,freeNaturalWidth=0,freeNaturalHeight=0;
    int preferredWidth = 0, preferredHeight = 0, measuredAtWidth = 0, measuredGroups = 0;
    bool wrappedBarContent=false;
    std::wstring measuredLabel;
    std::string style, finish;
    // Whose windows a taskbar shows: "auto" (its display plus displays without a taskbar),
    // "display" (only its own display) or "all" (every display).
    std::string taskWindows="auto";
    std::string taskButtonStyle="icon-label",taskLabelAlignment="center",taskIndicator="underline",taskMenuDetail="titles",taskMenuDensity="comfortable";
    int taskIconSize=16,taskLabelMaxChars=0,taskButtonMaxWidth=0;
    std::string mediaSubtitle="artist", lyricContext="both", cpuChart="history";
    bool mediaArtwork=true, mediaCompactSubtitle=false, mediaControls=true, gpuShowMemory=true;
    // Now playing: a progress bar on cards with room, and previous / play / next inside bar rows.
    bool mediaProgress=true, mediaBarControls=true;
    // A Combined widget ("combo") shows several readouts as one, with a single icon.
    std::vector<std::string> parts;
    std::string iconPlacement="left";
    int iconPart=0;
    std::wstring separator=L" · ";
    // Synced lyrics fill the current line word by word as it is sung.
    bool lyricWords=true;
    // Per-type options: clock seconds, network rate units ("bytes" or "bits"), the battery's
    // detail line ("status", "time" or "none") and lyric card alignment ("left" or "center").
    bool clockSeconds=false;
    std::string networkUnits="bytes",batterySubtitle="status",lyricAlign="left";
    // Lock keys: "both" (language and locks), "locks" or "language". Storage: "system" drive or "all" fixed drives.
    std::string keyboardShow="both",storageDrive="system";
    // VPN click with Mullvad: "toggle" the connection, open the "app", or "none".
    std::string vpnClick="toggle";
    // Fans: the fan IDs shown (fansChosen once the profile lists them; otherwise the defaults of
    // fan_sensors.hpp), and whether each fan shows its RPM and its label.
    std::vector<std::string> fansShown;
    bool fansChosen=false, fanShowRpm=true, fanShowLabels=true;
    // The widget's theme with its bar's own corner radius applied (filled by tileTheme).
    mutable Theme barTheme;
    int visualizerBands=32;
    std::string appIconMode="app",activeText="title";
    int appIconSize=16;
    bool hasTheme = false;
    Theme theme;
};
struct DragSnapSettings
{
    bool enabled = true, edges = true, centers = true;
    std::string reference = "work";
    std::vector<int> paddings{16, 32};
};
struct Profile
{
    int systemCornerRadius=-1;
    bool matchWindowsTaskbarSize=false;
    Value doc;
    Theme theme;
    DragSnapSettings dragSnap;
    bool reserve = false;
    bool hideWindowsTaskbar = false;
    bool islandEnabled = false;
    std::string islandMonitor = "primary";
    std::string islandSignature;
    std::string dockBackdrop = "islands", topBarBackdrop = "islands";
    int dockOpacity = 100, topBarOpacity = 100;
    struct BarMaterial {
        std::optional<int> opacity;
        std::optional<bool> blur;
    } topBarMaterial, dockMaterial;
    std::string topBarEdgeStyle = "floating", dockEdgeStyle = "floating", dockEdge = "bottom";
    // Optional bar spacing in DIP: the floating gap from the screen edge (-1 = 6 DIP default),
    // a common item size across the bar (0 = each item's own size) and the bar's thickness.
    int topBarEdgeGap = -1, dockEdgeGap = -1, topBarItemSize = 0, dockItemSize = 0;
    int topBarThickness = 0, dockThickness = 0;
    // Opt-in: a floating bottom dock that replaced Explorer's taskbar sits on its line, near the edge.
    bool dockOnTaskbarLine = false;
    // Corner radius of each bar in DIP; -1 (Auto) uses the widget style's radius.
    int topBarRadius = -1, dockRadius = -1;
    // Strength of hover and selection fills, in percent of the stock highlight (0-200).
    int highlightOpacity = 100;
    // A hovered translucent item shows a frosted (blurred) backdrop behind its highlight.
    bool highlightBlur = false;
    std::string blurMode = "auto";
    std::string gpuMode = "dgpu";
    std::string qmlFpsCap = "auto";
    // Motion across the desktop: hover, lyric and panel transitions and fit-content resizing.
    bool animations = true;
    bool desktopSwitchAnimation = true;
    std::vector<Widget> widgets;
};
inline unsigned color(const Value &v, unsigned fallback)
{
    auto s = v.str();
    if (s.size() != 7 || s[0] != '#' || s.find_first_not_of("0123456789abcdefABCDEF", 1) != std::string::npos)
        return fallback;
    return unsigned(strtoul(s.c_str() + 1, nullptr, 16));
}
inline Theme readTheme(const Value &t, Theme theme)
{
    auto opacity=t.object.find("backgroundOpacity");
    if(opacity!=t.object.end()){
        const auto &value=opacity->second;
        if(value.kind!=Value::Number || value.number<0 || value.number>100 || value.number!=std::floor(value.number))
            throw std::runtime_error("Background opacity must be a whole percentage from 0 to 100");
        theme.backgroundOpacity=int(value.number);
    }
    auto blur=t.object.find("backdropBlur");
    if(blur!=t.object.end()){
        if(blur->second.kind!=Value::Boolean)throw std::runtime_error("Backdrop blur must be true or false");
        theme.backdropBlur=blur->second.boolean;
    }
    theme.bg = color(t.get("background"), theme.bg);
    theme.panel = color(t.get("panel"), theme.panel);
    theme.text = color(t.get("text"), theme.text);
    theme.muted = color(t.get("muted"), theme.muted);
    theme.border = color(t.get("border"), theme.border);
    theme.accent = color(t.get("accent"), theme.accent);
    theme.accent2 = color(t.get("accent2"), theme.accent2);
    theme.iconColor = color(t.get("iconColor"), theme.iconColor);
    theme.radius = std::clamp(t.get("radius").integer(theme.radius), 0, 64);
    theme.font = wide(t.get("font").str(utf8(theme.font)));
    auto f = t.get("finish").str();
    if (f == "soft" || f == "tonal" || f == "glass" || f == "outline") theme.finish = f;
    return theme;
}
inline const Value &stockPalettes()
{
    static const Value palettes = [] {
        auto module = GetModuleHandleW(nullptr);
        auto resource = FindResourceW(module, MAKEINTRESOURCEW(101), RT_RCDATA);
        if (!resource)
            return Value{};
        auto data = static_cast<const char *>(LockResource(LoadResource(module, resource)));
        return data ? json::parse(std::string(data, SizeofResource(module, resource))) : Value{};
    }();
    return palettes;
}
inline Theme stockTheme(const std::string &name)
{
    return readTheme(stockPalettes().get(name), Theme{});
}
inline void upgradePresetColors(Value &element)
{
    auto found = element.object.find("theme");
    if (found == element.object.end() || found->second.kind != Value::Object)
        return;
    auto &theme = found->second;
    static constexpr const char *keys[] = {"background", "panel", "text", "muted", "border", "accent", "accent2"};
    for (const auto &entry : stockPalettes().object)
    {
        const auto &previous = entry.second.get("previousColors").array;
        if (previous.size() != std::size(keys))
            continue;
        size_t i = 0;
        while (i < previous.size() && _stricmp(theme.get(keys[i]).str().c_str(), previous[i].string.c_str()) == 0)
            ++i;
        if (i != previous.size())
            continue;
        for (const char *key : keys)
            theme[key] = entry.second.get(key);
        return;
    }
}
inline void profileChoice(const Value &widget,const char *key,std::string &field,std::initializer_list<const char*> options)
{
    auto it=widget.object.find(key);
    if(it==widget.object.end())return;
    const auto &value=it->second;
    if(value.kind!=Value::String || std::find(options.begin(),options.end(),value.string)==options.end())
        throw std::runtime_error(std::string("Invalid option for ")+key);
    field=value.string;
}
inline std::optional<bool> profileFlag(const Value &widget,const char *key)
{
    auto it=widget.object.find(key);
    if(it==widget.object.end())return std::nullopt;
    if(it->second.kind!=Value::Boolean)throw std::runtime_error(std::string("Expected true or false for ")+key);
    return it->second.boolean;
}
// Readouts that can share one Combined widget: a single short value each.
inline bool combinableType(const std::string &t)
{
    for(auto known:{"battery","batteryRate","cpu","memory","network","disk","volume","brightness","clock","date","uptime",
                    "wifi","bluetooth","microphone","gpu"})
        if(t==known)return true;
    return false;
}
inline void profileFlag(const Value &widget,const char *key,bool &field)
{
    field=profileFlag(widget,key).value_or(field);
}
inline std::optional<int> profilePercentage(const Value &doc,const char *key)
{
    auto it=doc.object.find(key);
    if(it==doc.object.end())return std::nullopt;
    const auto &value=it->second;
    if(value.kind!=Value::Number || value.number<0 || value.number>100 || value.number!=std::floor(value.number))
        throw std::runtime_error(std::string("Expected a whole percentage from 0 to 100 for ")+key);
    return int(value.number);
}
inline Profile profileFrom(std::string bytes)
{
    Profile p;
    p.doc = json::parse(std::move(bytes));
    if (p.doc.kind != Value::Object || p.doc.get("version").integer() != 1 ||
        p.doc.get("widgets").kind != Value::Array)
        throw std::runtime_error("Invalid layout version or widget list");
    upgradePresetColors(p.doc);
    p.theme = readTheme(p.doc.get("theme"), p.theme);
    profileFlag(p.doc,"matchWindowsTaskbarSize",p.matchWindowsTaskbarSize);
    p.reserve = p.doc.get("reserveEdge").flag();
    profileFlag(p.doc,"hideWindowsTaskbar",p.hideWindowsTaskbar);
    if (p.doc.object.count("dragSnap"))
    {
        const auto &settings = p.doc.get("dragSnap");
        if (settings.kind != Value::Object)
            throw std::runtime_error("Drag snapping settings must be an object");
        profileFlag(settings, "enabled", p.dragSnap.enabled);
        profileFlag(settings, "edges", p.dragSnap.edges);
        profileFlag(settings, "centers", p.dragSnap.centers);
        profileChoice(settings, "reference", p.dragSnap.reference, {"screen", "work"});
        if (settings.object.count("paddings"))
        {
            const auto &values = settings.get("paddings");
            if (values.kind != Value::Array)
                throw std::runtime_error("Snap paddings must be an array");
            std::set<int> sorted;
            for (const auto &v : values.array)
            {
                if (v.kind != Value::Number || v.number < 1 || v.number > 8192 || std::floor(v.number) != v.number)
                    throw std::runtime_error("Snap paddings must be whole numbers from 1 to 8192 DIP");
                sorted.insert(int(v.number));
                if (sorted.size() > 16)
                    throw std::runtime_error("Choose up to 16 different snap paddings");
            }
            p.dragSnap.paddings.assign(sorted.begin(), sorted.end());
        }
    }
    if (p.doc.object.count("dynamicIsland")) {
        const auto &island=p.doc.get("dynamicIsland");
        if(island.kind!=Value::Object)throw std::runtime_error("Invalid dynamic island settings");
        bool volume=true,brightness=true,notifications=false;
        profileFlag(island,"enabled",p.islandEnabled);
        profileFlag(island,"volume",volume);
        profileFlag(island,"brightness",brightness);
        profileFlag(island,"notifications",notifications);
        if (island.object.count("monitor")) {
            const auto &mon=island.object.at("monitor");
            if (mon.kind==Value::String) {
                if (mon.string.empty())
                    throw std::runtime_error("Dynamic island monitor must not be empty");
                p.islandMonitor=mon.string;
            } else if (mon.kind==Value::Number && mon.number>=0 && std::floor(mon.number)==mon.number) {
                p.islandMonitor=std::to_string(int(mon.number));
            } else {
                throw std::runtime_error("Invalid dynamic island monitor");
            }
        }
        if(p.islandEnabled)
            // The hover dashboard's options restart the island host too (Panels.exe validates them).
            p.islandSignature=std::to_string(int(volume)+2*int(brightness)+4*int(notifications))+json::dump(p.doc.get("theme"))+
                json::dump(island.get("expandOnHover"))+json::dump(island.get("dashboard"))+"|"+p.islandMonitor;
    }
    profileChoice(p.doc,"dockBackdrop",p.dockBackdrop,{"islands","continuous"});
    profileChoice(p.doc,"topBarBackdrop",p.topBarBackdrop,{"islands","continuous"});
    p.dockOpacity=profilePercentage(p.doc,"dockOpacity").value_or(100);
    p.topBarOpacity=profilePercentage(p.doc,"topBarOpacity").value_or(100);
    p.dockMaterial={profilePercentage(p.doc,"dockMaterialOpacity"),profileFlag(p.doc,"dockBlur")};
    p.topBarMaterial={profilePercentage(p.doc,"topBarMaterialOpacity"),profileFlag(p.doc,"topBarBlur")};
    for (const char *key : {"topBarEdgeStyle", "dockEdgeStyle", "dockEdge"})
    {
        auto entry = p.doc.object.find(key);
        if (entry != p.doc.object.end() && entry->second.kind != Value::String)
            throw std::runtime_error("Invalid edge setting type");
    }
    p.topBarEdgeStyle = p.doc.get("topBarEdgeStyle").str("floating");
    p.dockEdgeStyle = p.doc.get("dockEdgeStyle").str("floating");
    p.dockEdge = p.doc.get("dockEdge").str("bottom");
    for (const auto &style : {p.topBarEdgeStyle, p.dockEdgeStyle})
        if (style != "floating" && style != "flush" && style != "melt")
            throw std::runtime_error("Unknown edge style");
    if (p.dockEdge != "bottom" && p.dockEdge != "left" && p.dockEdge != "right")
        throw std::runtime_error("Unknown dock edge");
    auto barDip=[&](const char *key,int low,int high,int fallback){
        auto entry=p.doc.object.find(key);
        if(entry==p.doc.object.end())return fallback;
        const auto &value=entry->second;
        if(value.kind!=Value::Number || value.number!=std::floor(value.number) || value.number<low || value.number>high)
            throw std::runtime_error(std::string("Invalid bar spacing: ")+key);
        return int(value.number);
    };
    p.topBarEdgeGap=barDip("topBarEdgeGap",0,64,-1);
    p.dockEdgeGap=barDip("dockEdgeGap",0,64,-1);
    p.topBarItemSize=barDip("topBarItemHeight",16,160,0);
    p.dockItemSize=barDip("dockItemHeight",16,160,0);
    p.topBarThickness=barDip("topBarThickness",24,160,0);
    p.dockThickness=barDip("dockThickness",24,160,0);
    p.highlightOpacity=barDip("highlightOpacity",0,200,100);
    p.dockOnTaskbarLine=profileFlag(p.doc,"dockOnTaskbarLine").value_or(false);
    p.topBarRadius=barDip("topBarRadius",0,64,-1);
    p.dockRadius=barDip("dockRadius",0,64,-1);
    p.highlightBlur=profileFlag(p.doc,"highlightBlur").value_or(false);
    p.animations=profileFlag(p.doc,"animations").value_or(true);
    p.desktopSwitchAnimation=profileFlag(p.doc,"desktopSwitchAnimation").value_or(true);
    // Blur source: "auto" (live on power, desktop on battery), "live" or "desktop".
    {
        const auto &mode=p.doc.get("blurMode");
        if(mode.kind!=Value::Null){
            const auto text=mode.str();
            if(text!="auto" && text!="live" && text!="desktop")throw std::runtime_error("blurMode must be auto, live or desktop");
            p.blurMode=text;
        }
    }
    // Compute GPU: "igpu" (iGPU Only) or "dgpu" (Use dGPU when available, falling back to iGPU on disconnect).
    {
        auto it=p.doc.object.find("gpuMode");
        if(it!=p.doc.object.end()){
            const auto &gm=it->second;
            if(gm.kind!=Value::String || (gm.string!="igpu" && gm.string!="dgpu"))
                throw std::runtime_error("gpuMode must be igpu or dgpu");
            p.gpuMode=gm.string;
        }
    }
    // QML shell animation frame cap: "auto" (60 fps default, 30 on Battery Saver) or 0, 30, 60, 120.
    {
        auto it=p.doc.object.find("qmlFpsCap");
        if(it!=p.doc.object.end()){
            const auto &fc=it->second;
            if(fc.kind==Value::String){
                if(fc.string!="auto" && fc.string!="0" && fc.string!="30" && fc.string!="60" && fc.string!="120")
                    throw std::runtime_error("qmlFpsCap must be auto, 0, 30, 60 or 120");
                p.qmlFpsCap=fc.string;
            }else if(fc.kind==Value::Number && fc.number==std::floor(fc.number) &&
                     (fc.number==0 || fc.number==30 || fc.number==60 || fc.number==120)){
                p.qmlFpsCap=std::to_string(int(fc.number));
            }else{
                throw std::runtime_error("qmlFpsCap must be auto, 0, 30, 60 or 120");
            }
        }
    }
    std::set<std::string> ids;
    if (p.doc.get("widgets").array.size() > 256)
        throw std::runtime_error("Too many widgets");
    for (auto &v : p.doc["widgets"].array)
    {
        upgradePresetColors(v);
        Widget w;
        w.id = v.get("id").str();
        w.type = v.get("type").str();
        w.surface = v.get("surface").str("desktop");
        profileChoice(v, "positionReference", w.positionReference, {"screen", "work"});
        if (w.id.empty() || w.type.empty() || !ids.insert(w.id).second)
            throw std::runtime_error("Widget ID and type must be unique/non-empty");
        auto sizeMode = [&](const char *modeKey, const char *percentKey, int defaultPercent, bool &fit, int &percent) {
            auto m = v.object.find(modeKey);
            auto mode = m == v.object.end() ? "fixed" : m->second.str();
            if (mode != "fixed" && mode != "content" && mode != "percent")
                throw std::runtime_error("Invalid bar sizing mode");
            auto n = v.object.find(percentKey);
            double value = n == v.object.end() ? defaultPercent : n->second.number;
            if ((n != v.object.end() && n->second.kind != Value::Number) ||
                value < 1 || value > 100 || value != std::floor(value))
                throw std::runtime_error("Bar percentage must be an integer from 1 to 100");
            fit = mode == "content";
            percent = mode == "percent" ? int(value) : 0;
        };
        sizeMode("barWidthMode","barWidthPercent",25,w.fitWidth,w.widthPercent);
        sizeMode("barHeightMode","barHeightPercent",5,w.fitHeight,w.heightPercent);
        sizeMode("widthMode","widthPercent",25,w.freeFitWidth,w.freeWidthPercent);
        sizeMode("heightMode","heightPercent",5,w.freeFitHeight,w.freeHeightPercent);
        profileFlag(v,"animate",w.animate);
        profileFlag(v,"allowDrag",w.allowDrag);
        profileFlag(v,"brightnessShowPercent",w.brightnessShowPercent);
        profileFlag(v,"showLabel",w.showLabel);
        profileFlag(v,"showIcon",w.showIcon);
        if(w.type=="combo"){
            for(auto &part:v.get("parts").array){
                const auto kind=part.str();
                if(!combinableType(kind))throw std::runtime_error("A combined widget can only hold simple readouts");
                if(std::find(w.parts.begin(),w.parts.end(),kind)==w.parts.end())w.parts.push_back(kind);
            }
            if(w.parts.size()<2 || w.parts.size()>4)throw std::runtime_error("A combined widget holds two to four readouts");
            profileChoice(v,"iconPlacement",w.iconPlacement,{"left","right","middle","none"});
            w.iconPart=std::clamp(int(v.get("iconPart").integer(0)),0,int(w.parts.size())-1);
            if(v.object.count("separator")){
                w.separator=wide(v.get("separator").str());
                if(w.separator.size()>8)throw std::runtime_error("The combined widget separator is at most 8 characters");
            }
        }
        profileChoice(v,"hoverExpansion",w.hoverExpansion,{"off","vertical","horizontal","both"});
        w.expandedWidth=std::clamp(int(v.get("expandedWidth").integer(320)),32,4096);
        w.expandedHeight=std::clamp(int(v.get("expandedHeight").integer(180)),32,4096);
        w.noteText=wide(v.get("noteText").str());
        if(w.noteText.size()>16384)throw std::runtime_error("Sticky note exceeds 16384 characters");
        if(w.type=="nowPlaying"){
            profileChoice(v,"mediaSubtitle",w.mediaSubtitle,{"artist","album","artist-album","none"});
            profileFlag(v,"mediaArtwork",w.mediaArtwork);
            profileFlag(v,"mediaControls",w.mediaControls);
            profileFlag(v,"mediaProgress",w.mediaProgress);
            profileFlag(v,"mediaBarControls",w.mediaBarControls);
            profileFlag(v,"mediaCompactSubtitle",w.mediaCompactSubtitle);
        }else if(w.type=="lyrics"){
            profileChoice(v,"lyricContext",w.lyricContext,{"both","current-next","current"});
            profileFlag(v,"lyricWords",w.lyricWords);
            profileChoice(v,"lyricAlign",w.lyricAlign,{"left","center"});
        }else if(w.type=="battery"){
            profileChoice(v,"batterySubtitle",w.batterySubtitle,{"status","time","none"});
        }else if(w.type=="system"){
            profileChoice(v,"systemCores",w.systemCores,{"off","physical","logical"});
        }else if(w.type=="cpu"){
            profileChoice(v,"cpuChart",w.cpuChart,{"history","meter","none"});
        }else if(w.type=="gpu"){
            profileFlag(v,"gpuShowMemory",w.gpuShowMemory);
        }else if(w.type=="visualizer"){
            auto entry=v.object.find("visualizerBands");
            if(entry!=v.object.end()){
                auto &n=entry->second;
                if(n.kind!=Value::Number || (n.number!=8 && n.number!=16 && n.number!=32))
                    throw std::runtime_error("Spectrum bands must be 8, 16 or 32.");
                w.visualizerBands=int(n.number);
            }
        }
        if(w.type=="clock"){
            profileChoice(v,"clockFormat",w.clockFormat,{"system","12h","24h"});
            profileFlag(v,"clockShowDate",w.clockShowDate);
            profileFlag(v,"clockSeconds",w.clockSeconds);
        }else if(w.type=="date")profileChoice(v,"dateFormat",w.dateFormat,{"short","long","weekday","iso"});
        else if(w.type=="cores"){
            profileChoice(v,"coreLabels",w.coreLabels,{"index","usage","none"});
            profileFlag(v,"logicalThreads",w.logical);
        }else if(w.type=="memory")profileChoice(v,"memoryValue",w.memoryValue,{"used","available","percent"});
        else if(w.type=="lockKeys")profileChoice(v,"keyboardShow",w.keyboardShow,{"both","locks","language"});
        else if(w.type=="vpn")profileChoice(v,"vpnClick",w.vpnClick,{"toggle","app","none"});
        else if(w.type=="fans"){
            auto it=v.object.find("fansShown");
            if(it!=v.object.end()){
                if(it->second.kind!=Value::Array || it->second.array.size()>16)
                    throw std::runtime_error("Fans shown must be a list of at most 16 fan IDs");
                for(const auto &id:it->second.array){
                    if(id.kind!=Value::String || id.string.empty() || id.string.size()>200)
                        throw std::runtime_error("Each fan shown must be a fan ID");
                    if(std::find(w.fansShown.begin(),w.fansShown.end(),id.string)==w.fansShown.end())w.fansShown.push_back(id.string);
                }
                w.fansChosen=true;
            }
            profileFlag(v,"fanShowRpm",w.fanShowRpm);
            profileFlag(v,"fanShowLabels",w.fanShowLabels);
        }
        else if(w.type=="storage"){
            // "system", "all", or one drive letter ("D").
            auto it=v.object.find("storageDrive");
            if(it!=v.object.end()){
                const auto &d=it->second;
                bool letter=d.kind==Value::String && d.string.size()==1 && d.string[0]>='A' && d.string[0]<='Z';
                if(!letter)profileChoice(v,"storageDrive",w.storageDrive,{"system","all"});
                else w.storageDrive=d.string;
            }
        }
        else if(w.type=="network"){
            profileChoice(v,"networkValue",w.networkValue,{"receive","send","both"});
            profileChoice(v,"networkUnits",w.networkUnits,{"bytes","bits"});
        }
        if(w.type=="activeWindow" || w.type=="launcher")
        {
            profileChoice(v,"appIconMode",w.appIconMode,{"app","symbol","hidden"});
            if(w.type=="activeWindow")profileChoice(v,"activeText",w.activeText,{"title","app","both"});
            auto icon=v.object.find("appIconSize");
            if(icon!=v.object.end()){
                double n=icon->second.number;
                if(icon->second.kind!=Value::Number || n!=std::floor(n) || n<12 || n>32)
                    throw std::runtime_error("App icon size must be an integer between 12 and 32");
                w.appIconSize=int(n);
            }
        }
        if(w.type=="tasks")
        {
            profileChoice(v,"taskButtonStyle",w.taskButtonStyle,{"icon-label","icon","label"});
            profileChoice(v,"taskLabelAlignment",w.taskLabelAlignment,{"center","left","right"});
            profileChoice(v,"taskWindows",w.taskWindows,{"auto","display","all"});
            profileChoice(v,"taskIndicator",w.taskIndicator,{"underline","dot","none"});
            profileChoice(v,"taskMenuDetail",w.taskMenuDetail,{"titles","status"});
            profileChoice(v,"taskMenuDensity",w.taskMenuDensity,{"compact","comfortable"});
            auto size=v.object.find("taskIconSize");
            if(size!=v.object.end()){
                double n=size->second.number;
                if(size->second.kind!=Value::Number || n<12 || n>32 || n!=std::floor(n))
                    throw std::runtime_error("Task icon size must be an integer between 12 and 32");
                w.taskIconSize=int(n);
            }
            auto whole=[&](const char *key,int low,int high,int &out,const char *message){
                auto it=v.object.find(key);
                if(it==v.object.end())return;
                double n=it->second.number;
                if(it->second.kind!=Value::Number || n!=std::floor(n) || (n!=0 && (n<low || n>high)))
                    throw std::runtime_error(message);
                out=int(n);
            };
            whole("taskLabelMaxChars",4,64,w.taskLabelMaxChars,"Task name length must be 0 (no limit) or an integer between 4 and 64");
            whole("taskButtonMaxWidth",48,400,w.taskButtonMaxWidth,"Task button width must be 0 (automatic) or an integer between 48 and 400");
        }
        if (!v.get("enabled").flag(true))
            continue;
        if (w.surface != "top" && w.surface != "dock" && w.surface != "desktop" && w.surface != "pinned" &&
            w.surface != "floating")
            throw std::runtime_error("Unknown surface");
        w.group = v.get("group").str("left");
        if (w.group != "left" && w.group != "right" && w.group != "center")
            throw std::runtime_error("Unknown group");
        const auto &monVal = v.get("monitor");
        if (monVal.kind == Value::String)
        {
            if (monVal.string == "all")
            {
                w.allMonitors = true;
                w.monitor = 0;
            }
            else
                throw std::runtime_error("Invalid widget monitor");
        }
        else if (monVal.kind == Value::Number)
        {
            w.monitor = std::max(0, int(monVal.number));
        }
        else if (monVal.kind == Value::Null)
        {
            w.monitor = 0;
        }
        else
        {
            throw std::runtime_error("Invalid widget monitor");
        }
        w.x = std::clamp(v.get("x").integer(24), -131072, 131072);
        w.y = std::clamp(v.get("y").integer(64), -131072, 131072);
        w.w = std::clamp(v.get("width").integer(160), 16, 8192);
        w.h = std::clamp(v.get("height").integer(32), 16, 4320);
        w.monitorDevice = wide(v.get("monitorDevice").str());
        w.path = wide(v.get("path").str());
        w.caption = wide(v.get("label").str());
        w.addonId = v.get("addonId").str();
        w.through = v.get("clickThrough").flag();
        w.style = w.type == "visualizer" ? v.get("visualizerMode").str(v.get("style").str()) :
                                           v.get("style").str(v.get("clockFace").str());
        w.finish = v.get("finish").str();
        w.hasTheme = v.get("theme").kind == Value::Object;
        if (w.hasTheme) w.theme = readTheme(v.get("theme"), p.theme);
        p.widgets.push_back(std::move(w));
    }
    return p;
}
// A widget with monitor == "all" renders on every connected display.
// A widget pinned to a display by its device name (\\.\DISPLAYn) only renders on that device and
// never falls back onto another connected display that holds its previous index.
inline bool onDisplay(const Widget &w, int index, const Display &d)
{
    if (w.allMonitors)
        return true;
    if (w.monitorDevice.empty())
        return w.monitor == index;
    return _wcsicmp(w.monitorDevice.c_str(), d.name.c_str()) == 0;
}
inline int resolveIslandMonitorIndex(const std::vector<Display> &ds, const std::string &monitorSetting)
{
    if (ds.empty())
        return -1;
    if (monitorSetting.empty() || monitorSetting == "primary")
    {
        for (size_t i = 0; i < ds.size(); ++i)
            if (ds[i].primary)
                return int(i);
        return 0;
    }
    if (monitorSetting == "all")
        return -1;
    const bool digits = !monitorSetting.empty() &&
                        std::all_of(monitorSetting.begin(), monitorSetting.end(),
                                    [](unsigned char c) { return c >= '0' && c <= '9'; });
    if (digits)
    {
        const unsigned long idx = strtoul(monitorSetting.c_str(), nullptr, 10);
        return idx < ds.size() ? int(idx) : -1;
    }
    const std::wstring wname = wide(monitorSetting);
    for (size_t i = 0; i < ds.size(); ++i)
        if (_wcsicmp(ds[i].name.c_str(), wname.c_str()) == 0)
            return int(i);
    return -1;
}
// The kinds of readout a widget shows: its own type, or each part of a Combined widget.
inline std::vector<std::string> widgetKinds(const Widget &w)
{
    if(w.type=="combo" && !w.parts.empty())return w.parts;
    return {w.type};
}
// "- " at the start of a line and " - " between words read as a middle dot, the note's bullet.
inline std::wstring noteDisplayText(std::wstring text)
{
    for(size_t at=0;at<text.size();){
        size_t end=text.find(L'\n',at);
        if(end==std::wstring::npos)end=text.size();
        size_t first=text.find_first_not_of(L" \t",at);
        if(first!=std::wstring::npos && first+1<end && text[first]==L'-' && text[first+1]==L' ')text[first]=L'·';
        at=end+1;
    }
    for(size_t at=0;(at=text.find(L" - ",at))!=std::wstring::npos;at+=3)text[at+1]=L'·';
    return text;
}
// Widgets that show the notification-area icons: the System tray and the System area.
inline bool trayHost(const Widget &w){return w.type=="tray" || w.type=="systemArea";}
inline bool edgeWidget(const Widget &w)
{
    return w.surface == "top" || w.surface == "dock";
}
inline SIZE freeSize(const Widget &w,const RECT &area,UINT dpi)
{
    auto axis=[&](int px,int percent,bool fit,int natural,int stored){
        return percent?std::max(1,int(std::floor(px*96./dpi*percent/100.+.5))):fit && natural>0?natural:stored;
    };
    return {axis(widthOf(area),w.freeWidthPercent,w.freeFitWidth,w.freeNaturalWidth,w.w),
            axis(heightOf(area),w.freeHeightPercent,w.freeFitHeight,w.freeNaturalHeight,w.h)};
}
inline const std::string &surfaceEdgeStyle(const Profile &p, const std::string &surface)
{
    static const std::string floating = "floating";
    return surface == "top" ? p.topBarEdgeStyle : surface == "dock" ? p.dockEdgeStyle : floating;
}
inline bool verticalDock(const Profile &p, const std::string &surface)
{
    return surface == "dock" && p.dockEdge != "bottom";
}
inline int crossSize(const Widget &w, bool vertical)
{
    return vertical ? std::clamp(w.w, 32, 216) : std::clamp(w.h, 20, 120);
}
inline int barPixels(const Widget &w, const Display &d, bool width, bool vertical)
{
    const int percent = width ? w.widthPercent : w.heightPercent;
    if (percent)
    {
        const RECT &base = IsRectEmpty(&d.sizingWork) ? d.work : d.sizingWork;
        return std::max(1,MulDiv(width ? widthOf(base) : heightOf(base),percent,100));
    }
    int natural = width ? w.preferredWidth : w.preferredHeight;
    bool fit = width ? w.fitWidth : w.fitHeight;
    int dip = fit && natural > 0 ? natural : width ? w.w : w.h;
    if (width && vertical) dip = std::clamp(dip,32,216);
    if (!width && !fit) dip = std::clamp(dip,20,120);
    return std::max(1,scaled(dip,d.dpi));
}
inline UINT surfaceSide(const Profile &p, const std::string &surface)
{
    if (surface == "top") return ABE_TOP;
    if (p.dockEdge == "left") return ABE_LEFT;
    return p.dockEdge == "right" ? ABE_RIGHT : ABE_BOTTOM;
}
// A bar's own corner radius, or -1 when it follows the widget style (Auto).
inline int ownBarRadius(const Profile &p,const std::string &surface)
{
    if(p.systemCornerRadius>=0)return -1;
    return surface=="top"?p.topBarRadius:surface=="dock"?p.dockRadius:-1;
}
// The corner radius a bar item or shared bar background uses.
inline int barRadius(const Profile &p,const Widget &w,bool backing=false)
{
    if(p.systemCornerRadius>=0)return p.systemCornerRadius;
    const int own=ownBarRadius(p,w.surface);
    if(own>=0)return own;
    return w.hasTheme && !backing?w.theme.radius:p.theme.radius;
}
inline int surfaceRadius(const Profile &p,const std::string &surface)
{
    if(p.systemCornerRadius>=0)return p.systemCornerRadius;
    const int own=ownBarRadius(p,surface);
    return own>=0?own:p.theme.radius;
}
inline int barItemSize(const Profile &p,const std::string &surface)
{
    return surface=="top"?p.topBarItemSize:surface=="dock"?p.dockItemSize:0;
}
// The floating gap between a bar and its screen edge. Attached bars touch the edge.
inline int barEdgeGapDip(const Profile &p,const std::string &surface)
{
    if(surfaceEdgeStyle(p,surface)!="floating")return 0;
    int gap=surface=="top"?p.topBarEdgeGap:p.dockEdgeGap;
    return gap<0?6:gap;
}
inline int barEdgeGap(const Profile &p,const std::string &surface,const Display &d)
{
    return scaled(barEdgeGapDip(p,surface),d.dpi);
}
inline bool customBarGap(const Profile &p,const std::string &surface)
{
    return (surface=="top"?p.topBarEdgeGap:p.dockEdgeGap)>=0;
}
inline int barCrossPixels(const Profile &p,const Widget &w,const Display &d,bool vertical)
{
    // A common item size set for the whole bar replaces each item's own thickness.
    if(int common=barItemSize(p,w.surface))return std::max(1,scaled(common,d.dpi));
    int configured=barPixels(w,d,vertical,vertical);
    if(w.surface!="dock" || !p.matchWindowsTaskbarSize || !d.nativeTaskbarPixels)return configured;
    // A horizontal fit-content card can have several rows. Continue to fit all of them.
    return !vertical && w.fitHeight && w.wrappedBarContent ? std::max(d.nativeTaskbarPixels,configured):d.nativeTaskbarPixels;
}
// Windows can leave zero, one or two physical pixels for its auto-hide hotspot.
// An attached face paints to the monitor boundary. Larger appbar reservations
// and the work area used by regular windows and floating widgets stay intact.
inline int autoHidePaintExtension(const Profile &p,const Display &d,const std::string &surface,RECT area)
{
    const UINT side=surfaceSide(p,surface);
    LONG gap=side==ABE_LEFT?area.left-d.monitor.left:side==ABE_TOP?area.top-d.monitor.top:
             side==ABE_RIGHT?d.monitor.right-area.right:d.monitor.bottom-area.bottom;
    if(d.nativeTaskbarOwned && surface=="dock" && d.nativeTaskbarEdge==side){
        // Reuse only Explorer's own reservation. A larger gap includes another appbar.
        if(gap>0 && (d.nativeTaskbarAutoHide?gap<=2:gap==d.nativeTaskbarPixels))return int(gap);
    }
    if(surfaceEdgeStyle(p,surface)=="floating" || !(d.autoHideEdges&(1u<<side)))return 0;
    return gap==1 || gap==2 ? int(gap):0;
}
inline RECT attachedPaintArea(const Profile &p,const Display &d,const std::string &surface,RECT area)
{
    const int extra=autoHidePaintExtension(p,d,surface,area);
    switch(surfaceSide(p,surface)){
        case ABE_LEFT:area.left-=extra;break;
        case ABE_TOP:area.top-=extra;break;
        case ABE_RIGHT:area.right+=extra;break;
        case ABE_BOTTOM:area.bottom+=extra;break;
    }
    return area;
}
inline RECT shellRevealOverlap(const Profile &p,const Display &d,const Widget &w,RECT screenRect)
{
    RECT overlap{};
    if(!edgeWidget(w) || surfaceEdgeStyle(p,w.surface)=="floating")return overlap;
    const UINT side=surfaceSide(p,w.surface);
    if(!(d.autoHideEdges&(1u<<side)))return overlap;
    RECT strip=d.monitor;
    switch(side){
        case ABE_LEFT:strip.right=strip.left+2;break;
        case ABE_TOP:strip.bottom=strip.top+2;break;
        case ABE_RIGHT:strip.left=strip.right-2;break;
        case ABE_BOTTOM:strip.top=strip.bottom-2;break;
    }
    IntersectRect(&overlap,&strip,&screenRect);
    return overlap;
}
// Bits follow the direction of the bar: left/right on horizontal bars,
// top/bottom on sidebars. Contacts use the physical monitor, not its work area.
inline unsigned meltScreenEnds(const Profile &p,const std::string &surface,const Display &d,const RECT &rect)
{
    if(IsRectEmpty(&rect) || surfaceEdgeStyle(p,surface)!="melt")return 0;
    const UINT side=surfaceSide(p,surface);
    auto touches=[&](UINT edge){
        if(edge!=side && (d.autoHideEdges&(1u<<edge)))return false;
        switch(edge){
            case ABE_TOP:return rect.top==d.monitor.top;
            case ABE_BOTTOM:return rect.bottom==d.monitor.bottom;
            case ABE_LEFT:return rect.left==d.monitor.left;
            default:return rect.right==d.monitor.right;
        }
    };
    if(!touches(side))return 0;
    bool vertical=verticalDock(p,surface);
    return (touches(vertical?ABE_TOP:ABE_LEFT)?1u:0u) | (touches(vertical?ABE_BOTTOM:ABE_RIGHT)?2u:0u);
}
inline unsigned meltCornerEnds(const Profile &p,const Widget &w,const Display &d,const RECT &rect,bool backing=false)
{
    if(!edgeWidget(w) || (!backing && ((w.surface=="dock" && p.dockBackdrop=="continuous") || (w.surface=="top" && p.topBarBackdrop=="continuous"))))return 0;
    return meltScreenEnds(p,w.surface,d,rect);
}
inline int meltReturnPixels(const Profile &p,const Widget &w,const Display &d,const RECT &rect,bool backing=false)
{
    if(!meltCornerEnds(p,w,d,rect,backing))return 0;
    bool vertical=verticalDock(p,w.surface);
    float length=float(vertical?heightOf(rect):widthOf(rect)),depth=float(vertical?widthOf(rect):heightOf(rect));
    int radius=barRadius(p,w,backing);
    float unit=d.dpi/96.f,corner=radius*unit;
    int tail=int(std::ceil(backing?backingShoulder(length,depth,corner,unit):meltShoulder(length,depth,corner,unit)));
    if(w.surface=="dock" && p.matchWindowsTaskbarSize && depth<d.nativeTaskbarPixels)
        tail=std::min(tail,d.nativeTaskbarPixels-int(depth));
    RECT safe=IsRectEmpty(&d.sizingWork)?d.work:d.sizingWork;
    if(d.autoHideEdges&(1u<<ABE_TOP))safe.top=std::max(safe.top,d.monitor.top+2);
    if(d.autoHideEdges&(1u<<ABE_BOTTOM))safe.bottom=std::min(safe.bottom,d.monitor.bottom-2);
    if(d.autoHideEdges&(1u<<ABE_LEFT))safe.left=std::max(safe.left,d.monitor.left+2);
    if(d.autoHideEdges&(1u<<ABE_RIGHT))safe.right=std::min(safe.right,d.monitor.right-2);
    const UINT side=surfaceSide(p,w.surface);
    LONG room=side==ABE_TOP?safe.bottom-rect.bottom:side==ABE_BOTTOM?rect.top-safe.top:
              side==ABE_LEFT?safe.right-rect.right:rect.left-safe.left;
    return room>=tail?tail:0;
}
using ReservedEdges = std::map<std::pair<int, std::string>, RECT>;
struct Placed
{
    const Widget *w;
    size_t monitor;
    RECT rect;
};
inline void arrangeEdge(const Profile &,int,const Display &,const std::string &,const RECT &,std::vector<Placed> &);
inline RECT continuousBand(const Profile &,int,const Display &,const ReservedEdges &,const std::vector<Placed> &,const std::string &);
// The bar's own thickness across its edge. Items thinner than it are centred inside it.
// A configured bar thickness applies when the bar also sets a common item size; otherwise
// each item already carries that thickness itself.
inline int barBandPixels(const Profile &p, int i, const Display &d, const std::string &surface)
{
    bool vertical=verticalDock(p,surface);
    int depth = 0;
    for (const auto &w : p.widgets)
        if (w.surface == surface && onDisplay(w, i, d))
            depth = std::max(depth, barCrossPixels(p,w,d,vertical));
    const int thickness=surface=="top"?p.topBarThickness:surface=="dock"?p.dockThickness:0;
    if(depth && thickness && barItemSize(p,surface))depth=std::max(depth,scaled(thickness,d.dpi));
    return depth;
}
inline int edgeBandSize(const Profile &p, int i, const Display &d, const std::string &surface)
{
    bool vertical=verticalDock(p,surface);
    int depth = barBandPixels(p,i,d,surface);
    const auto base=attachedPaintArea(p,d,surface,IsRectEmpty(&d.sizingWork)?d.work:d.sizingWork);
    int available=vertical?widthOf(base):heightOf(base);
    if(!depth)return 0;
    return std::clamp(depth+scaled(2*barEdgeGapDip(p,surface),d.dpi),1,std::max(available,1));
}
inline RECT edgeArea(const Profile &p, int i, const Display &d, const std::string &surface,
                     const ReservedEdges &reserved)
{
    auto band = reserved.find({i, surface});
    RECT area=attachedPaintArea(p,d,surface,band==reserved.end()?d.work:band->second);
    if (verticalDock(p, surface))
    {
        auto top = reserved.find({i, "top"});
        int depth = edgeBandSize(p,i,d,"top");
        RECT upper=attachedPaintArea(p,d,"top",top==reserved.end()?d.work:top->second);
        LONG clear=top==reserved.end() ? (depth?upper.top+depth+scaled(2,d.dpi):d.work.top)
                                       : top->second.bottom+scaled(2,d.dpi);
        if(depth && p.topBarEdgeStyle=="melt"){
            unsigned wall=p.dockEdge=="left"?1u:2u;
            if(meltScreenEnds(p,"top",d,upper)&wall){
                std::vector<Placed> items;
                arrangeEdge(p,i,d,"top",upper,items);
                if(p.topBarBackdrop=="continuous" && !items.empty()){
                    const auto band=continuousBand(p,i,d,reserved,items,"top");
                    const auto &widget=*items.front().w;
                    if(meltCornerEnds(p,widget,d,band,true)&wall)
                        clear=std::max(clear,band.bottom+meltReturnPixels(p,widget,d,band,true)+scaled(2,d.dpi));
                }else for(const auto &item:items){
                    if(meltCornerEnds(p,*item.w,d,item.rect)&wall)
                        clear=std::max(clear,item.rect.bottom+meltReturnPixels(p,*item.w,d,item.rect)+scaled(2,d.dpi));
                }
            }
        }
        area.top = std::min(area.bottom, std::max(area.top, clear));
    }
    return area;
}
inline bool continuousItem(const Profile &p,const Widget &w)
{
    return (w.surface=="dock" && p.dockBackdrop=="continuous") || (w.surface=="top" && p.topBarBackdrop=="continuous");
}
inline RECT continuousBand(const Profile &p,int screen,const Display &display,const ReservedEdges &reserved,
                           const std::vector<Placed> &items,const std::string &surface="dock")
{
    RECT bounds{};
    if((surface=="top"?p.topBarBackdrop:p.dockBackdrop)!="continuous")return bounds;
    for(const auto &item:items)
        if(item.monitor==size_t(screen) && item.w->surface==surface)UnionRect(&bounds,&bounds,&item.rect);
    if(IsRectEmpty(&bounds))return bounds;
    auto area=edgeArea(p,screen,display,surface,reserved);
    bool side=verticalDock(p,surface);
    int margin=surfaceEdgeStyle(p,surface)=="floating"?scaled(6,display.dpi):0;
    // With a common item size the shared backing spans the bar's full thickness, so
    // smaller items sit centred inside it.
    if(barItemSize(p,surface)){
        const int inset=barEdgeGap(p,surface,display),band=barBandPixels(p,screen,display,surface);
        const UINT edge=surfaceSide(p,surface);
        if(edge==ABE_BOTTOM){bounds.bottom=std::max<LONG>(bounds.bottom,area.bottom-inset);bounds.top=std::min<LONG>(bounds.top,area.bottom-inset-band);}
        else if(edge==ABE_TOP){bounds.top=std::min<LONG>(bounds.top,area.top+inset);bounds.bottom=std::max<LONG>(bounds.bottom,area.top+inset+band);}
        else if(edge==ABE_LEFT){bounds.left=std::min<LONG>(bounds.left,area.left+inset);bounds.right=std::max<LONG>(bounds.right,area.left+inset+band);}
        else{bounds.right=std::max<LONG>(bounds.right,area.right-inset);bounds.left=std::min<LONG>(bounds.left,area.right-inset-band);}
    }
    if(side){
        margin=std::min(margin,(heightOf(area)-1)/2);
        bounds.top=area.top+margin;bounds.bottom=area.bottom-margin;
    }else{
        // The island can displace every top item inward. Keep its shared
        // backing attached to the configured edge even in that layout.
        if(surface=="top")bounds.top=std::min<LONG>(bounds.top,area.top+std::min(margin,heightOf(area)-1));
        margin=std::min(margin,(widthOf(area)-1)/2);
        bounds.left=area.left+margin;bounds.right=area.right-margin;
    }
    return bounds;
}
// True when a floating bottom dock shares the screen edge with Explorer's taskbar and an item fits
// inside the taskbar's band. Such items are centered on that band instead of floating above it.
inline bool nativeLine(const Profile &p,const std::string &surface,const Display &d,const RECT &work,int inset,bool vertical,int depth)
{
    return inset && surface=="dock" && !vertical && d.nativeTaskbarEdge==ABE_BOTTOM && d.nativeTaskbarPixels>0 &&
           depth<=d.nativeTaskbarPixels && work.bottom>=d.monitor.bottom;
}
inline void arrangeEdge(const Profile &p,int i,const Display &d,const std::string &surface,const RECT &work,std::vector<Placed> &out)
{
    if(IsRectEmpty(&work))return;
    int margin=scaled(6,d.dpi),gap=scaled(2,d.dpi);
    const bool vertical = verticalDock(p, surface);
    const int inset = barEdgeGap(p,surface,d);
    const int band = barBandPixels(p,i,d,surface);
    auto along = [&](const Widget &w) {
        return barPixels(w,d,!vertical,vertical);
    };
    std::vector<const Widget *> slots[3];
    int total[3]{};
    bool fullSpan = false;
    const bool sharedMelt=(surface=="top"?p.topBarBackdrop:p.dockBackdrop)=="continuous" && surfaceEdgeStyle(p,surface)=="melt";
    int backingDepth=0;
    for (auto &w : p.widgets)
    {
        if (!onDisplay(w, i, d) || w.surface != surface)
            continue;
        int g = w.group == "left" ? 0 : w.group == "center" ? 1 : 2;
        slots[g].push_back(&w);
        if(sharedMelt)backingDepth=std::max(backingDepth,barCrossPixels(p,w,d,vertical));
        fullSpan |= (vertical ? w.heightPercent : w.widthPercent)==100;
        total[g] += along(w) + gap;
    }
    int start = vertical ? work.top : work.left, end = vertical ? work.bottom : work.right;
    int outer=fullSpan && !inset ? 0 : margin;
    if(sharedMelt && backingDepth>0){
        float depth=float(std::min(backingDepth,int(vertical?widthOf(work):heightOf(work))));
        float unit=d.dpi/96.f,corner=surfaceRadius(p,surface)*unit,length=float(end-start);
        float shoulder=backingShoulder(length,depth,corner,unit);
        float radius=exposedCornerRadius(length,depth,corner,shoulder);
        // The outermost active fill is four DIPs from the exposed rim.
        // Reserve the curved ends once for the entire row, including 100% items.
        outer=std::max(outer,int(std::ceil(edgeEndInset(std::max(0.f,depth-scaled(4,d.dpi)),depth,shoulder,radius))));
    }
    outer=std::min(outer,(end-start-1)/2);
    unsigned seats=sharedMelt?0:meltScreenEnds(p,surface,d,work);
    int startInset=(seats&1)?0:outer,endInset=(seats&2)?0:outer;
    int usable = std::max(1, end - start - startInset - endInset);
    int slotGap = gap;
    std::map<const Widget *,int> fitted;
    size_t count = slots[0].size() + slots[1].size() + slots[2].size();
    auto priority = [&](const Widget &w) {
        // Percent items are explicitly flexible and give way first, so a full-length strip
        // leaves fitted and fixed neighbors their natural size.
        if ((vertical ? w.heightPercent : w.widthPercent) && !(vertical ? w.fitHeight : w.fitWidth)) return 0;
        return (vertical ? w.fitHeight : w.fitWidth) ? 1 : 2;
    };
    bool flexible = false;
    for (const auto &group : slots)
        for (auto *widget : group) flexible |= priority(*widget) < 2;
    if (flexible)
    {
        slotGap = std::min(gap,std::max(0,(usable-int(count))/std::max(1,int(count)-1)));
        int excess = slotGap * (int(count)-1) - usable;
        for (const auto &group : slots)
            for (auto *widget : group) excess += fitted[widget] = along(*widget);
        for (int level = 0; excess > 0 && level < 3; ++level)
        {
            int room = 0;
            for (const auto &entry : fitted)
                if (priority(*entry.first) == level) room += entry.second-1;
            if (!room) continue;
            int reduce = std::min(excess,room);
            int consumed = 0, previous = 0;
            for (const auto &group : slots)
                for (auto *widget : group)
                    if (priority(*widget) == level)
                    {
                        consumed += fitted[widget]-1;
                        int next = int(int64_t(consumed)*reduce/room);
                        fitted[widget] -= next-previous;
                        previous = next;
                    }
            excess -= reduce;
        }
        for (int g=0; g<3; ++g)
        {
            total[g]=0;
            for (auto *widget : slots[g]) total[g]+=fitted[widget]+slotGap;
        }
    }
    int sum = 0;
    for (int g = 0; g < 3; g++)
        if (total[g])
        {
            total[g] -= slotGap;
            sum += total[g] + slotGap;
        }
    if (flexible && sum) sum -= slotGap;
    double scale = sum > usable ? double(usable) / sum : 1.;
    for (auto &n : total)
        n = int(n * scale);
    int left = start + startInset, right = end - endInset;
    int starts[] = {left, 0, right - total[2]};
    starts[1] = int(at((start + end - total[1]) / 2, left + total[0] + (total[0] ? slotGap : 0),
                       starts[2] - (total[2] ? slotGap : 0) - total[1]));
    for (int g = 0; g < 3; g++)
    {
        int x = starts[g];
        for (auto *w : slots[g])
        {
            if (x >= end)
                break;
            int length = std::clamp(int((flexible ? fitted[w] : along(*w)) * scale), 1, end - x);
            // Rounding several compressed siblings can otherwise leave the final
            // right-group item one or two pixels short of the physical edge.
            if(g==2 && (seats&2) && w==slots[2].back())length=end-x;
            int crossSpan = vertical ? widthOf(work) : heightOf(work);
            int offset = std::min(inset, crossSpan - 1);
            int natural = barCrossPixels(p,*w,d,vertical);
            // Centre floating items thinner than the bar across it rather than seating them on
            // the edge. Flush and melt items keep touching the screen edge their shape attaches to.
            if(band>natural && surfaceEdgeStyle(p,surface)=="floating")offset=std::min(offset+(band-natural)/2,crossSpan-1);
            int depth = std::min(natural, crossSpan - offset);
            // A floating bottom dock sits on Windows' taskbar line: each item is centered on the band
            // that Explorer's taskbar occupies, so the dock and the revealed taskbar line up exactly.
            // An explicit gap from the screen edge takes precedence.
            if(p.dockOnTaskbarLine && !customBarGap(p,surface) && nativeLine(p,surface,d,work,inset,vertical,natural)){
                depth=std::min(barCrossPixels(p,*w,d,vertical),crossSpan);
                offset=(d.nativeTaskbarPixels-depth)/2;
            }
            RECT rect;
            if (vertical)
            {
                int side = p.dockEdge == "left" ? work.left + offset : work.right - offset - depth;
                rect = {side, x, side + depth, x + length};
            }
            else
            {
                int y = w->surface == "top" ? work.top + offset : work.bottom - offset - depth;
                rect = {x, y, x + length, y + depth};
            }
            if(surface=="dock" && p.matchWindowsTaskbarSize && d.nativeTaskbarPixels==depth &&
               p.dockEdgeStyle=="melt" && meltScreenEnds(p,surface,d,sharedMelt?work:rect)){
                // The corner return projects beyond the filled row. Include it in
                // Explorer's measured outer thickness before sizing the common face.
                const int corner=sharedMelt?surfaceRadius(p,surface):barRadius(p,*w);
                const float unit=d.dpi/96.f;
                const float extent=float(sharedMelt?end-start:length);
                const int tail=int(std::floor(sharedMelt?
                    std::min({12*unit,corner*unit,extent/6,depth/4.f}):
                    std::min({10*unit,corner*unit,extent/8,depth/5.f})));
                if(p.dockEdge=="bottom")rect.top+=tail;
                else if(p.dockEdge=="left")rect.right-=tail;
                else rect.left+=tail;
            }
            out.push_back({w, size_t(i), rect});
            x += length + int(slotGap * scale);
        }
    }
}
inline std::vector<Placed> arrange(const Profile &p, const std::vector<Display> &ds,
                                   const ReservedEdges &reserved = {})
{
    std::vector<Placed> out;
    for (int i=0; i<int(ds.size()); ++i)
    {
        const auto &d=ds[i];
        for(const auto *surface:{"top","dock"})
            arrangeEdge(p,i,d,surface,edgeArea(p,i,d,surface,reserved),out);
        for(const std::string surface:{"top","dock"})if((surface=="top"?p.topBarBackdrop:p.dockBackdrop)=="continuous"){
            const RECT band=continuousBand(p,i,d,reserved,out,surface);
            for(auto &item:out)if(item.monitor==size_t(i) && item.w->surface==surface){
                if(verticalDock(p,surface))
                    OffsetRect(&item.rect,band.left+(widthOf(band)-widthOf(item.rect))/2-item.rect.left,0);
                else {
                    LONG y=band.top+(heightOf(band)-heightOf(item.rect))/2;
                    if(surface=="top")y=std::max(y,item.rect.top);
                    OffsetRect(&item.rect,0,y-item.rect.top);
                }
            }
        }
        for (auto &w : p.widgets)
            if (onDisplay(w, i, d) && !edgeWidget(w))
            {
                RECT work = freePlacementArea(w.positionReference, d);
                auto size=freeSize(w,work,d.dpi);
                int ww = std::min(widthOf(work), scaled(size.cx, d.dpi)),
                    h = std::min(heightOf(work), scaled(size.cy, d.dpi));
                int x = work.left + freeWidgetOffset(w.x, size.cx, widthOf(work), d.dpi);
                int y = work.top + freeWidgetOffset(w.y, size.cy, heightOf(work), d.dpi);
                out.push_back({&w, size_t(i), {x, y, x + ww, y + h}});
            }
    }
    return out;
}
inline std::set<std::string> neededSensors(const std::vector<std::string> &types)
{
    std::set<std::string> s;
    for (auto &t : types)
    {
        if (t == "cpu" || t == "cores" || t == "system")
            s.insert("cpu");
        if (t == "memory" || t == "system")
            s.insert("memory");
        if (t == "gpu" || t == "disk" || t == "network")
            s.insert(t);
    }
    return s;
}
inline bool fullyCovered(RECT widget, const std::vector<RECT> &opaque)
{
    HRGN visible = CreateRectRgnIndirect(&widget);
    if (!visible)
        return false;
    for (auto r : opaque)
    {
        HRGN cover = CreateRectRgnIndirect(&r);
        int result = CombineRgn(visible, visible, cover, RGN_DIFF);
        DeleteObject(cover);
        if (result == NULLREGION)
        {
            DeleteObject(visible);
            return true;
        }
    }
    DeleteObject(visible);
    return false;
}
