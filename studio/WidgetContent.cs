using System;
using System.Collections.Generic;
using System.Globalization;
using System.IO;
using System.Linq;
using Json=System.Collections.Generic.Dictionary<string,object>;

namespace DesktopStudio
{
    internal sealed class ContentSetting
    {
        internal readonly string Key,Title;
        internal readonly string[] Types,Values,Labels;
        internal readonly bool Flag,DefaultFlag;
        internal readonly Func<Json,bool> Available;
        internal ContentSetting(string types,string key,string title,string values,string labels,Func<Json,bool> when=null)
        {
            Types=types.Split(' ');Key=key;Title=title;Values=values.Split('|');Labels=labels.Split('|');Available=when;
        }
        internal ContentSetting(string type,string key,string title,bool initial,Func<Json,bool> when=null)
        {
            Types=type.Split(' ');Key=key;Title=title;Flag=true;DefaultFlag=initial;Available=when;
        }
        internal bool HasType(Json w){return Types.Contains(Format.S(w,"type"));}
        internal bool Applies(Json w)
        {
            if(!HasType(w))return false;
            if(Available==null || Available(w))return true;
            var expanded=Format.ExpandedPresentation(w);
            return expanded!=null && Available(expanded);
        }
    }

    internal sealed partial class Format
    {
        internal static bool AppContent(Json w){string t=S(w,"type");return t=="activeWindow" || t=="launcher";}
        internal static bool DrawAppIcon(Json w){return S(w,"appIconMode","app")!="hidden";}
        // Mirrors the runtime's barContentChrome: padding on both sides, plus the icon and its half-size
        // gap when the row draws one (14 + 7 DIP in a 36 DIP row, growing with a taller bar for readouts).
        internal static int AppTextChrome(Json w,double rowHeight=36)
        {
            if(AppContent(w))return 24+(DrawAppIcon(w)?7+N(w,"appIconSize",16):0);
            if(!ReadoutIcon(w))return 24;
            if(IsBar(S(w,"surface")) && BarPreviewSizing.ResponsiveReadout(S(w,"type"))){
                double icon=Math.Max(14,Math.Min(24,Math.Round(rowHeight*.4,MidpointRounding.AwayFromZero)));
                return 24+(int)(icon+Math.Round(icon*.5,MidpointRounding.AwayFromZero));
            }
            return 45;
        }
        // "Show icon" on a bar readout (the runtime's barReadoutIcon): off leaves only its text in the
        // bar row. A button showing only its icon keeps it; desktop cards are unchanged.
        internal const string ReadoutIconTypes="brightness volume microphone battery batteryRate wifi bluetooth vpn privacy lockKeys storage memory cpu disk gpu uptime fans";
        internal static bool ReadoutIcon(Json w)
        {
            return B(w,"showIcon",true) || !IsBar(S(w,"surface")) || !BarPreviewSizing.ResponsiveReadout(S(w,"type")) || IconOnlyItem(w);
        }
        // Mirrors the runtime's iconOnlyItem.
        internal static bool IconOnlyItem(Json w)
        {
            string t=S(w,"type");
            return !B(w,"showLabel",true) && IsBar(S(w,"surface")) && !(AppContent(w) && !DrawAppIcon(w)) &&
                (AppContent(w) || t=="startMenu" || t=="notifications" || t=="brightness" || t=="volume");
        }
        // Desktop readout cards whose caption row "Show label" can hide (runtime: cardCaptionShown).
        internal const string CaptionCards="cores cpu memory network storage battery";
        internal static bool CardCaption(Json w)
        {
            return B(w,"showLabel",true) || IsBar(S(w,"surface")) || !CaptionCards.Split(' ').Contains(S(w,"type"));
        }
        internal static int AppMinHeight(Json w){return AppContent(w)&&DrawAppIcon(w)?Math.Max(36,N(w,"appIconSize",16)+8):36;}

