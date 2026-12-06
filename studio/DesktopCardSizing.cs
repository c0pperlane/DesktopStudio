using System;
using System.Globalization;
using System.Linq;
using System.Windows;
using System.Windows.Media;
using Json=System.Collections.Generic.Dictionary<string,object>;

namespace DesktopStudio
{
    internal static class DesktopCardSizing
    {
        internal static int Resolve(Json item,string axis,int fallback,double span,int natural)
        {
            string mode=Format.S(item,axis+"Mode","fixed");
            if(mode=="content")return natural;
            if(mode=="percent")return Math.Max(1,(int)Math.Floor(span*Format.N(item,axis+"Percent",axis=="width"?25:5)/100+.5));
            return Format.N(item,axis,fallback);
        }
        internal static Size Measure(Json item,Json theme,Size area,double scale,int assignedWidth=0)
        {
            string wm=Format.S(item,"widthMode"),hm=Format.S(item,"heightMode");
            int width=Resolve(item,"width",160,area.Width,240),height=Resolve(item,"height",32,area.Height,96);
            if(wm!="content" && hm!="content")return new Size(width,height);
            string type=Format.S(item,"type");
            double naturalWidth=208,naturalHeight=92;
            string note=Format.S(item,"noteText","Click to write");
            if(String.IsNullOrEmpty(note))note="Click to write";
            var face=new Typeface(new FontFamily(Format.S(theme,"font","Segoe UI")+", Segoe UI"),FontStyles.Normal,FontWeights.Normal,FontStretches.Normal);
            Func<string,FormattedText> metrics=value=>new FormattedText(value??"",CultureInfo.CurrentCulture,FlowDirection.LeftToRight,face,14,Brushes.Black,scale);
            int coreCount=0,columns=0,cell=0;
            var tasks=new BarPreviewSizing.TaskMetrics(item);
            int apps=Math.Max(1,BarPreviewSizing.PreviewAppCount),adapters=Math.Max(1,ContentResizeMetrics.GpuNames.Length);
            switch(type){
                case "clock":
                    bool analog=Format.S(item,"style")=="analog";
                    naturalWidth=analog?160:Format.S(item,"style")=="minimal"?232:352;
                    naturalHeight=analog?160:Format.B(item,"clockShowDate",true)?152:104;break;
                case "gpu":naturalWidth=Math.Max(236,ContentResizeMetrics.GpuNames.Select(s=>metrics(s).Width+86).DefaultIfEmpty(236).Max());break;
                case "system":naturalWidth=276;break;
                case "cores":
                    coreCount=Math.Max(1,CpuTopology.Count(Format.B(item,"logicalThreads",false)));
                    columns=(int)Math.Ceiling(Math.Sqrt(coreCount*1.7));
                    cell=Format.S(item,"coreLabels","index")=="usage"?40:Format.S(item,"coreLabels","index")=="none"?26:32;
                    naturalWidth=Math.Max(168,columns*cell+32);break;
                case "tasks":naturalWidth=apps*tasks.Width;naturalHeight=tasks.Height;break;
                case "spacer":naturalWidth=32;naturalHeight=32;break;
                case "visualizer":naturalWidth=256;naturalHeight=112;break;
                case "nowPlaying":naturalWidth=Format.B(item,"mediaArtwork",true)?344:276;naturalHeight=128;break;
                case "lyrics":naturalWidth=344;naturalHeight=Format.S(item,"lyricContext","both")=="current"?124:168;break;
                case "cpu":naturalWidth=216;naturalHeight=Format.S(item,"cpuChart","history")=="history"?128:96;break;
                case "note":naturalWidth=Math.Max(180,metrics(note).Width+40);break;
                case "launcher":case "activeWindow":case "date":case "startMenu":case "tray":case "uptime":case "notifications":case "brightness":
                case "bluetooth":case "wifi":case "microphone":
                    naturalWidth=Math.Max(144,metrics(BarPreviewSizing.Caption(item,DateTime.Now)).Width+Format.AppTextChrome(item)+24);
                    naturalHeight=type=="activeWindow"&&Format.S(item,"activeText")=="both"?104:86;break;
            }
            width=assignedWidth>0?assignedWidth:Resolve(item,"width",160,area.Width,Math.Min(640,(int)Math.Ceiling(naturalWidth)));
            double body=Math.Max(1,Math.Min(ContentResize.DeviceSize(width,scale),area.Width));
            double pad=ContentResize.CardPadding(body,4320,SystemParameters.HighContrast?0:Format.N(theme,"radius",22),ContentResize.CardBorder(theme,scale),true);
            switch(type){
                case "tasks":naturalHeight=tasks.Height*Math.Ceiling((double)apps/Math.Max(1,(int)(body/tasks.Width)));break;
                case "gpu":naturalHeight=2*pad+23+adapters*(Format.B(item,"gpuShowMemory",true)?38:22)-5;break;
                case "system":
                    int gpuCount=ContentResizeMetrics.GpuNames.Length;
                    var strip=ContentResize.SystemCells(body,pad,gpuCount,ContentResize.SystemCoreCount(item));
                    naturalHeight=strip.Columns>0?strip.Bottom+pad:2*pad+23+55+5+(gpuCount+2)*17-1;break;
                case "cores":columns=Math.Max(1,(int)((body-2*pad)/cell));naturalHeight=2*pad+25+Math.Ceiling((double)coreCount/columns)*cell;break;
                case "note":
                    var text=metrics(note);text.Trimming=TextTrimming.None;text.MaxTextWidth=Math.Max(1,body-2*pad);
                    naturalHeight=Math.Max(88,2*pad+23+text.Height);break;
            }
            int heightDip=(int)Math.Ceiling(naturalHeight);
            if(ContentResize.DeviceSize(heightDip,scale)+.0001<naturalHeight)heightDip++;
            else if(heightDip>1 && ContentResize.DeviceSize(heightDip-1,scale)+.0001>=naturalHeight)heightDip--;
            height=Resolve(item,"height",32,area.Height,Math.Min(4320,heightDip));
            return new Size(width,height);
        }
    }
}
