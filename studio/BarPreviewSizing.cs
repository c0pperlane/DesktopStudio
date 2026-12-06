using System;
using System.Globalization;
using System.IO;
using System.Windows;
using System.Windows.Media;
using Json=System.Collections.Generic.Dictionary<string,object>;

namespace DesktopStudio
{
    internal static class BarPreviewSizing
    {
        // The layout canvas uses representative data even if a provider is asleep.
        internal static readonly string[] ExampleApps={"Files","Notepad","Studio"};
        internal static int PreviewAppCount=ExampleApps.Length;
        internal const int AppWidth=96;
        // Mirrors the runtime's systemAreaParts: three sample tray icons, the status cluster and the clock.
        internal sealed class SystemAreaParts
        {
            internal double Tray,Cluster,Clock,Icon,Gap;
            internal bool TwoLines;
            internal string Time,Date;
            internal double Total{get{return Tray+Cluster+Clock;}}
        }
        internal static SystemAreaParts SystemArea(Json widget,double height,DateTime time)
        {
            var p=new SystemAreaParts();
            p.Tray=3*Math.Max(20,Math.Round(height*.72));
            p.Icon=Limit(Math.Round(height*.4,MidpointRounding.AwayFromZero),14,20);
            p.Gap=Math.Round(p.Icon*.6,MidpointRounding.AwayFromZero);
            p.Cluster=3*p.Icon+2*p.Gap+20;
            var clock=new Json{{"type","clock"}};if(widget!=null && widget.ContainsKey("clockFormat"))clock["clockFormat"]=widget["clockFormat"];
            p.Time=Format.PreviewTime(clock,time);
            p.Date=Format.PreviewDate(new Json{{"type","date"},{"dateFormat","short"}},time);
            p.TwoLines=height>=34;
            Func<string,double,double> measure=(s,size)=>new System.Windows.Media.FormattedText(s,System.Globalization.CultureInfo.CurrentCulture,
                System.Windows.FlowDirection.LeftToRight,new System.Windows.Media.Typeface("Segoe UI"),size,System.Windows.Media.Brushes.Black,1.0).WidthIncludingTrailingWhitespace;
            p.Clock=Math.Ceiling(Math.Max(measure(p.Time,12.5),p.TwoLines?measure(p.Date,12):0))+22;
            return p;
        }
        // Mirrors the runtime's noteDisplayText: "- " starting a line and " - " between words read as "·".
        internal static string NoteDisplay(string text)
        {
            var lines=text.Split('\n');
            for(int i=0;i<lines.Length;i++){
                string line=lines[i];int first=0;
                while(first<line.Length && (line[first]==' ' || line[first]=='\t'))first++;
                if(first+1<line.Length && line[first]=='-' && line[first+1]==' ')lines[i]=line.Substring(0,first)+"·"+line.Substring(first+1);
            }
            return String.Join("\n",lines).Replace(" - "," · ");
        }
        internal static string ShortName(string title,int limit)
        {
            if(limit<=0 || title.Length<=limit)return title;
            int keep=Math.Max(1,limit-1);
            if(char.IsLowSurrogate(title[keep]))keep--;
            return title.Substring(0,Math.Max(1,keep)).TrimEnd()+"…";
        }
        internal static int MarkerLane(string indicator){return indicator=="dot"?7:indicator=="underline"?5:0;}

        internal struct TaskMetrics
        {
            internal readonly bool Icons,Names;
            internal readonly int IconSize,Width,Height,MinimumWidth,Span;