        internal static Json ExpandedPresentation(Json w)
        {
            string mode=S(w,"hoverExpansion","off");
            if(mode=="off")return null;
            var copy=new Json(w);
            bool bar=IsBar(S(w,"surface"));
            if(mode=="horizontal" || mode=="both"){
                copy[bar?"barWidthMode":"widthMode"]="fixed";
                copy["width"]=Math.Max(N(w,"width",160),N(w,"expandedWidth",320));
            }
            if(mode=="vertical" || mode=="both"){
                copy[bar?"barHeightMode":"heightMode"]="fixed";
                copy["height"]=Math.Max(N(w,"height",32),N(w,"expandedHeight",180));
            }
            return copy;
        }
        static bool DynamicHeight(Json w){return IsBar(S(w,"surface"))?S(w,"barHeightMode")=="percent":S(w,"heightMode","fixed")!="fixed";}
        static bool FlexibleWidth(Json w){return S(w,IsBar(S(w,"surface"))?"barWidthMode":"widthMode","fixed")!="fixed";}
        static bool FitHeight(Json w){return IsBar(S(w,"surface")) && S(w,"barHeightMode")=="content";}
        static bool CanRow(Json w){return FitHeight(w) || DynamicHeight(w) || N(w,"height",32)<=46;}
        static bool Room(Json w,int width,int height)
        {
            bool wide=FlexibleWidth(w) || N(w,"width",160)>=width;
            return wide && !FitHeight(w) && (DynamicHeight(w) || N(w,"height",32)>=height);
        }
        static bool ClockTextRoom(Json w)
        {
            if(S(w,"style","digital")!="analog")return true;
            return CanRow(w) || Room(w,200,47) && (IsBar(S(w,"surface")) || N(w,"width",160)>=N(w,"height",32)*1.28);
        }

