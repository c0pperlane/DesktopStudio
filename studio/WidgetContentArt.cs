using System;
using System.Threading.Tasks;
using System.Windows;
using System.Windows.Media;

namespace DesktopStudio
{
    internal sealed partial class WidgetArt
    {
        Task<ImageSource> launcherImage;
        bool requestedLauncher;
        ImageSource ApplicationImage(string type)
        {
            if(hc || Format.S(widget,"appIconMode","app")!="app")return null;
            if(type=="activeWindow")return TaskPreviewIcons.Get(1);
            if(!requestedLauncher){
                requestedLauncher=true;launcherImage=TaskPreviewIcons.Launcher(Format.S(widget,"path"));
                if(launcherImage!=null && !launcherImage.IsCompleted)
                    launcherImage.ContinueWith(task=>{
                        if(!Dispatcher.HasShutdownStarted)Dispatcher.BeginInvoke((Action)InvalidateVisual);
                    },TaskScheduler.Default);
            }
            return launcherImage!=null && launcherImage.Status==TaskStatus.RanToCompletion?launcherImage.Result:null;
        }


        void MeltContentFace(string type,double w,double h,bool fitted)
        {
            var row=new BarPreviewSizing.MeltRow(widget,w,h,fitted);
            // The inspector Viewbox and the shift into the Melt body both affect pixel placement.
            double ox=originX+(baseWidth-w)/2,oy=originY+(baseHeight-h)/2;
            double margin=BarPreviewSizing.SnapMelt(row.Inset,0,pixelsX);
            double left=BarPreviewSizing.SnapMelt(0,ox,pixelsX)+margin,right=BarPreviewSizing.SnapMelt(w,ox,pixelsX)-margin;
            if(row.Icon>0){
                var bounds=row.IconBounds(attachedEdge,w,h,Format.N(theme,"radius",22),pixelsX,pixelsY,ox,oy);
                if(!bounds.IsEmpty){
                    var image=Format.AppContent(widget)?ApplicationImage(type):null;
                    if(image!=null)dc.DrawImage(image,bounds);
                    else{
                        var color=type=="memory" || type=="network" || type=="volume"?secondary:accent;
                        CompactGlyph(type,bounds.X,bounds.Y,bounds.Width,iconOverride??color);
                    }
                    left=bounds.Right+BarPreviewSizing.SnapMelt(6,0,pixelsX);
                }
            }
            if(row.IconOnly || left>=right)return;
            bool clock=type=="clock",date=type=="date";
            double size=clock?16:14;
            if(!fitted)size=Math.Min(size,h*(clock?.47:.53));
            Text(BarPreviewSizing.Caption(widget,time),left,0,size,ink,right-left,clock||date?bold:face,h,
                !fitted && (clock || (date && Format.S(widget,"dateFormat")=="long") ||
                    (type=="network" && Format.S(widget,"networkValue")=="both")),fitted);
        }

