using System;
using System.IO;
using System.Linq;
using System.Text;
using System.Globalization;
using System.Collections;
using System.Collections.Generic;
using System.Text.RegularExpressions;
using System.Web.Script.Serialization;
using Json = System.Collections.Generic.Dictionary<string, object>;

namespace DesktopStudio
{
    internal sealed partial class Format
    {
        internal static string S(Json obj, string key, string fallback = "")
        {
            object value;
            return obj.TryGetValue(key, out value) && value is string ? (string)value : fallback;
        }
        internal static int N(Json obj, string key, int fallback)
        {
            object value;
            return obj.TryGetValue(key, out value) && value is int ? (int)value : fallback;
        }
        internal static bool B(Json obj, string key, bool fallback)
        {
            object value;
            return obj.TryGetValue(key, out value) && value is bool ? (bool)value : fallback;
        }
        internal static Json Theme(Json layout) { return (Json)layout["theme"]; }
        internal static IList Widgets(Json layout) { return (IList)layout["widgets"]; }
        internal static IEnumerable<Json> Each(Json layout) { return Widgets(layout).Cast<Json>(); }
        internal static bool StartsReplacementDock(Json layout)
        {
            return B(layout,"hideWindowsTaskbar",false) &&
                Each(layout).Any(w=>S(w,"surface")=="dock" && B(w,"enabled",true));
        }
        internal static readonly string[] Surfaces = { "top", "dock", "desktop", "floating", "pinned" };
        internal static readonly string[] SurfaceNames = { "Top bar", "Custom dock", "Desktop", "Floating window", "Always on top" };
        internal static readonly string[] EdgeStyles = { "floating", "flush", "melt" };
        internal static readonly string[] DockEdges = { "bottom", "left", "right" };
        internal static string Edge(Json layout,string surface)
        {
            return surface=="dock"?S(layout,"dockEdge","bottom"):"top";
        }
        internal static string EdgeStyle(Json layout,string surface)
        {
            return IsBar(surface)?S(layout,surface=="dock"?"dockEdgeStyle":"topBarEdgeStyle","floating"):"floating";
        }
        internal static bool Vertical(string edge){return edge=="left"||edge=="right";}
        internal static string BarBackdropKey(string surface){return surface=="top"?"topBarBackdrop":"dockBackdrop";}
        internal static string BarOpacityKey(string surface){return surface=="top"?"topBarOpacity":"dockOpacity";}
        internal static string BarMaterialOpacityKey(string surface){return surface=="top"?"topBarMaterialOpacity":"dockMaterialOpacity";}
        internal static string BarBlurKey(string surface){return surface=="top"?"topBarBlur":"dockBlur";}
        internal static int BarMaterialOpacity(Json layout,string surface)
        {
            int lookOpacity=OneBar(layout,surface)?N(layout,BarOpacityKey(surface),100):100;
            object value;
            return layout.TryGetValue(BarMaterialOpacityKey(surface),out value)?Convert.ToInt32(value):lookOpacity;
        }
        internal static bool OneBar(Json layout,string surface){return IsBar(surface) && S(layout,BarBackdropKey(surface),"islands")=="continuous";}
        internal static readonly string[] Groups = { "left", "center", "right" };
        internal static readonly string[] Presets = { "Aether Glass", "Minimal Windows", "Hardware Dashboard" };
        internal static readonly string[] PresetBlurbs = {
            "Frosted top islands, floating dock, Dynamic Island and joined bento cards",
            "A frosted top bar beside the Windows taskbar",
            "A floating dock and joined live hardware telemetry"
        };
        internal static readonly string[] TaskbarChoices = { "dock", "windows" };
        internal static readonly string[,] Items = {
            {"clock","Clock","Essentials"},{"date","Date","Essentials"},{"activeWindow","Active window","Essentials"},
            {"launcher","Launcher","Essentials"},{"startMenu","Start menu","Essentials"},{"tasks","Running apps","Essentials"},{"notifications","Notification center","Essentials"},{"brightness","Brightness","Essentials"},{"lockKeys","Lock keys and language","Essentials"},{"spacer","Spacer","Essentials"},{"note","Sticky note","Essentials"},{"tray","System tray","Essentials"},{"systemArea","System area","Essentials"},{"uptime","System uptime","Hardware"},
            {"system","System overview","Hardware"},{"cores","CPU core grid","Hardware"},{"cpu","CPU usage","Hardware"},
            {"memory","Memory","Hardware"},{"gpu","Graphics","Hardware"},{"disk","Disk activity","Hardware"},
            {"network","Network","Hardware"},{"storage","Storage","Hardware"},{"battery","Battery","Hardware"},{"batteryRate","Battery drain","Hardware"},{"fans","Fans","Hardware"},
            {"bluetooth","Bluetooth","Connectivity"},{"wifi","Wi-Fi","Connectivity"},{"microphone","Microphone","Connectivity"},{"vpn","VPN status","Connectivity"},{"privacy","Camera and mic in use","Connectivity"},{"nowPlaying","Now playing","Media"},
            {"lyrics","Live lyrics","Media"},{"mediaProgress","Playback progress","Media"},{"visualizer","Visualizer","Media"},{"volume","Volume","Media"}
        };
        internal static string Label(string type)
        {
            if (type == "combo") return "Combined";
            for (int i = 0; i < Items.GetLength(0); i++) if (Items[i,0] == type) return Items[i,1];
            return type;
        }
        internal static bool IsBar(string surface) { return surface == "top" || surface == "dock"; }
        internal static readonly string[] SizeModes={"fixed","content","percent"};
        internal static readonly string[] TaskButtonStyles={"icon-label","icon","label"};
        internal static readonly string[] TaskLabelAlignments={"center","left","right"};
        // Whose windows a taskbar shows: its display plus displays without a taskbar, its display only, or all.
        internal static readonly string[] TaskWindowScopes={"auto","display","all"};
        internal static readonly string[] TaskIndicators={"underline","dot","none"};
        internal static readonly string[] TaskMenuDetails={"titles","status"};
        internal static readonly string[] TaskMenuDensities={"comfortable","compact"};
        static void CheckTaskOption(Json widget,string key,string[] options)
        {
            if(widget.ContainsKey(key) && !options.Contains(S(widget,key)))throw new FormatException("Unknown "+key+" value.");
        }
        // Running apps fill the bar length left by their neighbors: width on a top or bottom bar,
        // height on a side dock. The other axis fits its buttons.
        internal static void FillBarLength(Json widget,Json layout)
        {
            bool side=Format.S(widget,"surface")=="dock" && Vertical(Edge(layout,"dock"));
            widget[side?"barHeightMode":"barWidthMode"]="percent";widget[side?"barHeightPercent":"barWidthPercent"]=100;
            widget[side?"barWidthMode":"barHeightMode"]="content";
        }
        // Moving the dock between a horizontal and a side edge turns the bar. Swap each dock item's
        // length and thickness so a full-length strip stays full length and fitted items stay fitted.
        internal static void TurnDockItems(Json layout,string previousEdge,string nextEdge)
        {
            if(Vertical(previousEdge)==Vertical(nextEdge))return;
            foreach(var w in Each(layout).Where(w=>S(w,"surface")=="dock")){
                foreach(var pair in new[]{new[]{"barWidthMode","barHeightMode"},new[]{"barWidthPercent","barHeightPercent"},new[]{"width","height"}}){
                    object a,b;bool hasA=w.TryGetValue(pair[0],out a),hasB=w.TryGetValue(pair[1],out b);
                    w.Remove(pair[0]);w.Remove(pair[1]);
                    if(hasA)w[pair[1]]=a;
                    if(hasB)w[pair[0]]=b;
                }
            }
        }
        internal static void DockTurnSelfTest()
        {
            var layout=Preset(Presets[0]);
            var running=Each(layout).First(w=>S(w,"type")=="tasks");
            if(S(running,"barWidthMode")!="percent" || N(running,"barWidthPercent",0)!=100 || S(running,"barHeightMode")!="content")
                throw new InvalidOperationException("Running apps must fill the default dock.");
            var dockItem=Each(layout).First(w=>S(w,"surface")=="dock" && S(w,"type")!="tasks");
            int itemWidth=N(dockItem,"width",0),itemHeight=N(dockItem,"height",0);
            TurnDockItems(layout,"bottom","left");layout["dockEdge"]="left";
            if(S(running,"barHeightMode")!="percent" || N(running,"barHeightPercent",0)!=100 || S(running,"barWidthMode")!="content" ||
               running.ContainsKey("barWidthPercent") || N(dockItem,"width",0)!=itemHeight || N(dockItem,"height",0)!=itemWidth)
                throw new InvalidOperationException("A side dock must turn its items.");
            Parse(JsonText(layout));
            TurnDockItems(layout,"left","right");
            if(S(running,"barHeightMode")!="percent")throw new InvalidOperationException("Moving between side edges must not turn items.");
            TurnDockItems(layout,"right","bottom");layout["dockEdge"]="bottom";
            if(S(running,"barWidthMode")!="percent" || N(running,"barWidthPercent",0)!=100)throw new InvalidOperationException("Returning to the bottom must restore the strip.");
            var added=Widget("tasks","dock","center",200,40);FillBarLength(added,layout);
            if(S(added,"barWidthMode")!="percent")throw new InvalidOperationException("A new strip on a bottom dock fills its width.");
            layout["dockEdge"]="left";FillBarLength(added,new Json(layout));
            if(S(added,"barHeightMode")!="percent" || S(added,"barWidthMode")!="content")throw new InvalidOperationException("A new strip on a side dock fills its height.");
        }
        internal static Json Widget(string type, string surface, string group, int width, int height, int x = 32, int y = 80)
        {
            var widget=new Json { {"id",type + "-" + Guid.NewGuid().ToString("N").Substring(0,8)}, {"type",type},{"surface",surface},{"group",group},{"x",x},{"y",y},{"width",width},{"height",height},{"monitor",0},{"enabled",true} };
            if(type=="system")widget["systemCores"]="physical";
            if(type=="tasks") {widget["barWidthMode"]="content";widget["barHeightMode"]="content";}
            return widget;
        }
        internal static Json Preset(string name)
        {
            var list = new ArrayList();
            if (name == Presets[0]) {
                var theme = Skin("Aether");
                theme["backgroundOpacity"] = 74;
                theme["backdropBlur"] = true;

                // Top bar: frosted floating islands framing the top-center Dynamic Island.
                var activeWin = Widget("activeWindow","top","left",180,36);
                activeWin["barWidthMode"]="content";activeWin["activeText"]="app";activeWin["appIconMode"]="app";
                list.Add(activeWin);

                var topMedia = Widget("nowPlaying","top","left",220,36);
                topMedia["barWidthMode"]="content";topMedia["mediaBarControls"]=true;topMedia["mediaProgress"]=false;
                list.Add(topMedia);

                var sysPill = Widget("combo","top","right",160,36);
                sysPill["parts"]=new[]{"cpu","memory"};sysPill["iconPart"]=0;sysPill["iconPlacement"]="left";
                sysPill["barWidthMode"]="content";
                list.Add(sysPill);

                var wifi = Widget("wifi","top","right",120,36);
                wifi["barWidthMode"]="content";
                list.Add(wifi);

                var topDate = Widget("date","top","right",130,36);
                topDate["dateFormat"]="weekday";topDate["barWidthMode"]="content";
                list.Add(topDate);

                // Bottom dock: frosted continuous floating dock replacing the Windows taskbar.
                var start = Widget("startMenu","dock","left",44,44);
                start["showLabel"]=false;start["barWidthMode"]="content";
                list.Add(start);

                var running = Widget("tasks","dock","center",360,44);
                running["barWidthMode"]="percent";running["barWidthPercent"]=100;running["barHeightMode"]="content";
                running["taskButtonStyle"]="icon-label";running["taskIndicator"]="underline";
                running["taskIconSize"]=20;running["taskButtonMaxWidth"]=168;
                list.Add(running);

                var sysArea = Widget("systemArea","dock","right",220,44);
                sysArea["barWidthMode"]="content";
                list.Add(sysArea);

                var notif = Widget("notifications","dock","right",40,44);
                notif["showLabel"]=false;notif["barWidthMode"]="content";
                list.Add(notif);

                // Desktop bento Cluster 1: Time + Now Playing (joined at y=224).
                var deskClock = Widget("clock","desktop","left",352,152,36,72);
                deskClock["style"]="digital";deskClock["clockShowDate"]=true;
                list.Add(deskClock);

                var deskMedia = Widget("nowPlaying","desktop","left",352,128,36,224);
                deskMedia["mediaArtwork"]=true;deskMedia["mediaControls"]=true;deskMedia["mediaProgress"]=true;
                list.Add(deskMedia);

                // Desktop bento Cluster 2: System Overview + Network / Storage (joined at y=510 and x=212).
                list.Add(Widget("system","desktop","left",352,144,36,366));

                var net = Widget("network","desktop","left",176,86,36,510);
                net["networkValue"]="both";
                list.Add(net);

                var drive = Widget("storage","desktop","left",176,86,212,510);
                drive["storageDrive"]="system";
                list.Add(drive);

                return new Json {
                    {"version",1},{"name",name},{"reserveEdge",true},
                    {"hideWindowsTaskbar",true},{"matchWindowsTaskbarSize",true},
                    {"topBarEdgeStyle","floating"},{"topBarBackdrop","islands"},
                    {"topBarMaterialOpacity",74},{"topBarBlur",true},{"topBarRadius",16},{"topBarEdgeGap",8},{"topBarThickness",36},
                    {"dockEdgeStyle","floating"},{"dockEdge","bottom"},{"dockBackdrop","continuous"},
                    {"dockOpacity",76},{"dockMaterialOpacity",76},{"dockBlur",true},{"dockRadius",18},{"dockEdgeGap",8},{"dockThickness",48},
                    {"highlightBlur",true},
                    {"dynamicIsland", new Json {
                        {"enabled",true},{"volume",true},{"brightness",true},{"notifications",true},
                        {"replaceNativeOsd",true},{"expandOnHover",true},
                        {"dashboard", new Json { {"zone","pill"},{"size","medium"} }}
                    }},
                    {"shellPanels", new Json {
                        {"start", new Json {
                            {"host","studio"},{"sections",new[]{"search","pins","recent","power"}},
                            {"position","bottom"},{"align","center"},{"width",600},{"maxHeight",680},
                            {"radius",18},{"spacing",16},{"columns",6},{"appGrid",false},
                            {"showIcons",true},{"iconSize",24},{"recentCount",4},
                            {"blur",true},{"opacity",74},{"animate",true},{"showHeader",false},{"gap",8},{"windowsKey",true}
                        }},
                        {"control", new Json { {"blur",true},{"opacity",74},{"radius",18},{"hotkey",true},{"fromIcons",true} }},
                        {"tray", new Json { {"blur",true},{"opacity",74},{"radius",16} }}
                    }},
                    {"theme",theme},{"widgets",list}
                };
            }

            if (name == Presets[1]) {
                var theme = Skin("Smoke");
                theme["backgroundOpacity"] = 76;
                theme["backdropBlur"] = true;
                var activeWin = Widget("activeWindow","top","left",204,36);
                activeWin["barWidthMode"]="content";
                list.Add(activeWin);
                var topDate = Widget("date","top","center",156,36);
                topDate["barWidthMode"]="content";
                list.Add(topDate);
                var topVol = Widget("volume","top","right",92,36);
                topVol["barWidthMode"]="content";
                list.Add(topVol);
                list.Add(Widget("clock","top","right",108,36));
                list.Add(Widget("clock","desktop","left",352,152,36,72));
                return new Json {
                    {"version",1},{"name",name},{"reserveEdge",true},
                    {"topBarEdgeStyle","floating"},{"topBarBackdrop","continuous"},
                    {"topBarOpacity",76},{"topBarMaterialOpacity",76},{"topBarBlur",true},{"topBarRadius",16},{"topBarEdgeGap",8},{"topBarThickness",36},
                    {"hideWindowsTaskbar",false},{"matchWindowsTaskbarSize",false},
                    {"dockEdgeStyle","floating"},{"dockEdge","bottom"},{"theme",theme},{"widgets",list}
                };
            }

            var hwTheme = Skin("Inkline");
            hwTheme["backgroundOpacity"] = 80;
            hwTheme["backdropBlur"] = true;
            list.Add(Widget("activeWindow","top","left",204,36));
            list.Add(Widget("date","top","center",156,36));
            list.Add(Widget("clock","top","right",108,36));
            var hwStart = Widget("startMenu","dock","left",44,44);
            hwStart["showLabel"]=false;hwStart["barWidthMode"]="content";
            list.Add(hwStart);
            var hwRunning = Widget("tasks","dock","center",360,44);
            hwRunning["barWidthMode"]="percent";hwRunning["barWidthPercent"]=100;hwRunning["barHeightMode"]="content";
            list.Add(hwRunning);
            var hwSys = Widget("systemArea","dock","right",220,44);
            hwSys["barWidthMode"]="content";
            list.Add(hwSys);
            var hwNotif = Widget("notifications","dock","right",40,44);
            hwNotif["showLabel"]=false;hwNotif["barWidthMode"]="content";
            list.Add(hwNotif);
            list.Add(Widget("cores","desktop","left",320,176,36,72));
            list.Add(Widget("gpu","desktop","left",320,116,36,248));
            list.Add(Widget("memory","desktop","left",232,100,372,72));
            list.Add(Widget("network","desktop","left",232,100,372,172));
            list.Add(Widget("storage","desktop","left",232,92,372,272));
            return new Json {
                {"version",1},{"name",name},{"reserveEdge",true},
                {"topBarEdgeStyle","floating"},{"topBarBlur",true},{"topBarMaterialOpacity",80},
                {"hideWindowsTaskbar",true},{"matchWindowsTaskbarSize",true},
                {"dockEdgeStyle","floating"},{"dockEdge","bottom"},{"dockBlur",true},{"dockMaterialOpacity",80},
                {"theme",hwTheme},{"widgets",list}
            };
        }
        internal static Json Parse(string source)
        {
            // The runtime and Addons read at most 1 MiB; Studio must not save a profile they refuse.
            if (source.Length > 1048576 || System.Text.Encoding.UTF8.GetByteCount(source) > 1048576) throw new FormatException("A layout can contain up to 1 MB.");
            var serializer = new JavaScriptSerializer();
            Json obj = serializer.DeserializeObject(source) as Json;
            if (obj == null || N(obj,"version",0) != 1 || String.IsNullOrWhiteSpace(S(obj,"name"))) throw new FormatException("Expected a version 1 layout with a name.");
            foreach(string key in new[]{"hideWindowsTaskbar","matchWindowsTaskbarSize"})
                if(obj.ContainsKey(key) && !(obj[key] is bool))throw new FormatException("Invalid taskbar setting "+key+".");
            // The first-run choice between the dock and the Windows taskbar (Studio's welcome banner).
            if(obj.ContainsKey("taskbarChoice") && !TaskbarChoices.Contains(S(obj,"taskbarChoice")))throw new FormatException("taskbarChoice must be dock or windows.");
            var theme = obj.ContainsKey("theme") ? obj["theme"] as Json : null;
            if (theme == null) throw new FormatException("The theme is missing.");
            foreach (string key in new[]{"background","panel","text","muted","border"})
                if (!Regex.IsMatch(S(theme,key), "^#[0-9a-fA-F]{6}$")) throw new FormatException("Invalid theme color " + key + ".");
            if (N(theme,"radius",-1) < 0 || N(theme,"radius",-1) > 64 || String.IsNullOrWhiteSpace(S(theme,"font"))) throw new FormatException("Invalid theme font or corner radius.");
            foreach(string key in new[]{"topBarEdgeStyle","dockEdgeStyle"})
                if(obj.ContainsKey(key)&&!EdgeStyles.Contains(S(obj,key)))throw new FormatException("Unknown edge style for "+key+".");
            if(obj.ContainsKey("dockEdge")&&!DockEdges.Contains(S(obj,"dockEdge")))throw new FormatException("Choose the bottom, left or right edge for the dock.");
            foreach(string surface in new[]{"top","dock"}){
                string backdrop=BarBackdropKey(surface),opacity=BarOpacityKey(surface),blur=BarBlurKey(surface);
                if(!new[]{"islands","continuous"}.Contains(S(obj,backdrop,"islands")) || (obj.ContainsKey(backdrop) && !(obj[backdrop] is string)))throw new FormatException("Choose a background for the "+surface+" bar.");
                if(obj.ContainsKey(opacity) && (!(obj[opacity] is int) || (int)obj[opacity]<0 || (int)obj[opacity]>100))throw new FormatException("Bar opacity must be a whole percentage from 0 to 100.");
                ValidateOpacity(obj,BarMaterialOpacityKey(surface));
                if(obj.ContainsKey(blur) && !(obj[blur] is bool))throw new FormatException("Bar blur must be on or off.");
            }
            ValidatePanelSettings(obj);
            DragSnapping(obj);
            IslandPreferences.Validate(obj);
            WallpaperSettings.Validate(obj);
            BarThickness.Validate(obj);
            BarSpacing.Validate(obj);
            LidFoldSettings.Validate(obj);
            GpuSettings.Validate(obj);
            DesktopSwitchSettings.Validate(obj);
            ValidateStyle(theme);
            UpgradePresetColors(theme);
            IList list = obj.ContainsKey("widgets") ? obj["widgets"] as IList : null;
            if (list == null || list.Count > 250) throw new FormatException("Expected a list of up to 250 widgets.");
            var ids = new HashSet<string>(StringComparer.Ordinal);
            foreach (var item in list) {
                var w = item as Json;
                if (w == null || String.IsNullOrWhiteSpace(S(w,"id")) || !ids.Add(S(w,"id"))) throw new FormatException("Every widget needs a unique ID.");
                if (String.IsNullOrWhiteSpace(S(w,"type")) || !Surfaces.Contains(S(w,"surface")) || !Groups.Contains(S(w,"group"))) throw new FormatException("A widget has an invalid type, surface, or group.");
                SnapReference(w,"positionReference","work");
                if (w.ContainsKey("theme")) {
                    var local = w["theme"] as Json;
                    if (local == null) throw new FormatException("A widget theme must be a JSON object.");
                    ValidateStyle(local);
                    UpgradePresetColors(local);
                }
                if (w.ContainsKey("finish") && !Finishes.Contains(S(w,"finish"))) throw new FormatException("Unknown widget finish.");
                ValidateWidgetContent(w);
                ValidateCombined(w);
                foreach(string key in new[]{"animate","allowDrag"})if(w.ContainsKey(key) && !(w[key] is bool))throw new FormatException("Invalid "+key+".");
                if(w.ContainsKey("hoverExpansion") && !new[]{"off","horizontal","vertical","both"}.Contains(S(w,"hoverExpansion")))throw new FormatException("Invalid hover expansion.");
                foreach(string key in new[]{"expandedWidth","expandedHeight"})if(w.ContainsKey(key) && (!(w[key] is int) || N(w,key,0)<32 || N(w,key,0)>4096))throw new FormatException("Expanded dimensions must be 32–4096 DIP.");
                if(w.ContainsKey("noteText") && (!(w["noteText"] is string) || S(w,"noteText").Length>16384))throw new FormatException("Sticky notes hold up to 16,384 characters.");
                if(S(w,"type")=="tasks"){
                    CheckTaskOption(w,"taskButtonStyle",TaskButtonStyles);
                    CheckTaskOption(w,"taskLabelAlignment",TaskLabelAlignments);
                    CheckTaskOption(w,"taskWindows",TaskWindowScopes);
                    CheckTaskOption(w,"taskIndicator",TaskIndicators);
                    CheckTaskOption(w,"taskMenuDetail",TaskMenuDetails);
                    CheckTaskOption(w,"taskMenuDensity",TaskMenuDensities);
                    if(w.ContainsKey("taskIconSize") && (N(w,"taskIconSize",0)<12 || N(w,"taskIconSize",0)>32))
                        throw new FormatException("Task icon size must be a whole number between 12 and 32 DIP.");
                    if(w.ContainsKey("taskLabelMaxChars") && (!(w["taskLabelMaxChars"] is int) ||
                       N(w,"taskLabelMaxChars",0)!=0 && (N(w,"taskLabelMaxChars",0)<4 || N(w,"taskLabelMaxChars",0)>64)))
                        throw new FormatException("Task name length must be 0 (no limit) or 4–64 characters.");
                    if(w.ContainsKey("taskButtonMaxWidth") && (!(w["taskButtonMaxWidth"] is int) ||
                       N(w,"taskButtonMaxWidth",0)!=0 && (N(w,"taskButtonMaxWidth",0)<48 || N(w,"taskButtonMaxWidth",0)>400)))
                        throw new FormatException("Task button width must be 0 (automatic) or 48–400 DIP.");
                }
                foreach(string key in new[]{"barWidthMode","barHeightMode","widthMode","heightMode"})
                    if(w.ContainsKey(key) && !SizeModes.Contains(S(w,key)))throw new FormatException(key+" must be fixed, content or percent.");
                foreach(string key in new[]{"barWidthPercent","barHeightPercent","widthPercent","heightPercent"})
                    if(w.ContainsKey(key) && (N(w,key,0)<1 || N(w,key,0)>100))throw new FormatException(key+" must be a whole percentage between 1 and 100.");
                foreach(string key in new[]{"width","height"}) if (N(w,key,0) < 1 || N(w,key,0) > 32768) throw new FormatException(key + " must be between 1 and 32768.");
                foreach(string key in new[]{"x","y"}) if (N(w,key,Int32.MinValue) < -32768 || N(w,key,Int32.MaxValue) > 32768) throw new FormatException("Invalid widget position.");
                if (!(w.ContainsKey("monitor") && w["monitor"] is string && (string)w["monitor"] == "all")
                    && (N(w,"monitor",-1) < 0 || N(w,"monitor",-1) > 127)) throw new FormatException("Invalid monitor.");
            }
            obj["widgets"] = new ArrayList(list);
            return obj;
        }
        internal static string JsonText(Json obj)
        {
            string input = new JavaScriptSerializer().Serialize(obj);
            var result = new StringBuilder(input.Length*2);
            int depth = 0; bool quoted = false, escaped = false;
            Action newline = () => result.Append('\n').Append(' ',depth*2);
            for (int i=0;i<input.Length;i++) {
                char c=input[i];
                if (quoted) {
                    result.Append(c);
                    if (escaped) escaped=false; else if (c=='\\') escaped=true; else if (c=='"') quoted=false;
                } else if (c=='"') {quoted=true;result.Append(c);}
                else if (c=='{' || c=='[') { result.Append(c); depth++; if(i+1<input.Length && input[i+1]!='}' && input[i+1]!=']') newline(); }
                else if (c=='}' || c==']') { depth--; if(i>0 && input[i-1]!='{' && input[i-1]!='[') newline(); result.Append(c); }
                else if (c==',') {result.Append(c); newline();}
                else if (c==':') result.Append(": "); else result.Append(c);
            }
            return result.Append('\n').ToString();
        }
        internal static void Write(string path, string content)
        {
            Parse(content);
            string dir = Path.GetDirectoryName(Path.GetFullPath(path));
            Directory.CreateDirectory(dir);
            string temp = Path.Combine(dir, ".layout-" + Guid.NewGuid().ToString("N") + ".tmp");
            try {
                File.WriteAllText(temp,content,new UTF8Encoding(false));
                // Another process may hold the profile open for a moment; retry with a short backoff.
                Retry(() => { if (File.Exists(path)) File.Replace(temp,path,null); else File.Move(temp,path); });
            } finally {if(File.Exists(temp)) File.Delete(temp);}
        }
    }
}