            internal TaskMetrics(Json widget)
            {
                string style=widget==null?"icon-label":Format.S(widget,"taskButtonStyle","icon-label");
                Icons=style!="label";Names=style!="icon";
                IconSize=widget==null?16:Format.N(widget,"taskIconSize",16);
                // Mirrors the runtime's taskCellWidth / taskButtonSpan.
                Span=Names && widget!=null?Format.N(widget,"taskButtonMaxWidth",0):0;
                int limit=widget==null?0:Format.N(widget,"taskLabelMaxChars",0);
                int named=limit>0?(int)Math.Round(20+(Icons?IconSize+6:0)+limit*6.9,MidpointRounding.AwayFromZero):0;
                int wide=Math.Max(AppWidth,named),narrow=Math.Max(64,named);
                Width=Names?(Span>0?Math.Min(wide,Span):wide):Math.Max(36,IconSize+12);
                MinimumWidth=Names?(Span>0?Math.Min(narrow,Span):narrow):Width;
                Height=Icons?Math.Max(36,IconSize+10+MarkerLane(widget==null?"underline":Format.S(widget,"taskIndicator","underline"))):36;
            }
        }

        internal struct TaskGrid
        {
            internal readonly int Columns,Rows;
            internal readonly double Top,CellHeight;

            internal TaskGrid(int count,double width,double height,bool wrap,Json widget=null,bool fixedSideMelt=false)
            {
                var metrics=new TaskMetrics(widget);
                bool useRows=wrap || fixedSideMelt;
                Columns=Math.Max(1,Math.Min(count,(int)((width+.01)/(useRows?metrics.Width:metrics.MinimumWidth))));
                int needed=Math.Max(1,(count+Columns-1)/Columns);
                int rowHeight=fixedSideMelt && !metrics.Names?Math.Min(metrics.Height,metrics.IconSize+10+
                    MarkerLane(Format.S(widget,"taskIndicator","underline"))):metrics.Height;
                Rows=useRows?Math.Min(needed,Math.Max(1,(int)((height+.5)/rowHeight))):1;
                CellHeight=useRows?Math.Min(metrics.Height,height/Rows):height;
                Top=(height-CellHeight*Rows)/2;
            }
        }

        // The one-line bar value, as the runtime's compactValue words it: VPN adds its city ("Connected · Frankfurt").
        internal static string BarCaption(Json widget,DateTime time)
        {
            string caption=Caption(widget,time);
            // Privacy names the app, Lock keys the language's region ("Mic · Teams", "ENG UK · Num").
            if(Format.S(widget,"type")=="privacy")return Format.PreviewPrivacyCompact;
            if(Format.S(widget,"type")=="lockKeys")return Format.PreviewKeyboardCompact(widget);
            return Format.S(widget,"type")=="vpn"?caption+" · Frankfurt":caption;
        }
        internal static string Caption(Json widget,DateTime time)
        {
            string type=Format.S(widget,"type");
            switch(type){
                case "note":return NoteDisplay(Format.S(widget,"noteText","Click to write").Split('\n')[0].TrimEnd('\r'));
                case "tray":return "System tray";
                case "uptime":return "2d 4h";
                case "brightness":return Format.B(widget,"brightnessShowPercent",true)?"65%":"Brightness";
                case "clock":return Format.PreviewTime(widget,time);
                case "date":return Format.PreviewDate(widget,time);
                case "startMenu":return "Start";
                case "notifications":return "Notifications";
                case "launcher":
                    string label=Format.S(widget,"label"),path=Format.S(widget,"path");
                    if(label.Length>0)return label;
                    if(path.Length>0){try{return Path.GetFileNameWithoutExtension(path);}catch(ArgumentException){return "Launch";}}
                    return "Start";
                case "activeWindow":return Format.PreviewWindow(widget,true);
                case "system":return "CPU  28%";
                case "cores":case "cpu":return "28%";
                case "memory":return Format.S(widget,"memoryValue")=="available"?"7.8 GiB":Format.S(widget,"memoryValue")=="percent"?"76%":"24.2 GiB";
                case "gpu":return "17%  Graphics";
                case "network":return Format.PreviewNetwork(widget);
                case "disk":return "2.4 MiB/s";
                case "battery":return "84%";case "batteryRate":return "−9.8 W";
                case "bluetooth":return "Headphones";case "wifi":return "Home network";case "microphone":return "80%";
                case "vpn":return "Connected";case "privacy":return Format.PrivacyCaption(false,true);
                case "lockKeys":return Format.PreviewKeyboard(widget);case "storage":return Format.PreviewStorage(widget);
                case "fans":return Format.PreviewFans(widget);
                case "systemArea":return "12:45";
                case "mediaProgress":return "1:24 / 3:12";
                case "combo":return Format.CombinedCaption(widget,time);
                case "volume":return "42%";
                case "nowPlaying":
                    string sub=Format.PreviewSubtitle(widget);
                    return Format.Song+(Format.B(widget,"mediaCompactSubtitle",false)&&sub.Length>0?" · "+sub:"");
                case "lyrics":return Format.Lyric;
                case "addon":return Format.S(widget,"addonId","Loading…");
                default:return Format.Label(type);
            }
        }