        // Mirrors the runtime's bar row for single readouts: one row at any bar height, with a level
        // line from 44 DIP, the detail on a second line from 56 DIP, or after a " · " when it fits.
        void ReadoutRow(string type,double w,double h)
        {
            if(type=="brightness" && !Format.B(widget,"brightnessShowPercent",true) && w<74 && Format.ReadoutIcon(widget)){CompactRow(type,"",w,h);return;}
            double pad=h<=46?Math.Min(12,Math.Min(h*.3125,w*.16)):Math.Min(Math.Min(Math.Max(9,Math.Min(21,w*.06)),w*.13),h*.17);
            var color=type=="memory" || type=="volume"?secondary:accent;
            double iconSize=Math.Max(14,Math.Min(24,Math.Round(h*.4,MidpointRounding.AwayFromZero)));
            double left=pad,right=w-pad;
            if(w>=60 && Format.ReadoutIcon(widget)){
                CompactGlyph(type,pad,(h-iconSize)/2,iconSize,iconOverride??color);
                left=pad+iconSize+Math.Round(iconSize*.5,MidpointRounding.AwayFromZero);
            }
            string value=type=="gpu"&&gpuNames.Length>0?"17%  "+gpuNames[0]:BarPreviewSizing.BarCaption(widget,time);
            double size=Math.Min(Math.Max(14,Math.Min(20,h*.3)),h*.53);
            if(BarPreviewSizing.ReadoutLevelShown(widget,h)){
                double y=h-Math.Max(3,h*.07),level=Math.Max(0,Math.Min(1,BarPreviewSizing.ReadoutLevel(widget)));
                Brush lane=hc?muted:Solid(Mix(((SolidColorBrush)track).Color,((SolidColorBrush)muted).Color,.25));
                if(w-2*pad>0){
                    dc.DrawRoundedRectangle(lane,null,new Rect(pad,y-1,w-2*pad,2),1,1);
                    dc.DrawRoundedRectangle(hc?ink:color,null,new Rect(pad,y-1,(w-2*pad)*level,2),1,1);
                }
            }
            string detail=BarPreviewSizing.ReadoutDetail(widget);
            Func<string,double> measure=s=>new FormattedText(s,System.Globalization.CultureInfo.CurrentCulture,FlowDirection.LeftToRight,
                face,size,ink,VisualTreeHelper.GetDpi(this).PixelsPerDip).WidthIncludingTrailingWhitespace;
            var placement=BarPreviewSizing.ReadoutPlacement(widget,value,h,right-left,measure);
            if(placement==BarPreviewSizing.ReadoutLayout.TwoLines){
                double middle=h*.54;
                // A value that already carries its detail ("Mic · Teams") shows the card's value over it.
                Text(BarPreviewSizing.CompactCarriesDetail(widget)?BarPreviewSizing.Caption(widget,time):value,left,h*.08,size,ink,right-left,face,middle-h*.08);
                Text(detail,left,middle-2,Math.Max(11,size*.72),muted,right-left,face,h*.9-(middle-2));
                return;
            }
            if(placement==BarPreviewSizing.ReadoutLayout.Inline)value+=" · "+detail;
            Text(value,left,0,size,ink,right-left,face,h);
        }
        // Mirrors the runtime's Playback progress: a track that spans the given width, with times when it fits.
        void ProgressFace(double w,double h)
        {
            double pad=Math.Min(12,Math.Max(6,w*.05)),y=h/2,left=pad,right=w-pad;
            bool card=!compact && h>46;
            if(card){
                Text(Format.Song,pad,pad,Math.Max(13,Math.Min(19,w*.06)),ink,w-2*pad,bold,26);
                y=h-pad-9;
            }
            if(w-2*pad>=170){
                Text("1:24",left,y-9,11,muted,40,face,18);
                Text("-1:48",right-46,y-9,11,muted,46,face,18,false,false,TextAlignment.Right);
                left+=44;right-=48;
            }
            double thick=card?4:Math.Max(3,Math.Min(5,h*.09));
            if(right-left<4)return;
            dc.DrawRoundedRectangle(Solid(Mix(C(ThemeColor(theme,"panel")),C(ThemeColor(theme,"muted")),.35)),null,new Rect(left,y-thick/2,right-left,thick),thick/2,thick/2);
            dc.DrawRoundedRectangle(accent,null,new Rect(left,y-thick/2,(right-left)*.44,thick),thick/2,thick/2);
        }
        // Mirrors the runtime's System area: sample tray icons, the Wi-Fi / volume / battery cluster, then time over date.
        void SystemAreaFace(double w,double h)
        {
            var parts=BarPreviewSizing.SystemArea(widget,h,time);
            double scale=Math.Min(1,w/Math.Max(1,parts.Total));
            double x=0;
            double cell=parts.Tray/3;
            for(int i=0;i<3;i++){
                double s=Math.Min(cell*.62,h*.5)*scale;
                dc.DrawRoundedRectangle(Solid(Mix(C(ThemeColor(theme,"accent")),C(ThemeColor(theme,"panel")),.25*i)),null,
                    new Rect(x+i*cell*scale+(cell*scale-s)/2,(h-s)/2,s,s),s*.25,s*.25);
            }
            x+=parts.Tray*scale;
            double icon=parts.Icon*scale,gap=parts.Gap*scale;
            double cx=x+(parts.Cluster*scale-(3*icon+2*gap))/2;
            foreach(string glyph in new[]{"","",""}){
                Text(glyph,cx,(h-icon)/2,icon,ink,icon*1.5,symbols,icon);
                cx+=icon+gap;
            }
            x+=parts.Cluster*scale;
            double room=Math.Max(0,w-x-4);
            if(parts.TwoLines){
                double line=Math.Min(h/2,17),top=(h-2*line)/2;
                Text(parts.Time,x+2,top,12.5,ink,room,face,line,false,false,TextAlignment.Center);
                Text(parts.Date,x+2,top+line,12,ink,room,face,line,false,false,TextAlignment.Center);
            }else Text(parts.Time,x+2,0,12.5,ink,room,face,h,false,false,TextAlignment.Center);
        }
        // Mirrors the runtime's centred icon for bar buttons with "Show label" off.
        void IconOnlyFace(string type,double w,double h)
        {
            double desired=Format.AppContent(widget)?Format.N(widget,"appIconSize",16):Math.Max(14,Math.Min(24,Math.Round(h*.4)));
            double size=Math.Max(1,Math.Min(desired,Math.Min(w,h)-4));
            double x=(w-size)/2,y=(h-size)/2;
            var image=Format.AppContent(widget)?ApplicationImage(type):null;
            if(image!=null)dc.DrawImage(image,new Rect(x,y,size,size));
            else CompactGlyph(type,x,y,size,iconOverride??(type=="volume"?secondary:accent));
        }
        void AppContentFace(string type,double w,double h,bool fitted)
        {
            bool compactRow=h<=46 || fitted;
            bool subtitle=!compactRow && h>=84 && type=="activeWindow" && Format.S(widget,"activeText")=="both";
            string label=type=="activeWindow"?Format.PreviewWindow(widget,!subtitle):BarPreviewSizing.Caption(widget,time);
            double pad=compactRow?Math.Min(12,Math.Min(h*.3125,w*.16)):Math.Min(Math.Min(21,Math.Max(9,w*.06)),Math.Min(w*.13,h*.17));
            pad=Math.Max(pad,cornerInset);
            double top=compactRow?0:h<66?21:pad+21;
            double bottom=compactRow?h:h<66?h-3:h-pad;
            if(!compactRow){double y=Math.Max(1,top-23);Text(Format.Label(type),pad,y,12,muted,w-2*pad,bold,top-y);}
            double left=pad,room=bottom-top;
            double size=Math.Min(Format.N(widget,"appIconSize",16),Math.Min(room-4,w-2*pad-19));
            if(Format.DrawAppIcon(widget)&&size>=8){
                double y=top+(room-size)/2;
                var image=ApplicationImage(type);
                if(image!=null)dc.DrawImage(image,new Rect(left,y,size,size));
                else CompactGlyph(type,left,y,size,iconOverride??accent);
                left+=size+7;
            }
            if(room<1)return;
            double center=(top+bottom)/2,captionTop=subtitle?Math.Max(top,center-25):top,captionBottom=subtitle?center+4:bottom;
            Text(label,left,captionTop,compactRow?14:Math.Min(23,Math.Max(14,w*.07)),ink,w-pad-left,
                compactRow?face:bold,Math.Max(1,captionBottom-captionTop),false,fitted);
            if(subtitle)Text(Format.SampleApp,left,captionBottom,13,muted,w-pad-left,face,Math.Max(1,bottom-captionBottom));
        }

