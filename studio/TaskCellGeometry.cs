using System;
using System.Windows;
using System.Windows.Media;

namespace DesktopStudio
{
    // The pointer target is the whole grid cell. These are its painted bounds, in DIPs.
    internal struct TaskCellGeometry
    {
        internal readonly Rect Cell,Chip,Content,Marker;
        internal readonly CornerRadius Corners;
        internal double LabelSize{get{return Content.Height+.00001>=Pixels(16,sy)?13:Math.Max(1,Content.Height*.8);}}
        readonly double sx,sy,ox,oy;

        static double Pixels(double value,double scale){return Math.Round(value*scale,MidpointRounding.AwayFromZero)/scale;}
        internal double X(double x){return Pixels(x+ox,sx)-ox;}
        internal double Y(double y){return Pixels(y+oy,sy)-oy;}
        internal double IconSize(double size){return Pixels(size,Math.Min(sx,sy));}
        internal double HorizontalGap(double size){return Pixels(size,sx);}
        static double Inset(double length,double scale)
        {
            double available=Math.Max(0,Math.Round(length*scale)-1);
            return Math.Min(Math.Round(4*scale,MidpointRounding.AwayFromZero),Math.Floor(available/2))/scale;
        }

        internal TaskCellGeometry(Rect box,double bodyWidth,double bodyHeight,double themeRadius,double outerRadius,
            string edge,bool separate,string indicator,bool names,double scaleX,double scaleY,double originX,double originY):this()
        {
            sx=scaleX;sy=scaleY;ox=originX;oy=originY;
            double left=X(box.Left),top=Y(box.Top),right=X(box.Right),bottom=Y(box.Bottom);
            Cell=new Rect(left,top,Math.Max(0,right-left),Math.Max(0,bottom-top));
            double xInset=Inset(Cell.Width,sx),yInset=Inset(Cell.Height,sy);
            Chip=new Rect(left+xInset,top+yInset,Math.Max(0,Cell.Width-2*xInset),Math.Max(0,Cell.Height-2*yInset));
            double inner=Math.Min(6,themeRadius),outer=Math.Max(0,outerRadius-Math.Min(xInset,yInset));
            bool atLeft=left<=X(0),atTop=top<=Y(0),atRight=right>=X(bodyWidth),atBottom=bottom>=Y(bodyHeight);
            double tl=Radius(separate&&atTop&&atLeft,edge=="left"||edge=="top",inner,outer);
            double tr=Radius(separate&&atTop&&atRight,edge=="right"||edge=="top",inner,outer);
            double bl=Radius(separate&&atBottom&&atLeft,edge=="left"||edge=="bottom",inner,outer);
            double br=Radius(separate&&atBottom&&atRight,edge=="right"||edge=="bottom",inner,outer);
            double factor=1;
            double horizontalMax=Math.Max(tl+tr,bl+br),verticalMax=Math.Max(tl+bl,tr+br);
            if(horizontalMax>0)factor=Math.Min(factor,Chip.Width/horizontalMax);
            if(verticalMax>0)factor=Math.Min(factor,Chip.Height/verticalMax);
            Corners=new CornerRadius(tl*factor,tr*factor,br*factor,bl*factor);

            double sideAir=Math.Min(Pixels(1,sx),Chip.Width/2);
            double topAir=Math.Min(Pixels(1,sy),Chip.Height/2);
            double reserve=Pixels(2+BarPreviewSizing.MarkerLane(indicator),sy);
            bool dot=indicator=="dot";
            double mw=Pixels(dot?4:10,sx),mh=Pixels(dot?4:2,sy),air=Pixels(2,sy);
            if(Chip.Height-reserve+.00001<Pixels(names?12:4,sy) || mw>Chip.Width+.00001){
                indicator="none";reserve=Pixels(2,sy);
            }
            Content=new Rect(Chip.Left+sideAir,Chip.Top+topAir,Math.Max(0,Chip.Width-2*sideAir),
                Math.Max(0,Chip.Height-reserve));
            if(indicator!="none" && mw>0 && mh>0)
                Marker=new Rect(X(Chip.Left+(Chip.Width-mw)/2),Chip.Bottom-air-mh,mw,mh);
            else Marker=Rect.Empty;
        }
        static double Radius(bool exterior,bool attached,double inside,double outside)
        {return exterior?(attached?0:outside):inside;}

        internal Geometry Highlight()
        {
            var path=new StreamGeometry();
            var b=Chip;var r=Corners;
            using(var g=path.Open()){
                g.BeginFigure(new Point(b.Left+r.TopLeft,b.Top),true,true);
                g.LineTo(new Point(b.Right-r.TopRight,b.Top),true,false);Arc(g,new Point(b.Right,b.Top+r.TopRight),r.TopRight);
                g.LineTo(new Point(b.Right,b.Bottom-r.BottomRight),true,false);Arc(g,new Point(b.Right-r.BottomRight,b.Bottom),r.BottomRight);
                g.LineTo(new Point(b.Left+r.BottomLeft,b.Bottom),true,false);Arc(g,new Point(b.Left,b.Bottom-r.BottomLeft),r.BottomLeft);
                g.LineTo(new Point(b.Left,b.Top+r.TopLeft),true,false);Arc(g,new Point(b.Left+r.TopLeft,b.Top),r.TopLeft);
            }
            path.Freeze();return path;
        }
        static void Arc(StreamGeometryContext g,Point end,double radius)
        {
            if(radius>0)g.ArcTo(end,new Size(radius,radius),0,false,SweepDirection.Clockwise,true,false);
        }
    }
}
