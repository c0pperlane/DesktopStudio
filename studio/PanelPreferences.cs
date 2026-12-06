using System;
using System.Collections.Generic;
using System.Linq;
using System.Text.RegularExpressions;
using Json=System.Collections.Generic.Dictionary<string,object>;

namespace DesktopStudio
{
    internal static class PanelPreferences
    {
        internal static readonly string[] Names={"start","notifications","volume","brightness"};
        internal static readonly string[] Labels={"Start menu","Notification center","Volume","Brightness"};
        // Every Studio panel that can be styled; the system tray list is always Studio's own.
        internal static readonly string[] Styled={"start","notifications","volume","brightness","tray","control"};
        internal static readonly string[] StyledLabels={"Start menu","Notification center","Volume","Brightness","System tray list","Control center"};
        // Panels that only exist as Desktop Studio surfaces (no Windows counterpart to choose).
        internal static bool StudioOnly(string name){return name=="tray" || name=="control";}
        internal static readonly string[] Alignments={"center","left","right"};
        internal static readonly string[] Sections={"user","search","pins","recent","apps","folders","power"};
        internal static readonly string[] Colors={"panel","text","muted","accent","border"};
        // Where a panel opens: centred above the taskbar, centred on the screen, or beside its button.
        internal static readonly string[] Positions={"bottom","center","anchor"};
        internal static string DefaultPosition(string name){return name=="start"?"bottom":"anchor";}
        internal static int DefaultWidth(string name){return name=="start"?520:name=="notifications"?400:name=="tray"?260:name=="control"?360:344;}
        internal static int DefaultMaxHeight(string name){return name=="start"?680:name=="notifications"?600:name=="control"?560:440;}
        // One-click Start menu looks. Each replaces the layout, material and motion settings but
        // keeps the panel's colours, font, Windows-key and keep-ready choices.
        internal sealed class StartPreset
        {
            internal readonly string Name,Description;
            internal readonly Json Values;
            internal StartPreset(string name,string description,Json values){Name=name;Description=description;Values=values;}
        }
        internal static readonly string[] PresetKeys={"sections","position","align","width","maxHeight","radius","spacing","columns",
            "appGrid","showIcons","iconSize","recentCount","blur","opacity","animate","showHeader","showScrollbars","gap","offsetX","offsetY"};
        internal static readonly StartPreset[] StartPresets={
            new StartPreset("Classic","Search, pinned apps, recent apps and power, centred above the taskbar.",new Json{
                {"sections",new[]{"search","pins","recent","power"}},{"position","bottom"},{"align","center"},{"width",600},{"maxHeight",680},
                {"radius",10},{"spacing",16},{"columns",6},{"appGrid",false},{"showIcons",true},{"iconSize",24},{"recentCount",4},
                {"animate",true},{"showHeader",false},{"gap",8}}),
            new StartPreset("Compact list","A narrow list beside the Start button: search, recent and all apps.",new Json{
                {"sections",new[]{"search","recent","apps","power"}},{"position","anchor"},{"align","left"},{"width",340},{"maxHeight",620},
                {"radius",10},{"spacing",10},{"columns",4},{"appGrid",false},{"showIcons",true},{"iconSize",18},{"recentCount",5},
                {"animate",true},{"showHeader",false},{"gap",6}}),
            new StartPreset("Launchpad","A large frosted grid in the middle of the screen.",new Json{
                {"sections",new[]{"search","pins","apps"}},{"position","center"},{"align","center"},{"width",880},{"maxHeight",900},
                {"radius",28},{"spacing",24},{"columns",6},{"appGrid",true},{"showIcons",true},{"iconSize",40},{"recentCount",4},
                {"blur",true},{"opacity",62},{"animate",true},{"showHeader",false},{"gap",8}}),
            new StartPreset("Dashboard","Account, pinned, recent, folders and power on a glass card.",new Json{
                {"sections",new[]{"user","search","pins","recent","folders","power"}},{"position","bottom"},{"align","center"},{"width",720},{"maxHeight",820},
                {"radius",22},{"spacing",20},{"columns",5},{"appGrid",false},{"showIcons",true},{"iconSize",28},{"recentCount",6},
                {"blur",true},{"opacity",55},{"animate",true},{"showHeader",false},{"gap",12}}),
            new StartPreset("Minimal","Just search and the app list, small and quiet.",new Json{
                {"sections",new[]{"search","apps"}},{"position","bottom"},{"align","center"},{"width",460},{"maxHeight",460},
                {"radius",16},{"spacing",12},{"columns",4},{"appGrid",false},{"showIcons",true},{"iconSize",18},{"recentCount",4},
                {"animate",false},{"showHeader",false},{"gap",8}})
        };
        internal static void ApplyStartPreset(Json layout,StartPreset preset)
        {
            var record=Get(layout,"start",true);
            foreach(var key in PresetKeys)record.Remove(key);
            foreach(var pair in preset.Values)record[pair.Key]=pair.Value is string[]?((string[])pair.Value).ToArray():pair.Value;
            record["host"]="studio";
        }
        // The preset whose every value matches the panel, if any.
        internal static string CurrentStartPreset(Json layout)
        {
            var record=Get(layout,"start");
            foreach(var preset in StartPresets){
                bool same=PresetKeys.All(key=>{
                    object want,have;
                    bool w=preset.Values.TryGetValue(key,out want),h=record.TryGetValue(key,out have);
                    if(!w || !h)return w==h;
                    var a=want as System.Collections.IEnumerable;var b=have as System.Collections.IEnumerable;
                    if(a!=null && b!=null && !(want is string))return a.Cast<object>().SequenceEqual(b.Cast<object>());
                    return Equals(want,have);
                });
                if(same)return preset.Name;
            }
            return null;
        }
        internal static Json Child(Json parent,string key,bool create=false)
        {
            object value;if(parent.TryGetValue(key,out value) && value is Json)return (Json)value;
            var child=new Json();if(create)parent[key]=child;return child;
        }
        internal static Json Get(Json layout,string name,bool create=false){return Child(Child(layout,"shellPanels",create),name,create);}
        internal static void Validate(Json layout)
        {
            if(!layout.ContainsKey("shellPanels"))return;
            var panels=layout["shellPanels"] as Json;
            if(panels==null)throw new FormatException("Shell panels must be an object.");
            foreach(var name in Styled){
                if(!panels.ContainsKey(name))continue;
                var p=panels[name] as Json;
                if(p==null)throw new FormatException("Invalid "+name+" panel.");
                object value;
                if(p.TryGetValue("host",out value) && !new[]{"windows","studio"}.Contains(value as string))throw new FormatException("Choose Windows or Desktop Studio.");
                if(p.TryGetValue("position",out value) && !Positions.Contains(value as string))throw new FormatException("Invalid panel position.");
                foreach(var color in Colors)if(p.TryGetValue(color,out value)&&!Regex.IsMatch(value as string??"","^#[0-9a-fA-F]{6}$"))throw new FormatException("Invalid panel color.");
                if(p.TryGetValue("font",out value) && (!(value is string)||String.IsNullOrWhiteSpace((string)value)||((string)value).Length>120))throw new FormatException("Invalid panel font.");
                foreach(var flag in new[]{"showPins","pinsFirst","appGrid","showIcons","showTime","showBody","showValue","windowsKey",
                                          "blur","animate","showScrollbars","showHeader","keepReady","hotkey","fromIcons"})
                    if(p.TryGetValue(flag,out value)&&!(value is bool))throw new FormatException("Invalid panel switch.");
                Range(p,"width",260,880);Range(p,"maxHeight",240,1600);Range(p,"radius",0,64);Range(p,"spacing",8,32);Range(p,"columns",2,6);Range(p,"meterThickness",2,16);
                Range(p,"opacity",0,100);Range(p,"gap",0,64);Range(p,"offsetX",-800,800);Range(p,"offsetY",-800,800);
                Range(p,"recentCount",1,12);Range(p,"iconSize",12,48);
                if(p.TryGetValue("align",out value) && !Alignments.Contains(value as string))throw new FormatException("Invalid panel alignment.");
                if(p.TryGetValue("sections",out value)){
                    var list=value as System.Collections.IEnumerable;
                    if(list==null || value is string)throw new FormatException("Start menu sections must be a list.");
                    var names=list.Cast<object>().ToList();
                    if(names.Any(s=>!Sections.Contains(s as string)) || names.Distinct().Count()!=names.Count)
                        throw new FormatException("Start menu sections must be distinct known sections.");
                }
            }
        }
        static void Range(Json p,string key,int min,int max)
        {
            object n;if(p.TryGetValue(key,out n) && (!(n is int)||(int)n<min||(int)n>max))throw new FormatException("Invalid panel "+key+".");
        }
    }
    internal sealed partial class Format
    {
        internal static void ValidatePanelSettings(Json layout){PanelPreferences.Validate(layout);}
    }
}
