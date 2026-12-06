using System;
using System.Globalization;
using System.Windows;
using System.Windows.Media;
using Json=System.Collections.Generic.Dictionary<string,object>;

namespace DesktopStudio
{
    // Studio previews and the live overlay share the same DIP geometry, type and Melt outline.
    internal sealed class IslandFace : FrameworkElement
    {
        internal const double IdleWidth=104, IdleHeight=10, LevelWidth=264, LevelHeight=66, NoticeWidth=392, NoticeHeight=96;
        readonly Brush panel, edge, ink, secondary, accent;
        readonly Typeface regular, bold, symbols;
        double radius;
        readonly double baseRadius;
        // The theme's corner radius; the hover dashboard morphs towards a larger one as it grows.
        internal double BaseRadius{get{return baseRadius;}}
        internal void SetRadius(double value){value=Math.Max(2,Math.Min(48,value));if(value==radius)return;radius=value;InvalidateVisual();}
        readonly Json materialTheme;
        string glyph="", caption="", title="", body="", value="";
        bool notice;
        FormattedText glyphText, captionText, titleText, bodyText, valueText;
        DrawingGroup outgoing;
        double textWidth=-1, textDpi=-1;
        internal double FaceWidth {get;private set;}
        internal double FaceHeight {get;private set;}
        internal double Level {get;private set;}
        internal double Reveal {get;private set;}

