using System;
using System.Linq;
using System.Windows.Controls;
using System.Windows;
using System.Windows.Media;
using System.Windows.Media.Imaging;
using Json=System.Collections.Generic.Dictionary<string,object>;

namespace DesktopStudio
{
    internal sealed partial class Editor
    {
        internal void TestWidgetContent()
        {
            TestMeltContent();
            TestDesktopCardClip();
            TestGpuResizeStops();
            TestLocalWidgets();
            TestFans();
            var saved=Format.JsonText(layout);var oldHistory=history.ToArray();
            try{
                var active=Format.Widget("activeWindow","top","left",170,38);
                var launcher=Format.Widget("launcher","desktop","left",210,120);
                var date=Format.Widget("date","desktop","left",200,100);
                var records=new[]{active,launcher,date};
                var list=Format.Widgets(layout);list.Clear();foreach(var w in records)list.Add(w);
                var ids=records.Select(w=>Format.S(w,"id")).ToArray();
                SetSelectedIds(ids.Take(1));
                if(!MergedElements(Side).OfType<TextBlock>().Any(t=>t.Text=="Application icon"))
                    throw new Exception("Active window lacks an application icon control.");
                if(!Equals(MergedControl<ComboBox>("Application icon").SelectedItem,"App icon") || active.ContainsKey("appIconMode"))
                    throw new Exception("Old profiles must display the app icon without writing a new setting.");
                SetSelectedIds(ids);
                var before=Format.JsonText(layout);int changes=history.Count;
                MergedControl<ComboBox>("Application icon").SelectedItem="Hidden";
                if(records.Take(2).Any(w=>Format.S(w,"appIconMode")!="hidden") || date.ContainsKey("appIconMode") || history.Count!=changes+1)
                    throw new Exception("App icon edits must be scoped to matching widgets in one change.");
                Undo();if(Format.JsonText(layout)!=before)throw new Exception("Content Undo lost sparse settings.");
                active=Format.Each(layout).First(w=>Format.S(w,"type")=="activeWindow");
                var theme=Format.EffectiveTheme(layout,active);
                active["barWidthMode"]="content";active["barHeightMode"]="content";
                Func<Size> measure=()=>BarPreviewSizing.Measure(active,theme,"top","flush",new Size(1600,900));
                active["appIconSize"]=32;
                Size withIcon=measure();active["appIconMode"]="hidden";
                if(withIcon.Width-measure().Width!=39 || withIcon.Height<40 || measure().Height!=36)
                    throw new Exception("Active icon geometry and fit sizing disagree.");
                var stamp=new DateTime(2025,7,15,19,3,0);
                date["dateFormat"]="iso";
                if(BarPreviewSizing.Caption(date,stamp)!="2025-07-15")throw new Exception("ISO date depends on locale.");
                active["activeText"]="both";
                if(BarPreviewSizing.Caption(active,stamp)!="Project notes · Notepad")throw new Exception("Combined active title must include the app name.");
                CheckContentArtwork("activeWindow","appIconMode","hidden","app",170,36);
                CheckContentArtwork("clock","clockShowDate",true,false,340,158);
                CheckContentArtwork("clock","clockFormat","12h","24h",170,36);
                CheckContentArtwork("date","dateFormat","iso","weekday",230,88);
                CheckContentArtwork("cores","coreLabels","usage","none",320,158);
                CheckContentArtwork("cores","logicalThreads",false,true,320,158);
                CheckContentArtwork("system","systemCores","off","physical",340,340);
                CheckContentArtwork("cpu","cpuChart","meter","none",300,145);
                CheckContentArtwork("gpu","gpuShowMemory",true,false,260,135);
                CheckContentArtwork("network","networkValue","receive","both",300,145);
                CheckContentArtwork("memory","memoryValue","available","percent",260,122);
                CheckContentArtwork("visualizer","visualizerBands",32,8,260,80);
                CheckContentArtwork("nowPlaying","mediaArtwork",false,true,290,140);
                CheckContentArtwork("nowPlaying","mediaSubtitle","album","none",290,140);
                CheckContentArtwork("nowPlaying","mediaCompactSubtitle",false,true,280,36);
                CheckContentArtwork("lyrics","lyricContext","both","current-next",350,240);
                CheckContentArtwork("lyrics","lyricContext","current-next","current",350,240);
                CheckContentArtwork("lyrics","lyricAlign","left","center",350,240);
                CheckContentArtwork("clock","clockSeconds",false,true,170,36);
                CheckContentArtwork("clock","clockSeconds",false,true,340,158);
                CheckContentArtwork("network","networkUnits","bytes","bits",300,145);
                TestReadoutIcon();
                CheckContentArtwork("cores","showLabel",true,false,203,98);
                CheckContentArtwork("cpu","showLabel",true,false,240,120);
                CheckContentArtwork("memory","showLabel",true,false,260,122);
                if(!Format.WidgetContentOptions.Any(o=>o.Key=="showLabel" && o.Applies(Format.Widget("cores","desktop","left",203,98))) ||
                   Format.WidgetContentOptions.Any(o=>o.Key=="showLabel" && o.Applies(Format.Widget("cpu","top","left",160,36))))
                    throw new Exception("Show label must be offered on desktop readout cards only, not on bar readouts.");
                {
                    // Equal leading and trailing insets: the last cell ends at the inner edge.
                    var cells=CoreCells.Measure(203,98,12,16);
                    double end=12+cells.Columns*cells.Width-cells.Gap,bottom=12+25+cells.Rows*cells.Height-cells.Gap;
                    var open=CoreCells.Measure(203,98,12,16,false);
                    if(Math.Abs(end-(203-12))>.001 || Math.Abs(bottom-(98-12))>.001 || open.Rows*open.Height<=cells.Rows*cells.Height+20 ||
                       Math.Abs(12+open.Rows*open.Height-open.Gap-(98-12))>.001)
                        throw new Exception("Processor grid insets are not symmetric.");
                }
                var battery=Format.Widget("battery","top","right",160,36);
                if(BarPreviewSizing.ReadoutDetail(battery)!="On battery")throw new Exception("Battery detail must default to the power source.");
                battery["batterySubtitle"]="time";
                if(BarPreviewSizing.ReadoutDetail(battery)!="3 h 12 min left")throw new Exception("Battery time remaining preview missing.");
                battery["batterySubtitle"]="none";
                if(BarPreviewSizing.ReadoutDetail(battery)!="")throw new Exception("Battery detail line must hide.");
                var legacy=Format.Preset(Format.Presets[0]);var collection=Format.Widgets(legacy);
                foreach(var setting in Format.WidgetContentOptions){
                    collection.Clear();
                    var subject=Format.Widget(setting.Types[0],"desktop","left",280,122);collection.Add(subject);
                    subject[setting.Key]=setting.Flag?(object)0:"bad";
                    bool rejected=false;try{Format.Parse(Format.JsonText(legacy));}catch(FormatException){rejected=true;}
                    if(!rejected)throw new Exception("Invalid content value accepted for "+setting.Key);
                }
                if(Format.WidgetContentOptions.Single(o=>o.Key=="mediaArtwork").Applies(Format.Widget("nowPlaying","top","left",220,36)) ||
                   Format.WidgetContentOptions.Single(o=>o.Key=="clockShowDate").Applies(Format.Widget("clock","top","left",220,92)))
                    throw new Exception("Card-only options were offered on compact widgets.");
            }finally{
                layout=Format.Parse(saved);history.Clear();history.AddRange(oldHistory);
                SetSelectedIds(new string[0]);Save();Refresh();
            }
        }
        // "Show icon" on bar readouts: offered in bars unless the button shows only its icon, the preview
        // drops the icon, and Fit content drops its room (14 + 7 DIP above the 64 DIP minimum).
        static void TestReadoutIcon()
        {
            var option=Format.WidgetContentOptions.Single(o=>o.Key=="showIcon");
            var bar=Format.Widget("brightness","top","right",71,36);
            var labelOff=Format.Widget("volume","top","right",44,36);labelOff["showLabel"]=false;
            if(!option.Applies(bar) || option.Applies(Format.Widget("brightness","desktop","left",200,92)) || option.Applies(labelOff) ||
               option.Applies(Format.Widget("clock","top","right",120,36)))
                throw new Exception("Show icon must be offered for bar readouts with a label only.");
            labelOff["showIcon"]=false;
            if(!Format.ReadoutIcon(labelOff) || Format.ReadoutIcon(new Json(bar){{"showIcon",false}}))
                throw new Exception("An icon-only button must keep its icon; Show icon off must remove it.");
            foreach(var kind in Format.ReadoutIconTypes.Split(' ')){
                if(!BarPreviewSizing.ResponsiveReadout(kind))throw new Exception(kind+" is not a runtime bar readout.");
                CheckContentArtwork(kind,"showIcon",true,false,kind=="brightness"?71:160,36);
            }
            var theme=Format.Skin("Midnight");
            foreach(string style in new[]{"floating","melt"})
            foreach(var kind in new[]{"brightness","volume","battery","vpn","storage"}){
                var item=Format.Widget(kind,"top","right",120,36);item["barWidthMode"]="content";
                double on=BarPreviewSizing.Measure(item,theme,"top",style,new Size(1600,900)).Width;
                item["showIcon"]=false;
                double off=BarPreviewSizing.Measure(item,theme,"top",style,new Size(1600,900)).Width;
                bool longText=kind=="vpn" || kind=="storage";
                if(on<off || !(on>off) && (style=="floating" || longText) || style=="floating" && off>64 && on-off!=21)
                    throw new Exception(kind+" Fit content width ignores Show icon ("+style+": "+on+" / "+off+").");
            }
            if(Format.AppTextChrome(Format.Widget("vpn","top","right",120,48),48)!=24+19+10 ||
               Format.AppTextChrome(Format.Widget("vpn","desktop","left",200,92),48)!=45)
                throw new Exception("A taller bar row must reserve its larger readout icon.");
        }
        static void CheckContentArtwork(string type,string key,object first,object second,int width,int height)
        {
            var w=Format.Widget(type,height<=46?"top":"desktop","left",width,height);
            var theme=Format.Skin("Midnight");
            Func<object,byte[]> render=value=>{
                w[key]=value;
                var art=new WidgetArt(w,theme,height<=46,width,height,new DateTime(2025,7,15,19,3,0),1,new[]{"Integrated graphics","Discrete graphics"});
                var size=new Size(width,height);art.Measure(size);art.Arrange(new Rect(size));art.UpdateLayout();
                var bmp=new RenderTargetBitmap(width,height,96,96,PixelFormats.Pbgra32);bmp.Render(art);
                var pixels=new byte[width*height*4];bmp.CopyPixels(pixels,width*4,0);return pixels;
            };
            if(render(first).SequenceEqual(render(second)))throw new Exception(type+" preview ignored "+key+".");
        }
        static void TestGpuResizeStops()
        {
            var gpu=Format.Widget("gpu","desktop","left",200,120);
            var theme=Format.Skin("Midnight");
            foreach(double scale in new[]{1.0,1.25,1.5,2.0}){
                Func<int,int> size=h=>ContentResize.ReadoutHeight(gpu,theme,200,h,scale,2);
                if(size(83)!=80||size(121)!=118||size(155)!=155)
                    throw new Exception("GPU resize stops must match one and two whole adapters.");
                gpu["gpuShowMemory"]=false;
                if(size(64)!=61||size(89)!=86)throw new Exception("GPU memory toggle did not update row heights.");
                gpu["gpuShowMemory"]=true;
            }
            if(ContentResize.ReadoutHeight(gpu,theme,200,82,1,0)!=82 ||
                ContentResize.ReadoutHeight(gpu,theme,200,115,1,2,116)!=115)
                throw new Exception("Empty inventory or an unreachable row must not introduce a GPU stop.");
            var bar=Format.Widget("gpu","top","center",231,117);
            bar["barHeightMode"]="fixed";
            if(ContentResize.ReadoutHeight(bar,theme,231,117,1,2,120,"top")!=117)
                throw new Exception("The second GPU exceeds the bar height limit and must not attract a resize.");
            Func<int,string,byte[]> render=(height,second)=>{
                var box=new Size(200,height);
                var art=new WidgetArt(gpu,theme,false,200,height,new DateTime(2025,7,15),1,new[]{"First",second});
                art.Measure(box);art.Arrange(new Rect(box));art.UpdateLayout();
                var image=new RenderTargetBitmap(200,height,96,96,PixelFormats.Pbgra32);
                image.Render(art);var pixels=new byte[200*height*4];image.CopyPixels(pixels,800,0);
                return pixels;
            };
            if(!render(117,"Second").SequenceEqual(render(117,"Alternate"))||render(118,"Second").SequenceEqual(render(118,"Alternate")))
                throw new Exception("The second GPU must first appear at its exact resize stop.");
        }
        static void TestDesktopCardClip()
        {
            const int side=128;
            var stamp=new DateTime(2025,7,15);
            var theme=Format.Skin("Midnight");
            theme["panel"]=theme["background"]="#000000";
            theme["border"]=theme["accent"]="#FFFFFF";
            theme["muted"]=theme["accent2"]=theme["text"]="#00FF00";
            foreach(string finish in new[]{"outline","soft"})
            foreach(int radius in new[]{64,0})
            foreach(double dpi in new[]{1.0,1.25,1.5,2.0})
            foreach(int cardHeight in new[]{44,128})
            foreach(double zoom in new[]{1.0,.375}){
                theme["finish"]=finish;theme["radius"]=radius;
                double scale=dpi*zoom;
                double scaledWidth=side*scale,scaledHeight=cardHeight*scale;
                double left=zoom<1?.375:0,top=zoom<1?.625:0;
                int width=(int)Math.Ceiling(scaledWidth+left),height=(int)Math.Ceiling(scaledHeight+top);
                Func<string,byte[]> render=type=>{
                    var item=Format.Widget(type,"desktop","left",side,cardHeight);
                    var art=new WidgetArt(item,theme,false,side,cardHeight,stamp){Width=side*zoom,Height=cardHeight*zoom};
                    var canvas=new Canvas();
                    VisualTreeHelper.SetRootDpi(canvas,new DpiScale(dpi,dpi));
                    canvas.Children.Add(art);art.RenderTransform=new TranslateTransform(left/dpi,top/dpi);
                    var size=new Size(width/dpi,height/dpi);
                    canvas.Measure(size);canvas.Arrange(new Rect(size));canvas.UpdateLayout();
                    var image=new RenderTargetBitmap(width,height,96*dpi,96*dpi,PixelFormats.Pbgra32);
                    image.Render(canvas);
                    var pixels=new byte[width*height*4];image.CopyPixels(pixels,width*4,0);return pixels;
                };
                var bare=render("spacer");var populated=render(cardHeight==side?"cores":"visualizer");
                double stroke=Math.Max(1,Math.Round((finish=="outline"||SystemParameters.HighContrast?2:1.5)*scale,MidpointRounding.AwayFromZero));
                double inset=stroke+Math.Max(0,Math.Min(radius*scale,scaledHeight/2)-stroke)*(1-1/Math.Sqrt(2));
                var border=SystemParameters.HighContrast?SystemColors.HighlightColor:
                    finish=="outline"?Colors.White:Color.FromRgb(191,191,191);
                int interiorChanges=0;
                for(int y=0;y<height;y++)for(int x=0;x<width;x++){
                    int offset=(y*width+x)*4;
                    bool changed=false,dimmed=false;
                    for(int ch=0;ch<4;ch++){
                        int delta=populated[offset+ch]-bare[offset+ch];
                        if(Math.Abs(delta)>8)changed=true;
                        if(delta < -8)dimmed=true;
                    }
                    if(!changed)continue;
                    bool solidStroke=bare[offset+3]==255 && bare[offset]==border.B && bare[offset+1]==border.G && bare[offset+2]==border.R;
                    // Artwork over black can only brighten a partly covered stroke pixel if its coverage is preserved.
                    if(bare[offset+3]==0 || solidStroke || (!SystemParameters.HighContrast && dimmed))
                        throw new Exception("Desktop card content altered the frame at "+x+","+y+" ("+finish+", radius "+radius+", DPI "+dpi+", zoom "+zoom+", "+cardHeight+" high).");
                    if(cardHeight==side && Math.Min(x+1.5-left,y+1.5-top)<inset)
                        throw new Exception("The per-core heading or grid falls outside its corner padding.");
                    interiorChanges++;
                }
                if(interiorChanges==0)throw new Exception("The desktop preview clip discarded the artwork.");
            }
        }
    }
}