        // Single readouts that show more in a bar when given more room (the runtime's responsiveReadout).
        internal static bool ResponsiveReadout(string type)
        {
            switch(type){
                case "battery":case "batteryRate":case "wifi":case "bluetooth":case "microphone":case "memory":
                case "cpu":case "disk":case "gpu":case "volume":case "brightness":case "uptime":
                case "vpn":case "privacy":case "lockKeys":case "storage":case "fans":return true;
                default:return false;
            }
        }
        // Sample detail beside Caption's sample value, as the runtime's Content.sub ("" when it has none).
        internal static string ReadoutDetail(Json widget)
        {
            switch(Format.S(widget,"type")){
                case "battery":return Format.PreviewBatteryDetail(widget);
                case "batteryRate":return "3 h 12 min left";
                case "wifi":return "Signal 78%";
                case "bluetooth":return "1 device connected";
                case "vpn":return "Frankfurt, Germany";
                case "privacy":return "Used by Teams";
                case "lockKeys":return "English (United Kingdom), United Kingdom keyboard, Caps Lock off, Num Lock on, Scroll Lock off";
                case "storage":{string d=Format.S(widget,"storageDrive","system");return d=="all"?"of 1.4 TiB · 2 drives":d.Length==1&&d!=Format.SystemDriveLetter()?"of 931 GiB · Data":"of 476 GiB";}
                case "memory":return Format.S(widget,"memoryValue")=="percent"?"24.2 GiB / 32.0 GiB":"of 32.0 GiB";
                case "cpu":return "8 cores";
                case "gpu":return Format.B(widget,"gpuShowMemory",true)?"2.0 GiB / 6.0 GiB":"";
                case "volume":return "Scroll to adjust";
                default:return "";
            }
        }
        // Sample level for the thin line under a tall bar readout (the runtime's Content.fraction), or NaN.
        internal static double ReadoutLevel(Json widget)
        {
            switch(Format.S(widget,"type")){
                case "battery":case "batteryRate":return .84;
                case "wifi":return .78;
                case "microphone":return .80;
                case "storage":{string d=Format.S(widget,"storageDrive","system");return d=="all"?1-928.0/1407:d.Length==1&&d!=Format.SystemDriveLetter()?1-800.0/931:1-128.0/476;}
                case "memory":return Format.S(widget,"memoryValue")=="available"?.244:.756;
                case "cpu":return .28;
                case "brightness":return .65;
                default:return Double.NaN;
            }
        }
        // Readouts whose bar value already carries their detail ("Mic · Teams", "ENG UK · Num"), as the
        // runtime's compactValue: a tall bar shows the card's value over the detail, a wide one adds nothing.
        internal static bool CompactCarriesDetail(Json widget)
        {
            string type=Format.S(widget,"type");
            return type=="privacy" || type=="lockKeys";
        }
        // Where a bar readout puts its detail at a given size, mirroring the runtime's bar row.
        internal enum ReadoutLayout { Value, Inline, TwoLines }
        internal static ReadoutLayout ReadoutPlacement(Json widget,string value,double height,double room,Func<string,double> measure)
        {
            string detail=ReadoutDetail(widget);
            if(detail.Length==0)return ReadoutLayout.Value;
            if(height>=56)return ReadoutLayout.TwoLines;
            if(CompactCarriesDetail(widget))return ReadoutLayout.Value;
            if(Format.S(widget,"barWidthMode")=="content")return ReadoutLayout.Value;
            return measure(value+" · "+detail)+2<=room?ReadoutLayout.Inline:ReadoutLayout.Value;
        }
        internal static bool ReadoutLevelShown(Json widget,double height){return height>=44 && !Double.IsNaN(ReadoutLevel(widget));}
        internal static void ReadoutSelfTest()
        {
            Func<string,double> width=s=>s.Length*7.0;
            var battery=Format.Widget("battery","top","right",120,36);battery["barWidthMode"]="fixed";
            string value=Caption(battery,DateTime.Now);
            Action<bool,string> check=(ok,what)=>{if(!ok)throw new InvalidOperationException("Bar readout: "+what);};
            check(ResponsiveReadout("battery") && ResponsiveReadout("uptime") && !ResponsiveReadout("clock") && !ResponsiveReadout("network"),"the runtime's readout kinds");
            check(ReadoutPlacement(battery,value,36,40,width)==ReadoutLayout.Value,"a narrow item shows only its value");
            check(ReadoutPlacement(battery,value,36,400,width)==ReadoutLayout.Inline,"a wide item adds its detail after a dot");
            check(ReadoutPlacement(battery,value,56,40,width)==ReadoutLayout.TwoLines,"a tall bar puts the detail on a second line");
            battery["barWidthMode"]="content";
            check(ReadoutPlacement(battery,value,36,400,width)==ReadoutLayout.Value,"a content-width item keeps to its text");
            check(!ReadoutLevelShown(battery,43) && ReadoutLevelShown(battery,44),"the level line starts at 44 DIP");
            var uptime=Format.Widget("uptime","top","right",120,60);
            check(ReadoutPlacement(uptime,Caption(uptime,DateTime.Now),60,400,width)==ReadoutLayout.Value && !ReadoutLevelShown(uptime,60),
                "a readout without detail or level stays one value");
            // Privacy and Lock keys keep their detail on the one line, as the runtime's compactValue.
            var privacy=Format.Widget("privacy","top","right",400,36);var keys=Format.Widget("lockKeys","top","right",400,36);
            check(BarCaption(privacy,DateTime.Now)=="Mic · Teams" && Caption(privacy,DateTime.Now)=="Microphone in use","the privacy bar names the app");
            check(BarCaption(keys,DateTime.Now)=="ENG UK · Num" && Caption(keys,DateTime.Now)=="ENG · Num","the lock keys bar names the region");
            keys["keyboardShow"]="language";check(BarCaption(keys,DateTime.Now)=="ENG UK","language only keeps the region");
            check(ReadoutPlacement(privacy,BarCaption(privacy,DateTime.Now),36,4000,width)==ReadoutLayout.Value &&
                ReadoutPlacement(privacy,BarCaption(privacy,DateTime.Now),56,40,width)==ReadoutLayout.TwoLines,"a folded detail is not repeated");
            check(ReadoutDetail(keys).Contains("Scroll Lock"),"the lock keys detail names Scroll Lock");
            check(Format.PrivacyCaption(true,true)=="Both in use" && Format.PrivacyCaption(true,false)=="Camera in use","the privacy card wording");
            var drive=Format.Widget("storage","top","right",160,36);drive["storageDrive"]="E";
            check(Caption(drive,DateTime.Now)=="E: 800 GiB free","a chosen drive previews its own letter");
            drive["storageDrive"]="system";
            check(Caption(drive,DateTime.Now)==Format.SystemDriveLetter()+": 128 GiB free","the Windows drive previews its letter");
        }