        internal static readonly ContentSetting[] WidgetContentOptions={
            new ContentSetting("brightness","brightnessShowPercent","Show brightness percentage",true),
            // Off: bar buttons show only their centred icon for a cleaner bar.
            new ContentSetting("startMenu launcher activeWindow notifications brightness volume","showLabel","Show label",true,
                w=>IsBar(S(w,"surface")) && !(AppContent(w) && !DrawAppIcon(w))),
            // Off: a bar readout shows only its text (and Fit content drops the icon's room); an icon-only button keeps its icon.
            new ContentSetting(ReadoutIconTypes,"showIcon","Show icon",true,w=>IsBar(S(w,"surface")) && !IconOnlyItem(w)),
            // Off: a desktop card drops its caption row and the reading or grid takes that space.
            new ContentSetting(CaptionCards,"showLabel","Show label",true,w=>!IsBar(S(w,"surface")) && Room(w,0,47)),
            new ContentSetting("activeWindow launcher","appIconMode","Application icon","app|symbol|hidden","App icon|Widget symbol|Hidden"),
            new ContentSetting("activeWindow","activeText","Window text","title|app|both","Window title|App name|Title and app"),
            new ContentSetting("clock","clockFormat","Time format","system|12h|24h","Windows default|12-hour|24-hour",ClockTextRoom),
            new ContentSetting("clock","clockShowDate","Show date",true,w=>!IsBar(S(w,"surface"))&&Room(w,0,47)&&ClockTextRoom(w)),
            new ContentSetting("clock","clockSeconds","Show seconds",false),
            new ContentSetting("date","dateFormat","Date format","short|long|weekday|iso","Short date|Long date|Weekday|ISO date"),
            new ContentSetting("cores","logicalThreads","Show logical processors",false,w=>Room(w,0,47)),
            new ContentSetting("cores","coreLabels","Cell labels","index|usage|none","Core number|Usage percentage|None",w=>Room(w,0,47)),
            new ContentSetting("system","systemCores","Processor grid","off|physical|logical","Hidden|Physical cores|Logical processors"),
            new ContentSetting("cpu","cpuChart","CPU chart","history|meter|none","History graph|Usage meter|None",w=>Room(w,0,86)),
            new ContentSetting("gpu","gpuShowMemory","Show graphics memory",true,w=>Room(w,0,67)),
            new ContentSetting("memory","memoryValue","Memory reading","used|available|percent","Memory in use|Available memory|Percent used"),
            new ContentSetting("network","networkValue","Network reading","receive|send|both","Download first|Upload first|Both directions"),
            new ContentSetting("network","networkUnits","Rate units","bytes|bits","Bytes per second (MiB/s)|Bits per second (Mbps)"),
            new ContentSetting("lockKeys","keyboardShow","Keyboard reading","both|locks|language","Language and lock keys|Lock keys only|Language only"),
            // With Mullvad installed; other VPNs keep opening their own tray menu.
            new ContentSetting("vpn","vpnClick","Click action","toggle|app|none","Toggle connection|Open Mullvad app|Nothing"),
            StorageDriveSetting(),
            new ContentSetting("battery","batterySubtitle","Detail line","status|time|none","Power source|Time remaining|None"),
            // Fans cards: each fan's RPM and its label (CPU, GPU, System 1) beside its spinning icon.
            new ContentSetting("fans","fanShowRpm","Show RPM",true,w=>!IsBar(S(w,"surface"))),
            new ContentSetting("fans","fanShowLabels","Show labels",true,w=>!IsBar(S(w,"surface"))),
            new ContentSetting("nowPlaying","mediaArtwork","Show album artwork",true,w=>Room(w,188,80)),
            new ContentSetting("nowPlaying","mediaControls","Show playback controls",true,w=>Room(w,188,120)),
            new ContentSetting("nowPlaying","mediaCompactSubtitle","Include subtitle in compact view",false,CanRow),
            new ContentSetting("nowPlaying","mediaProgress","Show playback progress",true),
            new ContentSetting("nowPlaying","mediaBarControls","Show controls in bars",true,w=>IsBar(S(w,"surface"))),
            new ContentSetting("nowPlaying","mediaSubtitle","Track subtitle","artist|album|artist-album|none","Artist|Album|Artist and album|None",
                w=>Room(w,0,84)||Room(w,188,80)||CanRow(w)&&B(w,"mediaCompactSubtitle",false)),
            new ContentSetting("lyrics","lyricContext","Synced lyric lines","both|current-next|current","Previous, current and next|Current and next|Current only"),
            new ContentSetting("lyrics","lyricWords","Highlight words as they are sung",true),
            new ContentSetting("lyrics","lyricAlign","Lyric alignment","left|center","Left|Centered",w=>Room(w,0,47)),
            new ContentSetting("visualizer","visualizerBands","Spectrum bands","32|16|8","32 bands|16 bands|8 bands",w=>S(w,"visualizerMode",S(w,"style","spectrum"))!="waveform")
        };