        void MediaSample(string type,double w,double h,double pad,double top)
        {
            double left=pad,bottom=h-pad,width=w-2*pad;
            if(bottom-top<=1 || width<=2)return;
            if(type=="nowPlaying"){
                string subtitle=Format.PreviewSubtitle(widget);
                double size=Math.Max(0,Math.Min(160,Math.Min(bottom-top,Math.Min(w*.36,w-2*pad-113))));
                if(Format.B(widget,"mediaArtwork",true)&&w>=188&&h>=80&&size>=29){
                    double y=top+(bottom-top-size)/2;
                    dc.DrawRoundedRectangle(track,null,new Rect(left,y,size,size),Math.Min(9,size*.15),Math.Min(9,size*.15));
                    var center=new Point(left+size/2,y+size/2);
                    foreach(double scale in new[]{.36,.31,.245})Ring(center,size*scale,muted,1);
                    dc.DrawEllipse(accent,null,center,size*.14,size*.14);
                    dc.DrawEllipse(track,null,center,size*.035,size*.035);
                    left+=size+Math.Min(14,w*.045);
                }
                bool detailed=w>=188&&h>=80;
                if(detailed && Format.B(widget,"mediaControls",true) && bottom-top>=82 && w-pad-left>=98){
                    double y=bottom-28;
                    for(int i=0;i<3;i++){
                        double x=left+34*i,cx=x+15,cy=y+14;
                        if(i==1){
                            dc.DrawRoundedRectangle(track,null,new Rect(x,y,30,28),8,8);
                            Line(cx-3,cy-5,cx-3,cy+5,ink,2.5);Line(cx+3,cy-5,cx+3,cy+5,ink,2.5);
                        }else{
                            double dir=i==0?-1:1,rear=cx-3.5*dir,front=cx+3.5*dir;
                            Line(rear,cy-5,rear,cy+5,ink,1.6);Line(rear,cy-5,front,cy,ink,1.6);Line(front,cy,rear,cy+5,ink,1.6);
                            Line(cx+6.5*dir,cy-5,cx+6.5*dir,cy+5,ink,1.6);
                        }
                    }
                    bottom-=33;
                }
                if((!detailed&&h<84)||(detailed&&
                    (Format.B(widget,"mediaArtwork",true)?size<29:bottom-top<35)))subtitle="";
                double subHeight=subtitle.Length>0?Math.Min(22,(bottom-top)*.45):0;
                double middle=(top+bottom)/2;
                double titleHeight=Math.Min(29,Math.Max(12,bottom-top-subHeight));
                Text(Format.Song,left,middle-(titleHeight+subHeight)/2,Math.Min(23,Math.Max(13,w*.065)),ink,w-pad-left,bold,titleHeight);
                if(subHeight>0)Text(subtitle,left,middle+(titleHeight-subHeight)/2,13,muted,w-pad-left,face,subHeight);
            }else{
                if(h>=118){Text(Format.Song+" · "+Format.Artist,pad,bottom-19,12,muted,width,face,19);bottom-=24;}
                string mode=Format.S(widget,"lyricContext","both");
                double room=bottom-top;
                if(room<=0)return;
                var alignment=Format.S(widget,"lyricAlign","left")=="center"?TextAlignment.Center:TextAlignment.Left;
                Func<string,double,Typeface,Brush,FormattedText> measure=(value,size,weight,color)=>
                    new FormattedText(value,System.Globalization.CultureInfo.CurrentCulture,FlowDirection.LeftToRight,
                        weight,size,color,VisualTreeHelper.GetDpi(this).PixelsPerDip){MaxTextWidth=width,TextAlignment=alignment};
                var main=measure(Format.Lyric,Math.Min(Math.Max(12,room*.66),Math.Min(23,Math.Max(16,w*.076))),bold,ink);
                var past=new System.Collections.Generic.List<FormattedText>();
                var future=new System.Collections.Generic.List<FormattedText>();
                double mainHeight=Math.Min(room,Math.Ceiling(main.Height)),before=0,after=0;
                dc.PushClip(new RectangleGeometry(new Rect(pad,top,width,room)));
                string[] previous={Format.PrevLine,"A light on every floor","The streets are quiet","Crossing the square","Waiting for dawn"};
                Action<double> fillPast=budget=>{
                    while(past.Count<previous.Length){
                        var row=measure(previous[past.Count],14,face,muted);double step=Math.Ceiling(row.Height)+5;
                        if(before+step>budget)break;
                        past.Add(row);before+=step;
                    }
                };
                if(mode=="both")fillPast((room-mainHeight)*.45);
                if(mode!="current")foreach(string value in new[]{Format.NextLine,"The station clock is slow","A signal turns to green","Footsteps on the stairs","One more stop to go","Daylight through the glass","A door swings open"}){
                    var row=measure(value,14,face,muted);double step=Math.Ceiling(row.Height)+5;
                    if(before+mainHeight+after+step>room)break;
                    future.Add(row);after+=step;
                }
                if(mode=="both")fillPast(room-mainHeight-after);
                for(int i=past.Count-1;i>=0;i--){dc.DrawText(past[i],new Point(pad,top));top+=Math.Ceiling(past[i].Height)+5;}
                dc.DrawText(main,new Point(pad,top));top+=mainHeight+5;
                foreach(var row in future){dc.DrawText(row,new Point(pad,top));top+=Math.Ceiling(row.Height)+5;}
                dc.Pop();
            }
        }

