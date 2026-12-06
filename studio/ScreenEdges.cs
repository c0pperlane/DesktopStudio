using System;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Media;

namespace DesktopStudio
{
    internal sealed class WidgetFrame : Border
    {
        string edge="top",style="floating";
        double previewScale=1,radius;
        CornerEnds ends;bool extend;
        internal void SetAttachment(string nextEdge,string nextStyle,double scale,double corners,CornerEnds contacts=CornerEnds.None,bool projected=true)
        {
            if(edge==nextEdge && style==nextStyle && previewScale==scale && radius==corners && ends==contacts && extend==projected)return;
            edge=nextEdge;style=nextStyle;previewScale=scale;radius=corners;ends=contacts;extend=projected;InvalidateVisual();
        }
        protected override void OnRender(DrawingContext context)
        {
            if(style=="floating"){base.OnRender(context);return;}
            if(previewScale<=0 || ActualWidth<=0 || ActualHeight<=0)return;
            double stroke=BorderThickness.Left/previewScale;
            var contour=EdgeShape.Contour(edge,style,ActualWidth/previewScale,ActualHeight/previewScale,radius,stroke/2,true,ends,extend);
            context.PushTransform(new ScaleTransform(previewScale,previewScale));
            context.DrawGeometry(null,new Pen(BorderBrush,stroke),contour);
            context.Pop();
        }
    }
}