        // Merged with a top bar, the island uses the bar's fill and opacity, has no resting notch,
        // and grows downward out of the bar's lower edge.
        readonly bool merged;
        readonly int barOpacity;
        internal bool Merged{get{return merged;}}
        internal double RestHeight{get{return merged?0:IdleHeight;}}
        internal double Radius{get{return radius;}}
        // Hanging from a top-bar item narrower than the island: the width (DIP) of that item's flat
        // lower edge. The island joins it through a short neck with concave fillets. 0 = whole bar.
        double neck;
        internal double Neck{get{return neck;}set{neck=Math.Max(0,value);InvalidateVisual();}}
        double Fillet{get{return Math.Min(10,radius*.6);}}
        // Extra height an expanded island needs so its body keeps full size below the neck.
        internal double NeckExtra{get{return merged && neck>0?Fillet:0;}}
        internal bool Necked(double width,double height){return merged && neck>0 && neck+2*Fillet+2*radius<=width && height>Fillet+4;}
        // Neck centred on the top edge, fillets into a body with rounded corners. The stroke leaves the
        // neck's top open, where it continues into the item above.
        static PathGeometry NeckPath(double w,double h,double neck,double r,double f,bool closed)
        {
            double nl=(w-neck)/2,nr=nl+neck,t=f,br=Math.Max(0,Math.Min(r,(h-t)/2));
            var figure=new PathFigure{StartPoint=new Point(nr,0),IsClosed=closed,IsFilled=closed};
            Action<double,double> line=(x,y)=>figure.Segments.Add(new LineSegment(new Point(x,y),true));
            Action<double,double,double,SweepDirection> arc=(x,y,radius,sweep)=>
                figure.Segments.Add(new ArcSegment(new Point(x,y),new Size(radius,radius),0,false,sweep,true));
            arc(nr+f,t,f,SweepDirection.Counterclockwise);
            line(w-br,t);arc(w,t+br,br,SweepDirection.Clockwise);
            line(w,h-br);arc(w-br,h,br,SweepDirection.Clockwise);
            line(br,h);arc(0,h-br,br,SweepDirection.Clockwise);
            line(0,t+br);arc(br,t,br,SweepDirection.Clockwise);
            line(nl-f,t);arc(nl,0,f,SweepDirection.Counterclockwise);
            var path=new PathGeometry();path.Figures.Add(figure);path.Freeze();return path;
        }
        Geometry Outline(double width,double height,double inset)
        {
            return Necked(width,height)?NeckPath(width,height,neck,radius,Fillet,true):EdgeShape.Contour("top","melt",width,height,radius,inset);
        }
        internal IslandFace(Json layout,string barFill=null,int opacity=-1)
        {
            var theme=PanelPreferences.Child(layout,"theme");
            materialTheme=theme;
            merged=barFill!=null;barOpacity=Math.Max(0,Math.Min(100,opacity));
            bool hc=SystemParameters.HighContrast;
            panel=hc?SystemColors.WindowBrush:merged?Swatch(new Json{{"panel",barFill}},"panel","#202020"):Swatch(theme,"panel","#202020");
            edge=hc?SystemColors.WindowTextBrush:Swatch(theme,"border","#484848");
            ink=hc?SystemColors.WindowTextBrush:Swatch(theme,"text","#F2F2F2");
            secondary=hc?ink:Swatch(theme,"muted","#BABABA");
            accent=hc?SystemColors.HighlightBrush:Swatch(theme,"accent","#CECECE");
            object v;radius=theme.TryGetValue("radius",out v) && v is int?Math.Max(12,Math.Min(32,(int)v)):22;baseRadius=radius;
            var font=new FontFamily((theme.TryGetValue("font",out v)?v as string:null)??"Segoe UI");
            regular=new Typeface(font,FontStyles.Normal,FontWeights.Normal,FontStretches.Normal);
            bold=new Typeface(font,FontStyles.Normal,FontWeights.SemiBold,FontStretches.Normal);
            symbols=new Typeface(new FontFamily("Segoe MDL2 Assets"),FontStyles.Normal,FontWeights.Normal,FontStretches.Normal);
            IsHitTestVisible=false;
            SetIdle();
        }
        static Brush Swatch(Json theme,string key,string fallback)
        {
            object v;string color=theme.TryGetValue(key,out v)?v as string:null;
            var brush=new SolidColorBrush((Color)ColorConverter.ConvertFromString(color??fallback));
            brush.Freeze();return brush;
        }
        internal Geometry WindowContour()
        {
            var w=Math.Min(ActualWidth,FaceWidth);var h=Math.Min(ActualHeight,FaceHeight);
            if(w<2 || h<2)return null;
            var dpi=VisualTreeHelper.GetDpi(this);
            var shape=Outline(w,h,0).Clone();
            shape.Transform=new TranslateTransform(Math.Round((ActualWidth-w)*dpi.DpiScaleX/2)/dpi.DpiScaleX,0);
            return shape;
        }
        internal void SetIdle()
        {
            glyph=caption=title=body=value="";
            glyphText=captionText=titleText=bodyText=valueText=null;outgoing=null;textWidth=-1;
            SetFrame(IdleWidth,RestHeight,0,0);
        }
        internal void SetLevel(bool brightness,int percent,bool muted)
        {
            percent=Math.Max(0,Math.Min(100,percent));
            notice=false;glyph=brightness?"\uE706":muted?"\uE74F":"\uE767";
            caption=brightness?"Brightness":muted?"Volume muted":"Volume";
            value=percent.ToString(CultureInfo.CurrentCulture)+"%";
            textWidth=-1;SetFrame(LevelWidth,LevelHeight,muted && !brightness?0:percent/100.0,1);
        }
        internal void SetNotification(string app,string headline,string message)
        {
            notice=true;glyph="\uEA8F";caption=String.IsNullOrWhiteSpace(app)?"Windows":app;
            title=String.IsNullOrWhiteSpace(headline)?"Notification":headline;body=message??"";
            textWidth=-1;SetFrame(NoticeWidth,NoticeHeight,0,1);
        }
        internal void SetFrame(double width,double height,double fraction,double reveal)
        {
            FaceWidth=width;FaceHeight=height;Level=fraction;Reveal=reveal;InvalidateVisual();
        }
        protected override Size MeasureOverride(Size available)
        {
            return new Size(Math.Min(FaceWidth,available.Width),Math.Min(FaceHeight,available.Height));
        }
        FormattedText Text(string s,Typeface font,double size,Brush brush,double width,double dpi,int lines)
        {
            var text=new FormattedText(s,CultureInfo.CurrentUICulture,FlowDirection.LeftToRight,font,size,brush,dpi){
                MaxTextWidth=Math.Max(1,width),MaxLineCount=lines,Trimming=TextTrimming.CharacterEllipsis};
            return text;
        }
        void PrepareText(double width,double dpi)
        {
            if(textWidth==width && textDpi==dpi)return;
            textWidth=width;textDpi=dpi;
            glyphText=Text(glyph,symbols,notice?14:17,accent,24,dpi,1);
            captionText=Text(caption,notice?regular:bold,notice?12:15,notice?secondary:ink,width-(notice?23:86),dpi,1);
            if(notice){
                titleText=Text(title,bold,16,ink,width,dpi,1);
                bodyText=Text(body,regular,13,secondary,width,dpi,2);
            }else{
                valueText=Text(value,bold,18,ink,62,dpi,1);
            }
        }
        internal void CaptureOutgoing()
        {
            outgoing=null;
            if(Reveal<=.01 || ActualWidth<2)return;
            var group=new DrawingGroup();
            using(var dc=group.Open())DrawContent(dc,VisualTreeHelper.GetDpi(this).PixelsPerDip);
            group.Freeze();outgoing=group;
        }
        internal void ForgetOutgoing(){outgoing=null;}
        void DrawContent(DrawingContext dc,double dpi)
        {
            // A final-width text layout can be reused while its surrounding outline animates.
            double targetWidth=Math.Min(ActualWidth,notice?NoticeWidth:LevelWidth);
            double pad=Math.Min(30,targetWidth*.12);
            double span=Math.Max(1,targetWidth-2*pad);
            PrepareText(span,dpi);
            dc.PushOpacity(Reveal);
            dc.PushTransform(new TranslateTransform(pad-targetWidth/2,-5*(1-Reveal)));
            if(notice){
                dc.DrawText(glyphText,new Point(0,10));
                dc.DrawText(captionText,new Point(22,9));
                dc.DrawText(titleText,new Point(0,29));
                dc.DrawText(bodyText,new Point(0,52));
            }else{
                dc.DrawText(glyphText,new Point(0,15));
                dc.DrawText(captionText,new Point(26,13));
                dc.DrawText(valueText,new Point(span-valueText.Width,10));
                var track=new Rect(0,44,span,5);
                dc.PushOpacity(.28);dc.DrawRoundedRectangle(secondary,null,track,2.5,2.5);dc.Pop();
                if(Level>0){
                    var fill=new Rect(track.X,track.Y,track.Width*Level,track.Height);
                    dc.DrawRoundedRectangle(accent,null,fill,2.5,2.5);
                }
            }
            dc.Pop();dc.Pop();
        }
        protected override void OnRender(DrawingContext dc)
        {
            double width=Math.Min(ActualWidth,FaceWidth),height=Math.Min(ActualHeight,FaceHeight);
            if(width<2 || height<2)return;
            var dpi=VisualTreeHelper.GetDpi(this);
            double x=Math.Round((ActualWidth-width)*dpi.DpiScaleX/2)/dpi.DpiScaleX;
            dc.PushTransform(new TranslateTransform(x,0));
            bool necked=Necked(width,height);
            var outline=Outline(width,height,0);
            double stroke=Math.Max(1,Math.Round(1.5*dpi.DpiScaleY))/dpi.DpiScaleY;
            dc.PushOpacity((merged?barOpacity:SurfaceMaterial.Opacity(materialTheme))/100.0);
            dc.DrawGeometry(panel,null,outline);
            dc.DrawGeometry(null,new Pen(edge,stroke),necked?NeckPath(width,height,neck,radius,Fillet,false):Outline(width,height,stroke/2));
            dc.Pop();
            dc.PushClip(outline);
            // Content sits in the body, below the neck.
            if(necked)dc.PushTransform(new TranslateTransform(0,Fillet));
            double grip=Math.Max(0,Math.Min(1,1-(height-IdleHeight)/12));
            if(grip>0 && !merged){
                dc.PushOpacity(grip*.72);
                dc.DrawRoundedRectangle(secondary,null,new Rect((width-22)/2,3,22,2),1,1);
                dc.Pop();
            }
            dc.PushTransform(new TranslateTransform(width/2,0));
            if(outgoing!=null && Reveal<1){
                dc.PushOpacity(1-Reveal);
                dc.DrawDrawing(outgoing);
                dc.Pop();
            }
            if(Reveal>0)DrawContent(dc,dpi.PixelsPerDip);
            dc.Pop();
            if(necked)dc.Pop();
            dc.Pop();dc.Pop();
        }
    }
}
