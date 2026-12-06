using System;
using Json = System.Collections.Generic.Dictionary<string,object>;

namespace DesktopStudio
{
    internal static class TaskResizeTests
    {
        internal static void Run()
        {
            VerifyCoreSquares();
            VerifyNativeTaskbarSize();
            var task=new Json{{"type","tasks"},{"surface","desktop"},{"taskButtonStyle","label"}};
            int width=131,height=38;
            ContentResize.SnapTasks(task,1.25,true,true,ref width,ref height,6);
            if(width!=128 || height!=36)throw new Exception("Running apps should fit exactly two label cells and one row.");
            width=258;height=65;
            ContentResize.SnapTasks(task,1,true,true,ref width,ref height,6);
            if(width!=258 || height!=65)throw new Exception("Snap stops must end at the number of actual preview entries.");
            task["taskButtonStyle"]="icon";task["taskIconSize"]=32;task["taskIndicator"]="dot";
            width=89;height=52;
            ContentResize.SnapTasks(task,1.5,true,false,ref width,ref height,6);
            if(width!=88 || height!=52)throw new Exception("App cells must use the configured icon size and leave the other axis alone.");
            task["surface"]="dock";task["barHeightMode"]="content";task["taskButtonStyle"]="label";
            width=214;height=36;
            ContentResize.SnapTasks(task,1.25,true,false,ref width,ref height,6,"bottom",true,24);
            if(width!=210)throw new Exception("A two-column Melt strip needs both 9 DIP shoulders.");
            int previous=BarPreviewSizing.PreviewAppCount;
            try {
                task["surface"]="desktop";width=319;height=79;
                BarPreviewSizing.PreviewAppCount=5;
                ContentResize.SnapTasks(task,1,true,false,ref width,ref height,6);
                if(width!=320)throw new Exception("Open-app counts above three need their own stops.");
                BarPreviewSizing.PreviewAppCount=0;width=65;
                ContentResize.SnapTasks(task,1,true,true,ref width,ref height,6);
                if(width!=65 || height!=79)throw new Exception("An empty task list must leave the drag free.");
            } finally { BarPreviewSizing.PreviewAppCount=previous; }
        }
        static void VerifyNativeTaskbarSize()
        {
            var task=Format.Widget("tasks","dock","center",204,40);
            task["barWidthMode"]="fixed";
            var theme=Format.Skin("Midnight");
            int previous=BarPreviewSizing.PreviewAppCount;
            try {
                foreach(double scale in new[]{1.0,1.25,1.5,2.0}){
                    var size=new System.Windows.Size(1200,800);
                    var monitor=new System.Drawing.Rectangle(-1536,-144,1536,900);
                    int px=(int)(48*scale)+1;
                    var hidden=new System.Drawing.Rectangle(monitor.Left,monitor.Bottom-2,monitor.Width,px);
                    if(MonitorWorkArea.NativeBarThickness(hidden,monitor,MonitorSides.Bottom)!=px)
                        throw new Exception("Measure the full auto-hidden Explorer window in pixels.");
                    hidden.Height=2;
                    if(MonitorWorkArea.NativeBarThickness(hidden,monitor,MonitorSides.Bottom)!=0)
                        throw new Exception("The reveal strip is smaller than the taskbar.");
                    double depth=px/scale;
                    BarPreviewSizing.PreviewAppCount=1;
                    if(BarPreviewSizing.Measure(task,theme,"bottom","flush",size,0,scale,depth).Height!=depth ||
                       BarPreviewSizing.Measure(task,theme,"bottom","flush",size,0,scale,32).Height!=32)
                        throw new Exception("Match the single-row preview to the measured Windows taskbar.");
                    BarPreviewSizing.PreviewAppCount=8;
                    if(BarPreviewSizing.Measure(task,theme,"bottom","flush",size,0,scale,depth).Height!=144)
                        throw new Exception("Fit additional task rows above native height.");
                    var side=BarPreviewSizing.Measure(task,theme,"right","flush",size,0,scale,depth);
                    if(side.Width!=depth || side.Height!=288)throw new Exception("Wrap the sidebar using its native width.");
                }
            }finally{BarPreviewSizing.PreviewAppCount=previous;}
        }
        static void VerifyCoreSquares()
        {
            var widget=Format.Widget("cores","desktop","left",300,180);
            var theme=Format.Skin("Midnight");
            foreach(int count in new[]{8,12,17,32,96})foreach(double scale in new[]{1.0,1.25,1.5,2.0}){
                int hits=0;
                for(int raw=87;raw<340;raw++){
                    int width=304,height=raw;
                    ContentResize.SnapCoreGrid(widget,theme,scale,count,false,true,ref width,ref height,900,650);
                    if(height==raw)continue;
                    var cells=ContentResize.CoreCellsFor(widget,theme,scale,count,width,height,"floating",false);
                    if(width!=304 || Math.Abs(raw-height)>6 || Math.Abs(cells.Width-cells.Height)*scale>1)
                        throw new Exception("A core-grid stop must preserve the fixed axis and produce square cells.");
                    hits++;
                }
                if(hits==0)throw new Exception("No square-cell stop for "+count+" processors at scale "+scale);
            }
        }
    }
}
