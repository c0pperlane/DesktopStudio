using System;
using Json = System.Collections.Generic.Dictionary<string,object>;

namespace DesktopStudio
{
    internal static partial class ContentResize
    {
        static double TaskBody(int length,int depth,double scale,bool wings,int radius)
        {
            double along=Math.Round(length*scale,MidpointRounding.AwayFromZero)/scale;
            if(!wings)return along;
            double cross=Math.Round(depth*scale,MidpointRounding.AwayFromZero)/scale;
            return along-2*EdgeShape.Shoulder("top","melt",along,cross,radius,true);
        }

        static int TaskOuter(int cells,int depth,double scale,bool wings,int radius)
        {
            double cross=Math.Round(depth*scale,MidpointRounding.AwayFromZero)/scale;
            int size=cells+(wings?(int)Math.Ceiling(BarPreviewSizing.Wings(cells,cross,radius)):0);
            return TaskBody(size,depth,scale,wings,radius)+.001<cells?size+1:size;
        }

        internal static void SnapTasks(Json widget,double displayScale,bool horizontal,bool vertical,
            ref int width,ref int height,int tolerance,string edge="floating",bool melt=false,int radius=0)
        {
            if(Format.S(widget,"type")!="tasks")return;
            int count=BarPreviewSizing.PreviewAppCount;
            var cell=new BarPreviewSizing.TaskMetrics(widget);
            bool side=Format.Vertical(edge),bar=Format.IsBar(Format.S(widget,"surface"));
            bool wrap=Format.S(widget,bar?"barHeightMode":"heightMode","fixed")!="fixed";
            bool pack=melt && side && !wrap;
            int rawWidth=width,rawHeight=height;
            if(horizontal){
                int step=wrap || pack?cell.Width:cell.MinimumWidth;
                int best=tolerance+1;
                for(int i=1;i<=count;i++){
                    int stop=TaskOuter(i*step,height,displayScale,melt && !side,radius);
                    int distance=Math.Abs(rawWidth-stop);
                    if(distance<best){width=stop;best=distance;}
                }
            }
            if(vertical){
                int step=pack && !cell.Names ? Math.Min(cell.Height,cell.IconSize+10+
                    BarPreviewSizing.MarkerLane(Format.S(widget,"taskIndicator","underline"))):cell.Height;
                int best=tolerance+1;
                for(int i=1;i<=count;i++){
                    int stop=TaskOuter(i*step,width,displayScale,melt && side,radius);
                    var grid=new BarPreviewSizing.TaskGrid(count,TaskBody(width,stop,displayScale,melt && !side,radius),
                        TaskBody(stop,width,displayScale,melt && side,radius),wrap,widget,pack);
                    if(grid.Rows<i)break;
                    int distance=Math.Abs(rawHeight-stop);
                    if(distance<best){height=stop;best=distance;}
                }
            }
        }
    }
}