        // Windows drive, each other fixed drive on this PC by letter, then all of them together
        // (only when there is more than one: one drive alone is the Windows drive).
        static ContentSetting StorageDriveSetting(){return StorageDriveSetting(SystemDriveLetter(),FixedDrives());}
        internal static ContentSetting StorageDriveSetting(string system,IEnumerable<KeyValuePair<string,string>> drives)
        {
            var values=new List<string>{"system"};var labels=new List<string>{system+":\\ (Windows)"};
            foreach(var d in drives){
                if(d.Key==system || values.Contains(d.Key))continue;
                values.Add(d.Key);labels.Add(d.Key+":\\"+(d.Value.Length>0?" "+d.Value:""));
            }
            if(values.Count>1){values.Add("all");labels.Add("All drives");}
            return new ContentSetting("storage","storageDrive","Drives shown",String.Join("|",values),String.Join("|",labels));
        }
        internal static string SystemDriveLetter()
        {
            string root=null;
            try{root=Path.GetPathRoot(Environment.GetFolderPath(Environment.SpecialFolder.Windows));}catch(ArgumentException){}
            return (String.IsNullOrEmpty(root)?"C":root).Substring(0,1).ToUpperInvariant();
        }
        // Fixed drives by letter with their volume labels, read once (previews ask on every render).
        static List<KeyValuePair<string,string>> fixedDrives;
        static List<KeyValuePair<string,string>> FixedDrives(){return fixedDrives??(fixedDrives=ReadFixedDrives());}
        static List<KeyValuePair<string,string>> ReadFixedDrives()
        {
            var drives=new List<KeyValuePair<string,string>>();
            try{
                foreach(var d in DriveInfo.GetDrives()){
                    if(d.DriveType!=DriveType.Fixed)continue;
                    string label="";try{if(d.IsReady)label=d.VolumeLabel;}catch(IOException){}catch(UnauthorizedAccessException){}
                    drives.Add(new KeyValuePair<string,string>(d.Name.Substring(0,1).ToUpperInvariant(),label));
                }
            }catch(IOException){}catch(UnauthorizedAccessException){}
            return drives;
        }
        // A second drive letter for the "All drives" sample rows: the first other fixed drive, else D.
        internal static string OtherDriveLetter()
        {
            string system=SystemDriveLetter();
            foreach(var d in FixedDrives())if(d.Key!=system)return d.Key;
            return system=="D"?"E":"D";
        }
        // Sample storage reading for a bar or card: the chosen letter (the Windows drive's for "system").
        internal static string PreviewStorage(Json w)
        {
            string d=S(w,"storageDrive","system");
            if(d=="all")return "928 GiB free";
            if(DriveLetter(d) && d!=SystemDriveLetter())return d+": 800 GiB free";
            return SystemDriveLetter()+": 128 GiB free";
        }
        static bool DriveLetter(object stored){var s=stored as string;return s!=null && s.Length==1 && s[0]>='A' && s[0]<='Z';}