        static double Limit(double value,double min,double max)
        {return Math.Max(min,Math.Min(max,value));}

        internal static double SnapMelt(double position,double origin,double scale)
        {return Math.Round((origin+position)*scale,MidpointRounding.AwayFromZero)/scale-origin;}

        // Work in body-local DIPs on a pixel grid, sliding an icon along the edge
        // before reducing its requested size. Rounded corners curve into both ends.
        internal static Rect FitMeltIcon(string edge,double w,double h,double radius,Rect room,double x,double y,double desired,
            double sx,double sy,double ox,double oy)
        {
            bool side=Format.Vertical(edge);
            double scale=Math.Min(sx,sy);
            double length=side?h:w,depth=side?w:h;
            double shoulder=Wings(length,depth,radius)/2;
            double r=Math.Min(radius,Math.Min(length/2,depth-shoulder));
            double border=Math.Round(2*scale,MidpointRounding.AwayFromZero)/scale;
            double inner=Math.Max(0,r-border);
            double bl=SnapMelt(0,ox,sx),br=SnapMelt(w,ox,sx),bt=SnapMelt(0,oy,sy),bb=SnapMelt(h,oy,sy);
            double l=SnapMelt(room.Left,ox,sx),t=SnapMelt(room.Top,oy,sy);
            double right=SnapMelt(room.Right,ox,sx),bottom=SnapMelt(room.Bottom,oy,sy);
            if(edge=="top")bottom=Math.Min(bottom,bb-border);
            if(edge=="bottom")t=Math.Max(t,bt+border);
            if(edge=="left")right=Math.Min(right,br-border);
            if(edge=="right")l=Math.Max(l,bl+border);
            int available=(int)Math.Floor(Math.Min(right-l,bottom-t)*scale+.00001);
            for(int n=Math.Min(available,(int)Math.Round(desired*scale,MidpointRounding.AwayFromZero));n>0;n--){
                double size=n/scale;
                double left=Math.Max(l,Math.Min(right-size,SnapMelt(x+(desired-size)/2,ox,sx)));
                double top=Math.Max(t,Math.Min(bottom-size,SnapMelt(y+(desired-size)/2,oy,sy)));
                double d=edge=="top"?bb-top-size:edge=="bottom"?top-bt:
                    edge=="left"?br-left-size:left-bl;
                double dy=Math.Max(0,r-d),along=side?sy:sx;
                double inset=Math.Ceiling(Math.Max(border,r-Math.Sqrt(Math.Max(0,inner*inner-dy*dy)))*along-.000001)/along;
                double low=side?Math.Max(t,bt+inset):Math.Max(l,bl+inset);
                double high=(side?Math.Min(bottom,bb-inset):Math.Min(right,br-inset))-size;
                if(high+.000001<low)continue;
                if(side)top=Math.Max(low,Math.Min(high,top));else left=Math.Max(low,Math.Min(high,left));
                return new Rect(left,top,size,size);
            }
            return Rect.Empty;
        }