        void ReadoutSample(string type,double width,double height)
        {
            double w=ContentResize.DeviceSize(width,monitorScale),h=ContentResize.DeviceSize(height,monitorScale);
            double border=ContentResize.CardBorder(theme,monitorScale);
            double pad=ContentResize.CardPadding(w,h,hc?0:Format.N(theme,"radius",22),border,!compact);
            bool gpu=type=="gpu",icon=w>=126;
            Brush tone=gpu?accent:secondary;
            if(icon)Glyph(type,pad,pad+2,13,tone);
            double headingLeft=pad+(icon?21:0),top=pad+23;
            Text(Format.Label(type),headingLeft,pad-3,12,muted,w-pad-headingLeft,bold,23);
            if(gpu){
                if(gpuNames.Length==0){Text("Unavailable",pad,top,13,muted,w-2*pad,face,17);return;}
                bool memory=Format.B(widget,"gpuShowMemory",true);
                int rows=ContentResize.GpuRows(h,pad,memory,gpuNames.Length);
                if(rows==0){Text("17%  "+gpuNames[0],pad,top,13,ink,w-2*pad,bold,Math.Max(1,h-pad-top),true);return;}
                for(int i=0;i<rows;i++){
                    Text(gpuNames[i],pad,top,13,ink,w-55-pad,bold,17,true);
                    Text(i%2==0?"17%":"32%",w-50,top,12,accent,Math.Max(0,54-pad),bold,17);
                    if(memory)Text(i%2==0?"2.0 GiB / 6.0 GiB":"1.2 GiB / 8.0 GiB",pad,top+17,11,muted,w-2*pad,face,16);
                    top+=memory?38:22;
                }
                return;
            }
            int lines=ContentResize.SystemRows(w,h,pad,gpuNames.Length);
            if(lines<0){Text("CPU  28%",pad,top,18,ink,w-2*pad,bold,Math.Max(1,h-pad-top),true);return;}
            double bottom=Math.Min(top+55,h-pad),cell=(w-2*pad-8)/2;
            for(int i=0;i<2;i++){
                double x=pad+i*(cell+8);
                dc.DrawRoundedRectangle(track,null,new Rect(x,top,cell,Math.Max(1,bottom-top)),9,9);
                Text(i==0?"CPU":"Memory",x+8,top+2,11,muted,cell-13,face,17);
                Text(i==0?"28%":"24.2 GiB",x+8,top+16,Math.Min(23,Math.Max(11,(bottom-top)*.4)),ink,
                    cell-14,bold,Math.Max(1,bottom-top-18),true);
            }
            for(int i=0;i<lines;i++){
                double y=bottom+5+i*17;
                if(i<gpuNames.Length){
                    Text(gpuNames[i],pad,y,12,muted,w-pad-56,face,16,true);
                    Text(i%2==0?"17%":"32%",w-51,y,12,ink,55-pad,bold,16);
                }else Text(i==gpuNames.Length?"Disk  2.4 MiB/s":"↓ 1.2 MiB/s    ↑ 420 KiB/s",pad,y,12,muted,w-2*pad,face,16);
            }
            int count=ContentResize.SystemCoreCount(widget);
            var grid=ContentResize.SystemCells(w,pad,gpuNames.Length,count);
            if(grid.Fits(h,pad)){
                string unit=Format.S(widget,"systemCores")=="logical"?" logical processors":" physical cores";
                Text(count+unit,pad,grid.Heading,11,muted,w-2*pad,bold,18);
                for(int i=0;i<count;i++){
                    double load=(12+i*17%67)/100.0;
                    var color=hc?(load>.5?ink:track):Solid(Mix(((SolidColorBrush)track).Color,((SolidColorBrush)secondary).Color,.1+load*.88));
                    double x=pad+i%grid.Columns*(grid.Cell+ContentResize.SystemCoreStrip.Gap);
                    double y=grid.Top+i/grid.Columns*(grid.Cell+ContentResize.SystemCoreStrip.Gap);
                    dc.DrawRoundedRectangle(color,null,new Rect(x,y,grid.Cell,grid.Cell),3,3);
                }
            }
        }

