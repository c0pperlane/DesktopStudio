using System;
using System.Collections;
using System.Collections.Generic;
using System.Globalization;
using System.IO;
using System.Linq;
using System.Text.RegularExpressions;

namespace DesktopStudio.Shell
{
    sealed class SurfaceStyle
    {
        public string Surface {get;set;} public string Preset {get;set;}
        public string Background {get;set;} public string Border {get;set;}
        public string Foreground {get;set;} public string Accent {get;set;}
        public int Radius {get;set;} public int Opacity {get;set;} public int Padding {get;set;}
        public int PinnedColumns {get;set;} public int MeterThickness {get;set;}
        public bool HideRecommended {get;set;} public bool HideSearch {get;set;} public bool HideLabels {get;set;}
        public bool HideCalendar {get;set;} public bool HideFocus {get;set;} public bool HideMedia {get;set;}
        public string ExtraRules {get;set;}
    }

    static class SurfaceStyles
    {
        public static bool Supported {get{return Environment.OSVersion.Version.Build>=22000;}}
        internal static string Module(string surface)
        {
            switch(surface){
                case "start":return PortableBackend.StartMod;
                case "notifications":case "quick-settings":return PortableBackend.NotificationMod;
                case "indicators":case "taskbar":return PortableBackend.Mod;
                default:throw new ArgumentException("Unknown Windows surface.");
            }
        }
        public static string ModuleName(string surface)
        {
            if(surface=="start")return "Windows 11 Start Menu Styler";
            if(surface=="notifications" || surface=="quick-settings")return "Windows 11 Notification Center Styler";
            Module(surface);return "Windows 11 Taskbar Styler";
        }
        public static string Status(string surface){bool ready;return Status(surface,out ready);}
        public static string Status(string surface,out bool ready)
        {
            ready=false;
            if(!Supported)return "Native surface styling requires Windows 11.";
            try{
                string path=Styler.FindCli();
                if(path==null)return "Set up "+ModuleName(surface)+" to apply this style.";
                var backend=new Styler(path,Module(surface));
                bool enabled=backend.Enabled();
                ready=true;return ModuleName(surface)+(enabled?" is enabled.":" is installed. Apply enables it.");
            }catch(Exception e){return e.GetBaseException().Message;}
        }
        public static string Prepare(string surface)
        {
            if(!Supported)throw new InvalidOperationException("Native surface styling requires Windows 11.");
            string path=Styler.FindCli();
            if(path!=null && !new Styler(path).Private){
                var backend=new Styler(path,Module(surface));backend.Enabled();
                return ModuleName(surface)+" is available in your Windhawk installation.";
            }
            return PortableBackend.Prepare(Module(surface));
        }
        public static SurfaceStyle Defaults(string surface,string preset)
        {
            Module(surface);var a=Presets.Defaults(preset);
            return new SurfaceStyle{Surface=surface,Preset=preset,Background=a.fill,Border=a.border,
                Foreground="#F3F3F1",Accent=preset=="Orbit"?"#C3AFCA":preset=="Smoke"?"#D4C9B9":"#D4D4D2",
                Radius=a.radius,Opacity=(int)Math.Round(Convert.ToInt32(a.alpha,16)*100/255.0),
                Padding=8,MeterThickness=4,ExtraRules=""};
        }
        static void Bounds(int value,int min,int max,string name)
        {if(value<min || value>max)throw new ArgumentException(name+" must be between "+min+" and "+max+".");}
        static string N(int n){return n.ToString(CultureInfo.InvariantCulture);}
        static Dictionary<string,object> Rules(SurfaceStyle s)
        {
            Module(s.Surface);
            foreach(var value in new[]{s.Background,s.Foreground,s.Border,s.Accent})
                if(!Regex.IsMatch(value??"",@"\A#[a-fA-F0-9]{6}\z"))throw new ArgumentException("Enter six-digit colors such as #202020.");
            Bounds(s.Radius,0,64,"Corner radius");Bounds(s.Padding,0,32,"Padding");Bounds(s.Opacity,0,100,"Opacity");
            Bounds(s.PinnedColumns,0,16,"Pinned columns");Bounds(s.MeterThickness,2,16,"Meter thickness");
            var settings=new Dictionary<string,object>();int count=0;
            Action<string,string[]> rule=(target,styles)=>{
                string prefix="controlStyles["+N(count++)+"]";
                settings[prefix+".target"]=target;
                for(int i=0;i<styles.Length;i++)settings[prefix+".styles["+N(i)+"]"]=styles[i];
            };
            int alpha=(int)Math.Round(s.Opacity*255.0/100,MidpointRounding.AwayFromZero);
            string fill="Background=#"+alpha.ToString("X2")+s.Background.Substring(1);
            string edge="BorderBrush="+s.Border,radius="CornerRadius="+N(s.Radius),padding="Padding="+N(s.Padding);
            string text="Foreground="+s.Foreground,accent="Foreground="+s.Accent;
            if(s.Surface=="start"){
                rule("Border#AcrylicBorder",new[]{fill,edge,"BorderThickness=1",radius});
                rule("Border#AcrylicOverlay",new[]{"Visibility=Collapsed"});
                foreach(var target in new[]{"Border#StartDropShadow","Border#RootGridDropShadow","Border#DropShadow"})rule(target,new[]{radius});
                rule("TextBlock",new[]{text});
                foreach(var header in new[]{"PinnedListHeaderText","AllListHeadingText","TopLevelSuggestionsListHeaderText","AllAppsHeading"})
                    rule("TextBlock#"+header,new[]{accent});
                const string pinned="GridView#PinnedList > Border > ScrollViewer > Border > Grid > ScrollContentPresenter > ItemsPresenter > ItemsWrapGrid";
                rule(pinned+" > GridViewItem",new[]{padding});
                if(s.PinnedColumns>0)rule(pinned,new[]{"MaximumRowsOrColumns="+N(s.PinnedColumns)});
                if(s.HideRecommended){
                    foreach(var target in new[]{"Grid#TopLevelSuggestionsRoot","Grid#TopLevelSuggestionsListHeader","Grid#NoTopLevelSuggestionsText","GridView#RecommendedList","Grid#ShowMoreSuggestions"})
                        rule(target,new[]{"Visibility=Collapsed"});
                    rule("Grid#TopLevelSuggestionsContainer",new[]{"Height=0"});
                }
                if(s.HideSearch){rule("StartMenu.SearchBoxToggleButton",new[]{"Visibility=Collapsed"});rule("StartDocked.SearchBoxToggleButton",new[]{"Height=0","Margin=0,0,0,24"});}
                if(s.HideLabels)rule("TextBlock#DisplayName",new[]{"Visibility=Collapsed"});
            }else if(s.Surface=="notifications"){
                foreach(var target in new[]{"Grid#NotificationCenterGrid","Grid#CalendarCenterGrid"})
                    rule(target,new[]{fill,edge,"BorderThickness=1",radius});
                rule("Grid#NotificationCenterTopBanner",new[]{padding});
                foreach(var target in new[]{"TextBlock#NoNotificationsTextBlock","TextBlock#TitleText","TextBlock#BodyText"})rule(target,new[]{text});
                rule("TextBlock#SenderName",new[]{accent});
                rule("Border#ItemOpaquePlating",new[]{edge,"BorderThickness=1",radius});
                rule("ActionCenter.FlexibleItemView",new[]{radius});
                if(s.HideCalendar)rule("Grid#CalendarCenterGrid",new[]{"Visibility=Collapsed"});
                if(s.HideFocus)rule("ActionCenter.FocusSessionControl",new[]{"Height=0"});
            }else if(s.Surface=="quick-settings"){
                rule("Grid#ControlCenterRegion",new[]{fill,edge,"BorderThickness=1",radius,padding});
                foreach(var target in new[]{"ControlCenter.PaginatedToggleButton","QuickActions.AccessibleToggleButton#ToggleButton","QuickActions.AccessibleToggleButton#SplitL2Button"})
                    rule(target,new[]{radius});
                const string label="ContentControl#QuickActionContentControl > ContentPresenter > Grid > StackPanel > TextBlock";
                rule(label,s.HideLabels?new[]{text,"Visibility=Collapsed"}:new[]{text});
                const string rail="ControlCenter.AsyncSlider > Grid > Grid#SliderContainer > Grid#HorizontalTemplate > Rectangle#";
                rule(rail+"HorizontalDecreaseRect",new[]{"Fill="+s.Accent,"Height="+N(s.MeterThickness)});
                rule(rail+"HorizontalTrackRect",new[]{"Fill="+s.Border,"Height="+N(s.MeterThickness)});
                if(s.HideMedia)rule("ControlCenter.MediaTransportControls#MediaTransportControls",new[]{"Visibility=Collapsed"});
            }else if(s.Surface=="indicators"){
                rule("Grid#ConfirmatorMainGrid",new[]{fill,edge,"BorderThickness=1",radius,padding});
                rule("TextBlock#volumeLevelText",new[]{text});
                rule("Grid#HorizontalTemplate > Rectangle#HorizontalDecreaseRect",new[]{"Fill="+s.Accent,"Height="+N(s.MeterThickness)});
                rule("Grid#HorizontalTemplate > Rectangle#HorizontalTrackRect",new[]{"Fill="+s.Border,"Height="+N(s.MeterThickness)});
                rule("Grid#VolumeConfirmator > Slider#volumeSlider",new[]{accent});
                rule("Grid#BrightnessConfirmator > Slider#brightnessSlider",new[]{accent});
            }else throw new ArgumentException("Unknown Windows surface.");
            if(!String.IsNullOrWhiteSpace(s.ExtraRules)){
                if(s.ExtraRules.Length>65536)throw new ArgumentException("Advanced rules exceed 64 KiB.");
                var list=Data.Json.DeserializeObject(s.ExtraRules) as IList;
                if(list==null || list.Count>128)throw new ArgumentException("Advanced rules must be a JSON array with up to 128 entries.");
                foreach(object item in list){
                    var entry=item as Dictionary<string,object>;object t,rows;
                    if(entry==null || entry.Count!=2 || !entry.TryGetValue("target",out t) || !(t is string) ||
                       !entry.TryGetValue("styles",out rows) || !(rows is IList) || String.IsNullOrWhiteSpace((string)t))
                        throw new ArgumentException("Each advanced rule needs a target and a styles array.");
                    IList props=(IList)rows;
                    if(props.Count<1 || props.Count>64 || props.Cast<object>().Any(v=>!(v is string) || ((string)v).IndexOf('=')<=0))
                        throw new ArgumentException("Each target needs 1–64 property assignments such as FontSize=16.");
                    rule((string)t,props.Cast<string>().ToArray());
                }
            }
            return settings;
        }
        public static Dictionary<string,object> Export(SurfaceStyle style)
        {
            var rules=Rules(style);
            if(style.Surface=="indicators"){
                var exported=Presets.Export(rules);
                exported["clickThroughTaskbar"]=0;
                return exported;
            }
            rules["theme"]="";rules["styleConstants[0]"]="";rules["themeResourceVariables[0]"]="";
            if(style.Surface=="start"){rules["disableNewStartMenuLayout"]="";rules["webContentCustomJs"]="";}
            return rules;
        }
        public static string Apply(SurfaceStyle s)
        {
            if(!Supported)throw new InvalidOperationException("Native surface styling requires Windows 11.");
            var rules=Rules(s);
            Journal.WithLock<int>(j=>{j.ChangeModule(s.Surface,rules);return 0;});
            return ModuleName(s.Surface)+" confirmed the settings.";
        }
        public static string Restore(string surface)
        {
            return Journal.WithLock<string>(j=>j.ChangeModule(surface,null)?"Previous settings restored.":"This surface has no saved changes.");
        }
        public static void Test()
        {
            foreach(string surface in new[]{"start","notifications","indicators","quick-settings"}){
                var s=Defaults(surface,"Smoke");s.ExtraRules="[{\"target\":\"TextBlock#Extra\",\"styles\":[\"FontSize=16\"]}]";
                s.Opacity=50;
                var rules=Rules(s);
                if(surface=="indicators" && !Export(s).ContainsKey("clickThroughTaskbar"))throw new Exception("Missing required Taskbar Styler setting.");
                if(!rules.ContainsValue("TextBlock#Extra") || !rules.Values.Any(v=>v.ToString().StartsWith("Background=#80")))throw new Exception("Missing surface settings or incorrect opacity.");
                s.ExtraRules="[{\"target\":\"Button\",\"styles\":[1]}]";
                bool invalid=false;try{Rules(s);}catch(ArgumentException){invalid=true;}
                if(!invalid)throw new Exception("Malformed custom control style accepted.");
            }
            Journal.TestLayers();
        }
    }
}
