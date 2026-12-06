using System;
using System.Linq;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Media;
using System.Windows.Media.Imaging;
using Json=System.Collections.Generic.Dictionary<string,object>;

namespace DesktopStudio
{
    internal sealed partial class Editor
    {
        static byte[] TaskPixels(Json widget,Json theme)
        {
            var size=new Size(288,48);
            var art=new WidgetArt(widget,theme,true,size.Width,size.Height,new DateTime(2025,1,1));
            art.Measure(size);art.Arrange(new Rect(size));art.UpdateLayout();
            var image=new RenderTargetBitmap(288,48,96,96,PixelFormats.Pbgra32);
            image.Render(art);
            var bytes=new byte[288*48*4];image.CopyPixels(bytes,288*4,0);return bytes;
        }
        internal void TestTaskButtons()
        {
            string original=Format.JsonText(layout);
            var undo=history.ToArray();
            try {
                TestTaskHighlight();
                var apps=Format.Widget("tasks","dock","left",360,40);
                var peer=Format.Widget("tasks","dock","right",192,36);
                var clock=Format.Widget("clock","top","center",104,36);
                var list=Format.Widgets(layout);list.Clear();list.Add(apps);list.Add(peer);list.Add(clock);
                string[] ids=new[]{apps,peer,clock}.Select(w=>Format.S(w,"id")).ToArray();
                SetSelectedIds(ids.Take(1));
                if(!MergedElements(Side).OfType<TextBlock>().Any(t=>t.Text=="Task buttons"))
                    throw new Exception("Running apps is missing its task button settings.");
                if(!Equals(MergedControl<ComboBox>("Button content").SelectedItem,"Icons and names") ||
                    !Equals(MergedControl<ComboBox>("Active indicator").SelectedItem,"Underline") ||
                    !Equals(MergedControl<TextBox>("Icon size (DIP)").Text,"16") ||
                    !Equals(MergedControl<ComboBox>("Window list spacing").SelectedItem,"Comfortable"))
                    throw new Exception("Previous profiles must load the default task appearance.");
                // Icons with names align as one group, so the default buttons offer label alignment too.
                if(apps.ContainsKey("taskButtonStyle") || !MergedElements(Side).OfType<ComboBox>().Any(c=>System.Windows.Automation.AutomationProperties.GetName(c)=="Label alignment"))
                    throw new Exception("Label alignment should be available whenever buttons show names.");
                var theme=Format.EffectiveTheme(layout,apps);
                Func<Size> measure=()=>BarPreviewSizing.Measure(apps,theme,"bottom","flush",new Size(1280,800));
                Size initial=measure();
                var normal=TaskPixels(apps,theme);
                apps["taskLabelAlignment"]="left";
                var leftGroup=TaskPixels(apps,theme);
                apps["taskLabelAlignment"]="right";
                if(leftGroup.SequenceEqual(TaskPixels(apps,theme)) || leftGroup.SequenceEqual(normal))
                    throw new Exception("Label alignment must move an icon and its name together, centred by default.");
                apps.Remove("taskLabelAlignment");
                MergedControl<ComboBox>("Button content").SelectedItem="Icons only";
                Size compact=measure();
                if(compact.Width!=108 || compact.Height!=36 || initial.Width!=288 || normal.SequenceEqual(TaskPixels(apps,theme)))
                    throw new Exception("Icons only must draw and measure compact app buttons.");
                TypeMerged("Icon size (DIP)","32");
                Size large=measure();
                if(large.Width!=132 || large.Height!=47)throw new Exception("Large icon metrics differ from the native dock.");
                if(BarPreviewSizing.Measure(apps,theme,"bottom","flush",new Size(1280,800),90).Height!=94)
                    throw new Exception("Large icons should wrap into two rows at 90 DIP.");
                var icons=TaskPixels(apps,theme);
                MergedControl<ComboBox>("Active indicator").SelectedItem="Dot";
                var dots=TaskPixels(apps,theme);
                if(icons.SequenceEqual(dots))throw new Exception("The active dot did not change the preview.");
                MergedControl<ComboBox>("Active indicator").SelectedItem="None";
                if(dots.SequenceEqual(TaskPixels(apps,theme)))throw new Exception("The active dot could not be hidden.");
                MergedControl<ComboBox>("Button content").SelectedItem="Names only";
                if(apps.ContainsKey("taskLabelAlignment") || !Equals(MergedControl<ComboBox>("Label alignment").SelectedItem,"Center"))
                    throw new Exception("Names-only buttons must default to Center for existing layouts.");
                var named=TaskPixels(apps,theme);
                if(named.SequenceEqual(icons) || named.SequenceEqual(normal) || measure()!=initial)
                    throw new Exception("Names only must draw labels at the original cell size.");
                if(MergedElements(Side).OfType<TextBox>().Any(t=>System.Windows.Automation.AutomationProperties.GetName(t)=="Icon size (DIP)"))
                    throw new Exception("Names only should hide the inactive icon size field.");
                SetSelectedIds(ids);
                string before=Format.JsonText(layout);int count=history.Count;
                MergedControl<ComboBox>("Window list").SelectedItem="Titles and window state";
                if(Format.S(apps,"taskMenuDetail")!="status" || Format.S(peer,"taskMenuDetail")!="status" ||
                   clock.ContainsKey("taskMenuDetail") || history.Count!=count+1)
                    throw new Exception("Window list settings must apply to selected task widgets in one edit.");
                MergedControl<ComboBox>("Window list spacing").SelectedItem="Compact";
                if(Format.S(peer,"taskMenuDensity")!="compact" || clock.ContainsKey("taskMenuDensity"))
                    throw new Exception("Popup density was not scoped to task widgets.");
                MergedControl<ComboBox>("Label alignment").SelectedItem="Right";
                var reloaded=Format.Each(Format.Parse(Format.JsonText(layout))).First();
                // The peer shows icons and names, so it aligns too; the clock is not a task widget.
                bool peerNamed=Format.S(peer,"taskButtonStyle","icon-label")!="icon";
                if(Format.S(reloaded,"taskLabelAlignment")!="right" || peer.ContainsKey("taskLabelAlignment")!=peerNamed ||
                   clock.ContainsKey("taskLabelAlignment") || history.Count!=count+3)
                    throw new Exception("Label alignment must persist for just the named task widgets in the selection.");
                Undo();Undo();Undo();
                if(Format.JsonText(layout)!=before)throw new Exception("Undo must restore original task settings.");
                foreach(var setting in new[]{"taskButtonStyle","taskLabelAlignment","taskIndicator","taskMenuDetail","taskMenuDensity","taskIconSize"}){
                    var current=Format.Each(layout).First();
                    current[setting]=setting=="taskIconSize"?(object)33:"invalid";
                    bool rejected=false;try{Format.Parse(Format.JsonText(layout));}catch(FormatException){rejected=true;}
                    if(!rejected)throw new Exception("Invalid "+setting+" was accepted.");
                    layout=Format.Parse(before);
                }
            }finally{
                layout=Format.Parse(original);history.Clear();history.AddRange(undo);
                SetSelectedIds(new string[0]);Save();Refresh();
            }
        }
        static void TestTaskHighlight()
        {
            if(SystemParameters.HighContrast)return;
            var tasks=Format.Widget("tasks","dock","left",288,36);
            tasks["taskButtonStyle"]="label";
            var theme=Format.Skin("Midnight");
            theme["background"]="#000000";theme["accent"]="#F0F0F0";theme["border"]="#B38537";theme["radius"]=22;
            foreach(double scale in new[]{1.0,1.25,1.5,2.0}){
                CheckTaskCellGeometry(scale);
                foreach(var align in new[]{"default","left","right"}){
                    if(align=="default")tasks.Remove("taskLabelAlignment");else tasks["taskLabelAlignment"]=align;
                    CheckTaskLabelPositions(tasks,theme,scale,align);
                }
                tasks.Remove("taskLabelAlignment");
                int width=(int)(288*scale),height=(int)(36*scale);
                var art=new WidgetArt(tasks,theme,true,288,36,new DateTime(2025,1,1));
                VisualTreeHelper.SetRootDpi(art,new DpiScale(scale,scale));
                art.SetAttachment("bottom","flush");
                art.Measure(new Size(288,36));art.Arrange(new Rect(0,0,288,36));art.UpdateLayout();
                var target=new RenderTargetBitmap(width,height,96*scale,96*scale,PixelFormats.Pbgra32);
                target.Render(art);
                var pixels=new byte[width*height*4];target.CopyPixels(pixels,width*4,0);
                Func<int,int,bool> fill=(x,y)=>{
                    int i=(y*width+x)*4;
                    return pixels[i]==31 && pixels[i+1]==31 && pixels[i+2]==31 && pixels[i+3]==255;
                };
                int edge=(int)Math.Round(4*scale,MidpointRounding.AwayFromZero),xMid=(int)(68*scale);
                if(fill(xMid,edge-1)||!fill(xMid,edge)||!fill(xMid,height-edge-1)||fill(xMid,height-edge))
                    throw new Exception("Task highlight should have an even four-DIP inset at "+scale+"×.");
                if(!fill(edge,height-edge-1)||fill(edge,edge))
                    throw new Exception("Task highlight should follow the bottom dock's attached and exposed corners.");
                int markerX=(int)(48*scale),beforeEnd=height-edge-(int)Math.Round(2*scale,MidpointRounding.AwayFromZero);
                if(pixels[((beforeEnd-1)*width+markerX)*4]!=240 || !fill(markerX,beforeEnd))
                    throw new Exception("Task underline lost its inner bottom padding at "+scale+"×.");
            }
        }
        static void CheckTaskLabelPositions(Json tasks,Json theme,double scale,string align)
        {
            var names=BarPreviewSizing.ExampleApps;
            var originals=(string[])names.Clone();
            try{
                for(int i=0;i<names.Length;i++)names[i]="HH";
                names[1]=new string('H',64);
                var colors=new Json(theme);colors["text"]="#20FF60";
                const int logicalWidth=193;
                var art=new WidgetArt(tasks,colors,true,logicalWidth,72,new DateTime(2025,1,1));
                VisualTreeHelper.SetRootDpi(art,new DpiScale(scale,scale));
                art.SetAttachment("bottom","flush");art.Measure(new Size(logicalWidth,72));art.Arrange(new Rect(0,0,logicalWidth,72));art.UpdateLayout();
                int cellH=(int)(36*scale),width=(int)Math.Ceiling(logicalWidth*scale),height=2*cellH;
                var target=new RenderTargetBitmap(width,height,96*scale,96*scale,PixelFormats.Pbgra32);
                target.Render(art);var pix=new byte[width*height*4];target.CopyPixels(pix,width*4,0);
                int previous=-1;
                for(int cell=0;cell<3;cell++){
                    int col=cell%2,x0=(int)Math.Round(col*logicalWidth*scale/2,MidpointRounding.AwayFromZero);
                    int cellW=(int)Math.Round((col+1)*logicalWidth*scale/2,MidpointRounding.AwayFromZero)-x0;
                    int baseline=-1,left=cellW,right=-1;
                    for(int y=0;y<cellH;y++)for(int x=0;x<cellW;x++){
                        int at=4*((y+cell/2*cellH)*width+x+x0);
                        if(pix[at+1]>180 && pix[at+2]<100){baseline=y;left=Math.Min(left,x);right=Math.Max(right,x);}
                    }
                    if(baseline<0 || (previous>=0 && Math.Abs(baseline-previous)>1))
                        throw new Exception("Wrapped task label baselines differed at "+scale+"×.");
                    previous=baseline;
                    int startGap=left,endGap=cellW-1-right;
                    if(cell==1){
                        if(startGap<10*scale || endGap<10*scale || right-left<cellW/2)
                            throw new Exception("The trimmed task name crossed its gutter or disappeared at "+scale+"×.");
                        continue;
                    }
                    bool aligned=align=="left"?startGap+16*scale<endGap:align=="right"?endGap+16*scale<startGap:
                        Math.Abs(startGap-endGap)<=Math.Ceiling(2*scale);
                    if(!aligned)throw new Exception("Names-only "+align+" left/right margins were "+startGap+"/"+endGap+" px at "+scale+"×.");
                }
            }finally{Array.Copy(originals,names,names.Length);}
        }
        static void CheckTaskCellGeometry(double scale)
        {
            var first=new Rect(0,0,96,36);
            foreach(string edge in new[]{"top","bottom","left","right","floating"}){
                var shape=new TaskCellGeometry(first,288,72,18,18,edge,true,"dot",true,scale,scale,0,0);
                double expected=edge=="left"||edge=="top"?0:14;
                if(shape.Corners!=new CornerRadius(expected,6,6,6))
                    throw new Exception("Wrapped task corners did not follow the "+edge+" contour.");
            }
            var shared=new TaskCellGeometry(first,96,36,22,18,"bottom",false,"none",true,scale,scale,0,0);
            if(shared.Corners!=new CornerRadius(6) || !shared.Marker.IsEmpty)
                throw new Exception("A shared bar applied island chrome to its task buttons.");
            var compact=new TaskCellGeometry(new Rect(0,0,96,20),96,20,18,10,"floating",true,"underline",true,scale,scale,0,0);
            if(!compact.Marker.IsEmpty || compact.Content.Height<9 || compact.LabelSize>=13)
                throw new Exception("A short task row clipped its labels to fit an indicator.");
            foreach(string mark in new[]{"none","underline","dot"}){
                var task=Format.Widget("tasks","dock","left",44,36);
                task["taskButtonStyle"]="icon";task["taskIconSize"]=32;task["taskIndicator"]=mark;
                var metrics=new BarPreviewSizing.TaskMetrics(task);
                var cell=new TaskCellGeometry(new Rect(0,0,metrics.Width,metrics.Height),metrics.Width,metrics.Height,
                    22,22,"bottom",true,mark,false,scale,scale,0,0);
                if(cell.Content.Height<32-.001 || cell.Content.Width<32-.001 ||
                    (mark!="none" && (cell.Marker.IsEmpty || cell.Content.Bottom>cell.Marker.Top)))
                    throw new Exception("A fit-content task row clipped a 32-DIP icon or its "+mark+" indicator.");
            }
        }
    }
}