        internal struct MeltRow
        {
            internal readonly double Inset,Icon,LabelLeft,LabelWidth;
            internal readonly bool IconOnly;
            internal static bool Actionable(string type)
            {
                return type=="activeWindow" || type=="launcher" || type=="startMenu" || type=="notifications" ||
                    type=="brightness" || type=="volume";
            }
            internal static bool Applies(string type,double width,double height,bool fitted)
            {
                return type!="tasks" && type!="visualizer" && type!="spacer" &&
                    (fitted || height<=64 || (width<=64 && Actionable(type)));
            }
            internal MeltRow(Json item,double width,double height,bool fitted)
            {
                bool app=Format.AppContent(item);
                double natural=fitted?Format.AppMinHeight(item):height;
                Inset=Math.Min(8,Math.Min(width*.12,natural*.20));
                double desired=app?(Format.DrawAppIcon(item)?Format.N(item,"appIconSize",16):0):
                    Format.ReadoutIcon(item)?Limit(Math.Round(natural*.48,MidpointRounding.AwayFromZero),16,22):0;
                double icon=Math.Min(desired,Math.Max(0,Math.Min(height,width)-4));
                bool room=width-2*Inset-icon-6>=24;
                IconOnly=icon>0 && (!room || Format.IconOnlyItem(item)) && Actionable(Format.S(item,"type"));
                Icon=room || IconOnly?icon:0;
                LabelLeft=Inset+(Icon>0?Icon+6:0);
                LabelWidth=IconOnly?0:Math.Max(0,width-Inset-LabelLeft);
            }