        void HardwareSample(double w,double h,double pad,double top)
        {
            double width=w-2*pad,bottom=h-pad;
            if(width<3 || bottom<=top)return;
            string chart=Format.S(widget,"cpuChart","history");
            bool graph=chart=="history" && h>100, meter=chart!="none" && !graph && h>=86;
            double bar=graph?Math.Min(32,h*.21):meter?8:0;
            bool subtitle=h>=84;
            double end=Math.Max(top+10,Math.Min(top+49,bottom-bar-(subtitle?18:0)));
            if(h<66){top=Format.CardCaption(widget)?21:Math.Max(3,pad*.5)+2;end=h-3;}
            Text("28%",pad,top-2,Math.Min(34,Math.Max(12,(end-top)*.78)),ink,width,bold,Math.Max(1,end-top+2));
            if(subtitle)Text("8 cores",pad,end,13,muted,width,face,Math.Max(1,Math.Min(bottom-bar-end,22)));
            if(graph){
                var previous=new Point(pad,bottom-bar*.3);
                for(int i=1;i<20;i++){
                    var at=new Point(pad+width*i/19,bottom-bar*(.15+.53*Math.Abs(Math.Sin(i*.53))+.18*Math.Sin(i*.9)));
                    Line(previous,at,accent,1.75);previous=at;
                }
            }else if(meter){
                dc.DrawRoundedRectangle(track,null,new Rect(pad,bottom-4,width,4),2,2);
                dc.DrawRoundedRectangle(accent,null,new Rect(pad,bottom-4,width*.28,4),2,2);
            }
        }
    }
}