        internal static void ValidateWidgetContent(Json w)
        {
            foreach(var setting in WidgetContentOptions){
                object stored;
                if(!setting.HasType(w)||!w.TryGetValue(setting.Key,out stored))continue;
                if(setting.Flag ? !(stored is bool) : setting.Key=="visualizerBands" ?
                    !(stored is int) || !setting.Values.Contains(((int)stored).ToString(CultureInfo.InvariantCulture)) :
                    !(stored is string) || !setting.Values.Contains((string)stored) &&
                        !(setting.Key=="storageDrive" && (DriveLetter(stored) || (string)stored=="all")))
                    throw new FormatException("Invalid setting for "+setting.Title+".");
            }
            ValidateFans(w);
            if(AppContent(w) && w.ContainsKey("appIconSize") && (N(w,"appIconSize",0)<12 || N(w,"appIconSize",0)>32))
                throw new FormatException("Application icon size must be a whole number between 12 and 32 DIP.");
        }
        internal static string PreviewTime(Json w,DateTime time)
        {
            string mode=S(w,"clockFormat","system");
            bool seconds=B(w,"clockSeconds",false);
            return time.ToString(mode=="12h"?(seconds?"h:mm:ss tt":"h:mm tt"):mode=="24h"?(seconds?"HH:mm:ss":"HH:mm"):(seconds?"T":"t"),CultureInfo.CurrentCulture).TrimEnd();
        }
        // Sample network rates as the runtime prints them: binary bytes or decimal bits per second.
        internal static string PreviewRate(Json w,bool down)
        {
            bool bits=S(w,"networkUnits","bytes")=="bits";
            return down?(bits?"↓ 10 Mbps":"↓ 1.2 MiB/s"):(bits?"↑ 3.4 Mbps":"↑ 420 KiB/s");
        }
        internal static string PreviewNetwork(Json w)
        {
            string value=S(w,"networkValue");
            return value=="send"?PreviewRate(w,false):value=="both"?PreviewRate(w,true)+"   "+PreviewRate(w,false):PreviewRate(w,true);
        }
        // Sample lock keys reading as the runtime words it: English with Num Lock on.
        internal static string PreviewKeyboard(Json w)
        {
            string show=S(w,"keyboardShow","both");
            return show=="language"?"ENG":show=="locks"?"Num":"ENG · Num";
        }
        // A bar has no detail line, so its language carries the region (the runtime's keyboardCompact).
        internal static string PreviewKeyboardCompact(Json w)
        {
            string show=S(w,"keyboardShow","both");
            return show=="language"?"ENG UK":show=="locks"?"Num":"ENG UK · Num";
        }
        // The privacy card's value as the runtime's privacyCaption words it: the header names both devices.
        internal static string PrivacyCaption(bool camera,bool microphone)
        {
            return camera&&microphone?"Both in use":camera?"Camera in use":microphone?"Microphone in use":"Not in use";
        }
        // The sample privacy reading in a bar (the runtime's privacyCompact).
        internal const string PreviewPrivacyCompact="Mic · Teams";
        internal static string PreviewBatteryDetail(Json w)
        {
            string mode=S(w,"batterySubtitle","status");
            return mode=="none"?"":mode=="time"?"3 h 12 min left":"On battery";
        }
        internal static string PreviewDate(Json w,DateTime time)
        {
            string mode=S(w,"dateFormat","short");
            if(mode=="iso")return time.ToString("yyyy-MM-dd",CultureInfo.InvariantCulture);
            return time.ToString(mode=="long"?"D":mode=="weekday"?"dddd":"d",CultureInfo.CurrentCulture);
        }
        internal const string SampleTitle="Project notes",SampleApp="Notepad";
        internal static string PreviewWindow(Json w,bool compact)
        {
            string mode=S(w,"activeText","title");
            return mode=="app"?SampleApp:mode=="both"&&compact?SampleTitle+" · "+SampleApp:SampleTitle;
        }
        internal const string Song="After Hours",Artist="North Line",Album="Late Sessions";
        internal const string Lyric="The city turns to silver",NextLine="As the last train leaves",PrevLine="Under the streetlights";
        internal static string PreviewSubtitle(Json w)
        {
            switch(S(w,"mediaSubtitle","artist")){
                case "album":return Album;
                case "artist-album":return Artist+" · "+Album;
                case "none":return "";
                default:return Artist;
            }
        }
    }

    internal sealed partial class Editor
    {
        // Returns true when at least one option applied. A null heading adds no section title.
        bool WidgetContentSettings(Json[] items,string heading="Content")
        {
            bool started=false;
            // Fans: the detected fans come first, as checkboxes (FanWidget.cs).
            var fanTargets=items.Where(w=>Format.S(w,"type")=="fans").ToArray();
            if(fanTargets.Length>0){
                if(heading!=null)Section(heading);
                started=true;
                FanList(fanTargets,items.Length);
            }
            foreach(var setting in Format.WidgetContentOptions){
                var targets=items.Where(setting.Applies).ToArray();
                if(targets.Length==0)continue;
                if(!started){if(heading!=null)Section(heading);started=true;}
                if(setting.Flag){
                    MergedCheck(setting.Title,targets,items.Length,w=>Format.B(w,setting.Key,setting.DefaultFlag),(w,b)=>w[setting.Key]=b);
                }else{
                    bool bands=setting.Key=="visualizerBands";
                    MergedChoice(setting.Title,targets,items.Length,setting.Labels,w=>Array.IndexOf(setting.Values,bands?
                        Format.N(w,setting.Key,32).ToString(CultureInfo.InvariantCulture):Format.S(w,setting.Key,setting.Values[0])),
                        (w,i)=>w[setting.Key]=bands?(object)Int32.Parse(setting.Values[i],CultureInfo.InvariantCulture):setting.Values[i]);
                }
                if(setting.Key=="appIconMode"){
                    var visible=targets.Where(Format.DrawAppIcon).ToArray();
                    MergedNumber("Application icon size (DIP)","appIconSize",visible,items.Length,12,32,16);
                }
            }
            return started;
        }
    }
}