            internal Rect IconBounds(string edge,double w,double h,double radius,double sx,double sy,double ox,double oy)
            {
                double scale=Math.Min(sx,sy),size=SnapMelt(Icon,0,scale);
                if(size<=0)return Rect.Empty;
                double bl=SnapMelt(0,ox,sx),bt=SnapMelt(0,oy,sy);
                double br=SnapMelt(w,ox,sx),bb=SnapMelt(h,oy,sy),margin=SnapMelt(Inset,0,sx);
                double x=IconOnly?SnapMelt((bl+br-size)/2,ox,sx):bl+margin;
                double y=SnapMelt((bt+bb-size)/2,oy,sy);
                if(!IconOnly && edge=="right"){
                    // Move the leading square toward the attached edge until it fits
                    // between both free corners. Its new right edge sets the title start.
                    double border=SnapMelt(2,0,scale);
                    double wing=Wings(h,w,radius)/2,r=Math.Min(radius,Math.Min(h/2,w-wing));
                    double inner=Math.Max(0,r-border);
                    double endGap=Math.Floor((bb-bt-size)*sy/2+.000001)/sy;
                    double dy=Math.Max(0,r-endGap);
                    double clearance=Math.Max(border,r-Math.Sqrt(Math.Max(0,inner*inner-dy*dy)));
                    x=Math.Max(x,bl+Math.Ceiling(clearance*sx-.000001)/sx);
                }
                var room=new Rect(bl,bt,Math.Max(0,br-bl-(IconOnly?0:margin+SnapMelt(30,0,sx))),Math.Max(0,bb-bt));
                return FitMeltIcon(edge,w,h,radius,room,x,y,size,sx,sy,ox,oy);
            }
            internal double Chrome(string edge,double w,double h,double radius,double scale)
            {
                double margin=SnapMelt(Inset,0,scale);
                if(IconOnly || Icon<=0)return margin*2;
                var box=IconBounds(edge,w,h,radius,scale,scale,0,0);
                return margin+(box.IsEmpty?margin:box.Right+SnapMelt(6,0,scale));
            }
        }

        // With wings on both ends the contour's length/8 limit is body length/6.
        internal static double Wings(double body,double depth,double radius)
        {return 2*Math.Min(Math.Min(10,radius),Math.Min(depth/4,body/6));}

