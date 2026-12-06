using System;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Media;

namespace DesktopStudio
{
    internal sealed partial class Editor
    {
        struct AxisSnap
        {
            internal int Position;
            internal double Guide;
            // Mirrors the runtime (drag_snap_math.hpp): within reach, the display's own guides and a
            // neighbouring card's edges (Rank 0) beat a farther card's edges (1), and both beat a
            // card's center (2), so near-equal widths still line up the outer strokes.
            internal int Rank,Tier;

            internal void Consider(int position,double guide,double raw,int limit,ref double best)
            {
                double distance=Math.Abs(raw-position);
                if(position<0 || position>limit || distance>6+1e-9)return;
                if(Rank>Tier || (Rank==Tier && distance>=best-1e-9))return;
                Position=position;Guide=guide;best=distance;Tier=Rank;
            }
        }

        static int LogicalDip(double value){return (int)Math.Floor(value+.5);}

        // crossStart/crossLength: where the dragged card is held on the other axis (absolute, like
        // siblings). Cards within WidgetJoins.NeighbourReach of it across that axis are neighbours.
        static AxisSnap FindAxisSnap(double raw,double span,int item,DragSnapSettings settings,bool bypass,Rect[] siblings=null,bool horizontal=true,double origin=0,
            double crossStart=Double.NaN,double crossLength=0,double lead=Double.NaN,double trail=Double.NaN)
        {
            int extent=LogicalDip(span),limit=Math.Max(0,extent-item);
            var snap=new AxisSnap{Position=Math.Max(0,Math.Min(limit,LogicalDip(raw))),Guide=Double.NaN,Tier=3};
            if(!settings.Enabled || bypass || item>extent)return snap;
            double best=Double.PositiveInfinity;
            // lead/trail: the inner edge of a bar or dock on that side (BarEdgeGuides.cs); the
            // side's padding guides measure from it instead of the area's edge, and the card can sit
            // flush against it as well as against the area's own edge.
            double start=Double.IsNaN(lead)?0:lead,end=Double.IsNaN(trail)?span:trail;
            int first=Double.IsNaN(lead)?0:LogicalDip(lead),last=Double.IsNaN(trail)?limit:LogicalDip(trail)-item;
            if(settings.Edges){
                snap.Consider(0,0,raw,limit,ref best);
                snap.Consider(limit,span,raw,limit,ref best);
                if(!Double.IsNaN(lead))snap.Consider(first,start,raw,limit,ref best);
                if(!Double.IsNaN(trail))snap.Consider(last,end,raw,limit,ref best);
            }
            if(settings.Centers)snap.Consider((limit+1)/2,span/2,raw,limit,ref best);
            foreach(int padding in settings.Paddings){
                snap.Consider(first+padding,start+padding,raw,limit,ref best);
                snap.Consider(last-padding,end-padding,raw,limit,ref best);
            }
            if(siblings!=null)foreach(Rect sibling in siblings){
                double near=(horizontal?sibling.Left:sibling.Top)-origin;
                double far=(horizontal?sibling.Right:sibling.Bottom)-origin;
                int edgeRank=Double.IsNaN(crossStart) || WidgetJoins.CrossGap(crossStart,crossStart+crossLength,
                    horizontal?sibling.Top:sibling.Left,horizontal?sibling.Bottom:sibling.Right)<=WidgetJoins.NeighbourReach?0:1;
                snap.Rank=edgeRank;
                if(settings.Edges){
                    snap.Consider(LogicalDip(near),near,raw,limit,ref best);
                    snap.Consider(LogicalDip(far-item),far,raw,limit,ref best);
                    snap.Consider(LogicalDip(far),far,raw,limit,ref best);
                    snap.Consider(LogicalDip(near-item),near,raw,limit,ref best);
                }
                snap.Rank=2;
                if(settings.Centers){
                    double mid=(near+far)/2;
                    snap.Consider(LogicalDip(mid-item/2.0),mid,raw,limit,ref best);
                }
                snap.Rank=edgeRank;
                foreach(int padding in settings.Paddings){
                    snap.Consider(LogicalDip(far+padding),far+padding,raw,limit,ref best);
                    snap.Consider(LogicalDip(near-item-padding),near-padding,raw,limit,ref best);
                }
            }
            return snap;
        }

        // Profile positions are integral DIPs. Pin the last representable position to the
        // physical far edge even when the workspace ends at a fractional DIP.
        static int PlacedPixels(int position,int item,double span,double scale)
        {
            int room=Math.Max(0,LogicalDip(span*scale)-LogicalDip(item*scale));
            return position>0 && position>=LogicalDip(span)-item ? room : Math.Max(0,Math.Min(room,LogicalDip(position*scale)));
        }

        Rect DesktopPreviewRect(Rect area,int x,int y,int width,int height)
        {
            double scale=displaySizes[MonitorIndex].Item4;
            return new Rect((area.X+PlacedPixels(x,width,area.Width,scale)/scale)*ratio,
                (area.Y+PlacedPixels(y,height,area.Height,scale)/scale)*ratio,
                Math.Min(area.Width,LogicalDip(width*scale)/scale)*ratio,Math.Min(area.Height,LogicalDip(height*scale)/scale)*ratio);
        }

        static Border NewDragGuide(Canvas canvas,Brush accent)
        {
            var line=new Border{Background=accent,Opacity=SystemParameters.HighContrast?1:.8,
                IsHitTestVisible=false,SnapsToDevicePixels=true,Visibility=Visibility.Hidden};
            Panel.SetZIndex(line,1);canvas.Children.Add(line);
            return line;
        }

        void PositionGuide(Border line,bool vertical,double coordinate,Rect area)
        {
            if(Double.IsNaN(coordinate)){line.Visibility=Visibility.Hidden;return;}
            var scale=VisualTreeHelper.GetDpi(line);
            double pixel=1/(vertical?scale.DpiScaleX:scale.DpiScaleY);
            double width=area.Width*ratio,height=area.Height*ratio;
            double pos=Math.Round(coordinate*ratio/pixel)*pixel;
            double along=Math.Max(0,Math.Min((vertical?width:height)-pixel,pos));
            line.Width=vertical?pixel:width;line.Height=vertical?height:pixel;
            Canvas.SetLeft(line,area.Left*ratio+(vertical?along:0));Canvas.SetTop(line,area.Top*ratio+(vertical?0:along));
            line.Visibility=Visibility.Visible;
        }

        static void HideGuides(PreviewDrag d)
        {
            d.VerticalGuide.Visibility=Visibility.Hidden;
            d.HorizontalGuide.Visibility=Visibility.Hidden;
        }
    }
}
