using System;
using System.Windows;
using System.Windows.Media;
using System.Windows.Media.Effects;
using System.Windows.Media.Imaging;

namespace DesktopStudio
{
    // The layout canvas has its own wallpaper. Render its blurred image once per
    // scene and sample the same monitor coordinates for each widget and drag ghost.
    internal sealed class PreviewBackdrop
    {
        internal readonly Brush Wallpaper;
        internal readonly Size Monitor;
        BitmapSource blurred;

        internal PreviewBackdrop(Brush wallpaper,Size monitor)
        {
            Wallpaper=wallpaper;
            Monitor=monitor;
        }

        BitmapSource Blur()
        {
            if(blurred!=null)return blurred;
            double scale=Math.Min(.5,Math.Min(768/Monitor.Width,512/Monitor.Height));
            int width=Math.Max(1,(int)Math.Ceiling(Monitor.Width*scale));
            int height=Math.Max(1,(int)Math.Ceiling(Monitor.Height*scale));
            double radius=Math.Max(1,18*scale);
            int pad=(int)Math.Ceiling(radius)+2;
            var bounds=new Rect(0,0,width,height);
            var surface=new GeometryDrawing(Wallpaper,null,new RectangleGeometry(bounds));
            var tiled=new DrawingBrush(surface){
                ViewboxUnits=BrushMappingMode.Absolute,Viewbox=bounds,ViewportUnits=BrushMappingMode.Absolute,
                Viewport=new Rect(pad,pad,width,height),TileMode=TileMode.FlipXY,Stretch=Stretch.Fill
            };
            var visual=new DrawingVisual{Effect=new BlurEffect{Radius=radius,KernelType=KernelType.Gaussian}};
            using(var dc=visual.RenderOpen())
                dc.DrawRectangle(tiled,null,new Rect(0,0,width+2*pad,height+2*pad));
            var image=new RenderTargetBitmap(width+2*pad,height+2*pad,96,96,PixelFormats.Pbgra32);
            image.Render(visual);
            blurred=new CroppedBitmap(image,new Int32Rect(pad,pad,width,height));
            blurred.Freeze();
            return blurred;
        }

        internal void Draw(DrawingContext dc,Rect region,double width,double height,bool blur)
        {
            if(region.Width<=0 || region.Height<=0)return;
            double sx=width/region.Width,sy=height/region.Height;
            var dest=new Rect(-region.X*sx,-region.Y*sy,Monitor.Width*sx,Monitor.Height*sy);
            if(blur)dc.DrawImage(Blur(),dest);
            else dc.DrawRectangle(Wallpaper,null,dest);
        }
    }
}