        internal static Size Measure(Json item,Json theme,string edge,string style,Size work,double assignedWidth=0,double displayScale=1,double nativeDepth=0)
        {
            bool vertical=Format.Vertical(edge);
            string wm=Format.S(item,"barWidthMode","fixed"),hm=Format.S(item,"barHeightMode","fixed");
            double width=wm=="percent"?Math.Max(1,Math.Round(work.Width*Format.N(item,"barWidthPercent",25)/100,MidpointRounding.AwayFromZero)):
                Limit(Format.N(item,"width",160),vertical?32:16,vertical?216:8192);
            double height=hm=="percent"?Math.Max(1,Math.Round(work.Height*Format.N(item,"barHeightPercent",5)/100,MidpointRounding.AwayFromZero)):
                Limit(Format.N(item,"height",32),20,120);
            if(nativeDepth>0){if(vertical)width=nativeDepth;else height=nativeDepth;}
            if(wm!="content" && hm!="content")return new Size(width,height);
            string type=Format.S(item,"type");
            bool tasks=type=="tasks",spacer=type=="spacer",visualizer=type=="visualizer";
            var task=tasks?new TaskMetrics(item):default(TaskMetrics);
            double radius=Format.N(theme,"radius",22);
            FormattedText text=null;
            if(!tasks && !spacer && !visualizer){
                var face=new Typeface(new FontFamily(Format.S(theme,"font","Segoe UI")+", Segoe UI"),FontStyles.Normal,
                    type=="clock"||type=="date"?FontWeights.SemiBold:FontWeights.Normal,FontStretches.Normal);
                text=new FormattedText(BarCaption(item,DateTime.Now),CultureInfo.CurrentCulture,FlowDirection.LeftToRight,
                    face,type=="clock"?16:14,Brushes.White,1.0);
                if(style=="melt" && hm=="content")text.Trimming=TextTrimming.None;
            }
            bool melt=style=="melt";
            double naturalHeight=tasks?task.Height:Format.AppMinHeight(item);
            if(wm=="content"){
                double depth=hm=="content"?naturalHeight:height;
                if(!vertical && nativeDepth>0)depth=hm=="content"?Math.Max(nativeDepth,depth):nativeDepth;
                if(melt && vertical && hm!="content")depth-=2*EdgeShape.Shoulder(edge,style,640,height,radius,true);
                double chrome=Format.AppTextChrome(item,hm=="content"?36:depth);
                if(melt && MeltRow.Applies(type,640,depth,hm=="content")){
                    var row=new MeltRow(item,640,depth,hm=="content");
                    chrome=row.Chrome(edge,640,depth,radius,displayScale);
                }
                double iconOnly=Format.AppContent(item)?Format.N(item,"appIconSize",16):Limit(Math.Round(depth*.4,MidpointRounding.AwayFromZero),14,24);
                // Mirrors the runtime: Now playing keeps room for its buttons in a bar row.
                bool mediaButtons=type=="nowPlaying" && Format.B(item,"mediaBarControls",true) && depth>=30 && !melt;
                width=tasks?task.Width*Math.Max(1,PreviewAppCount):spacer?24:visualizer?144:type=="mediaProgress"?220:
                    Format.IconOnlyItem(item)?Math.Max(36,Math.Ceiling(iconOnly+2*Math.Min(12,depth*.3))):
                    type=="systemArea"?Math.Ceiling(SystemArea(item,depth,DateTime.Now).Total):
                    mediaButtons?Limit(Math.Ceiling(text.WidthIncludingTrailingWhitespace+chrome+104),200,744):
                    Limit(Math.Ceiling(text.WidthIncludingTrailingWhitespace+chrome),64,640);
                if(melt && !vertical)width+=Math.Ceiling(Wings(width,depth,radius));
                width=Math.Min(width,vertical?216:work.Width);
            }
            if(vertical && nativeDepth>0)width=nativeDepth;
            if(assignedWidth>0)width=assignedWidth;
            if(hm=="content"){
                Func<double,double> measureHeight=body=>{
                    if(tasks){
                        int cols=Math.Max(1,(int)Math.Floor((body+.01)/task.Width));
                        return task.Height*Math.Max(1,(PreviewAppCount+cols-1)/cols);
                    }
                    if(spacer || visualizer)return spacer?32:36;
                    if(Format.IconOnlyItem(item) || type=="systemArea")return naturalHeight;
                    var row=melt?new MeltRow(item,body,naturalHeight,true):default(MeltRow);
                    if(row.IconOnly)return naturalHeight;
                    text.MaxTextWidth=Math.Max(1,body-(melt?row.Chrome(edge,body,naturalHeight,radius,displayScale):Format.AppTextChrome(item)));
                    return Limit(Math.Ceiling(text.Height)+14,naturalHeight,120);
                };
                double shoulder=melt&&!vertical?EdgeShape.Shoulder(edge,style,width,naturalHeight,radius,true):0;
                height=measureHeight(width-2*shoulder);
                if(shoulder>0 && height>naturalHeight){
                    double wrappedShoulder=EdgeShape.Shoulder(edge,style,width,height,radius,true);
                    if(wrappedShoulder>shoulder)
                        height=Math.Max(Math.Min(height,40),measureHeight(width-2*wrappedShoulder));
                }
                if(style=="melt" && vertical)height+=Math.Ceiling(Wings(height,width,radius));
                if(!vertical && nativeDepth>0)height=height>naturalHeight?Math.Max(height,nativeDepth):nativeDepth;
            }
            return new Size(width,height);
        }
    }
}

