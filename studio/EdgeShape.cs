using System;
using System.Windows;
using System.Windows.Media;

namespace DesktopStudio
{
    [Flags] internal enum CornerEnds { None=0, Start=1, End=2 }

    // Construct the exposed contour in edge-relative coordinates. WPF fills an open
    // figure by closing it, but a pen follows only the exposed sides.
    internal static class EdgeShape
    {
        const double Quarter=.5522847498307936;
        internal static double JoinedRadius(double radius,CornerEnds ends)
        {return ends!=CornerEnds.None && SystemParameters.HighContrast?0:radius;}
        internal static double Shoulder(string edge,string style,double width,double height,double radius,bool individual=false)
        {
            double length=(edge=="left" || edge=="right")?height:width;
            double depth=(edge=="left" || edge=="right")?width:height;
            if(style!="melt")return 0;
            return individual?Math.Max(0,Math.Min(Math.Min(10,radius),Math.Min(length/8,depth/4))):
                Math.Max(0,Math.Min(Math.Min(12,radius),Math.Min(length/6,depth/3)));
        }
        // Reserve the one-bar end curves at the outermost active fill (4 DIPs in).
        internal static double BackingEndInset(double length,double depth,double corner,double scale)
        {
            double s=Shoulder("top","melt",length,depth,corner);
            double radius=Math.Min(corner,Math.Min((length-2*s)/2,depth-s));
            double inward=Math.Max(0,depth-Math.Round(4*scale,MidpointRounding.AwayFromZero)/scale);
            double inset=s;
            if(inward<s)inset=Math.Sqrt(Math.Max(0,inward*(2*s-inward)));
            else if(inward>depth-radius){
                double dy=inward-depth+radius;
                inset=s+radius-Math.Sqrt(Math.Max(0,radius*radius-dy*dy));
            }
            return Math.Ceiling(inset*scale)/scale;
        }
        internal static Geometry Contour(string edge,string style,double width,double height,double radius,double inset,bool individual=false,
            CornerEnds ends=CornerEnds.None,bool extend=true)
        {
            radius=JoinedRadius(radius,ends);
            bool vertical=(edge=="left" || edge=="right");
            double length=vertical?height:width,depth=vertical?width:height;
            double half=Math.Max(0,Math.Min(inset,Math.Min(length/4,depth/3)));
            double s=Shoulder(edge,style,width,height,radius,individual);
            double free=Math.Max(0,depth-half);
            double a=half+s,b=length-a;
            double outerRadius=Math.Min(radius,Math.Min((length-2*s)/2,depth-s));
            double r=Math.Max(0,outerRadius-half);
            bool start=style=="melt" && (ends&CornerEnds.Start)!=0,end=style=="melt" && (ends&CornerEnds.End)!=0;
            double tail=extend?s:0,arc=tail+half;
            Func<double,double,Point> p=(u,v)=>edge=="bottom"?new Point(u,height-v):
                edge=="left"?new Point(v,u):edge=="right"?new Point(width-v,u):new Point(u,v);
            var shape=new StreamGeometry();
            using(var g=shape.Open()){
                if(start){
                    g.BeginFigure(p(-half,0),true,false);
                    g.LineTo(p(-half,tail>0?depth+tail:free),false,false);
                    if(tail>0)g.BezierTo(p(-half,depth+tail-Quarter*arc),p(tail-Quarter*arc,free),p(tail,free),true,false);
                }else{
                    g.BeginFigure(s>0?p(0,-half):p(half,0),true,false);
                    if(s>0)g.BezierTo(p(a*Quarter,-half),p(a,s-Quarter*a),p(a,s),true,false);
                    g.LineTo(p(a,free-r),true,false);
                    if(r>0)g.BezierTo(p(a,free-r+r*Quarter),p(a+r-r*Quarter,free),p(a+r,free),true,false);
                }
                if(end){
                    g.LineTo(p(tail>0?length-tail:length+half,free),true,false);
                    if(tail>0)g.BezierTo(p(length-tail+Quarter*arc,free),p(length+half,depth+tail-Quarter*arc),p(length+half,depth+tail),true,false);
                    g.LineTo(p(length+half,0),false,false);
                }else{
                    g.LineTo(p(b-r,free),true,false);
                    if(r>0)g.BezierTo(p(b-r+r*Quarter,free),p(b,free-r+r*Quarter),p(b,free-r),true,false);
                    g.LineTo(p(b,s),true,false);
                    if(s>0)g.BezierTo(p(b,s-Quarter*a),p(length-Quarter*a,-half),p(length,-half),true,false);
                }
            }
            shape.Freeze();
            return shape;
        }
    }
}
