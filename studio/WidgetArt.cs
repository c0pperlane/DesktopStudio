using System;
using System.Collections.Generic;
using System.Globalization;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Media;
using Json = System.Collections.Generic.Dictionary<string, object>;

namespace DesktopStudio
{
    // The monitor preview and the full-sized inspector sample use the same vector drawing.
    internal sealed partial class WidgetArt : FrameworkElement
    {
        readonly Json widget, theme;
        readonly bool compact;
        internal bool ContentOnly {get;private set;}
        internal bool SharedBacking {get;set;}
        string attachedEdge="top",edgeStyle="floating";
        internal CornerEnds Ends {get;private set;}
        internal bool ExtendCorner {get;private set;}
        DateTime time;
        double baseWidth, baseHeight;
        readonly double monitorScale;
        readonly string[] gpuNames;
        readonly Typeface face, bold;
        DrawingContext dc;
        Brush ink, muted, accent, secondary, track, iconOverride;
        bool hc;
        double pixelsX=1,pixelsY=1;
        double originX,originY;
        double cornerInset;
        PreviewBackdrop scene;
        Rect sceneRegion;
        bool showScene,allowBlur;
        internal Brush SharedDetailBackdrop;
        internal double BackingOpacity=1;
        bool absoluteBar;
        bool? barBlur;
        internal bool BackdropBlur {get{return barBlur??Format.B(theme,"backdropBlur",false);}}

        internal void SetBarMaterial(Json layout,string surface)
        {
            bool bar=Format.IsBar(surface);
            bool contentOnly=Format.OneBar(layout,surface) && !SharedBacking;
            double opacity=bar && !contentOnly?Format.BarMaterialOpacity(layout,surface)/100.0:1;
            bool? blur=null;
            if(bar && !contentOnly){
                object value;
                if(layout.TryGetValue(Format.BarBlurKey(surface),out value))blur=(bool)value;
            }
            // As in the runtime, a bar's own opacity is absolute rather than scaled by the widget style.
            bool absolute=bar && !contentOnly && layout.ContainsKey(Format.BarMaterialOpacityKey(surface));
            if(ContentOnly==contentOnly && BackingOpacity==opacity && barBlur==blur && absoluteBar==absolute)return;
            if(ContentOnly!=contentOnly)faceGeometry=null;
            ContentOnly=contentOnly;BackingOpacity=opacity;barBlur=blur;absoluteBar=absolute;InvalidateVisual();
        }

        internal void SetBackdrop(PreviewBackdrop next,Rect region,bool showWallpaper,bool blurEnabled)
        {
            if(scene==next && sceneRegion==region && showScene==showWallpaper && allowBlur==blurEnabled)return;
            scene=next;sceneRegion=region;showScene=showWallpaper;allowBlur=blurEnabled;InvalidateVisual();
        }

        void PaintBackdropSample(Geometry silhouette,double w,double h,double opacity)
        {
            if(scene==null || hc || opacity>=1)return;
            bool blur=allowBlur && BackdropBlur;
            if(!blur && !showScene)return;
            dc.PushClip(silhouette);
            scene.Draw(dc,sceneRegion,w,h,blur);
            dc.Pop();
        }
        Viewbox detailView;
        static readonly Json defaultTheme=Format.Skin("Midnight");
        static readonly Dictionary<string, DrawingBrush> backdrops = new Dictionary<string,DrawingBrush>();
        static string ThemeColor(Json colors,string key){return Format.S(colors,key,(string)defaultTheme[key]);}

        internal WidgetArt(Json widget, Json theme, bool compact, double width, double height, DateTime time,double monitorScale=1,string[] gpuNames=null)
        {
            this.widget=widget;this.theme=theme;this.compact=compact;this.time=time;
            this.monitorScale=monitorScale;
            if(Format.S(widget,"type")=="gpu"||Format.S(widget,"type")=="system")
                this.gpuNames=gpuNames??ContentResizeMetrics.GpuNames;
            baseWidth=Math.Max(1,width);baseHeight=Math.Max(1,height);
            var family=new FontFamily(Format.S(theme,"font","Segoe UI Variable Text")+", Segoe UI");
            face=new Typeface(family,FontStyles.Normal,FontWeights.Normal,FontStretches.Normal);
            bold=new Typeface(family,FontStyles.Normal,FontWeights.SemiBold,FontStretches.Normal);

            IsHitTestVisible=false;SnapsToDevicePixels=false;UseLayoutRounding=false;
            Loaded+=AttachScale;
            Unloaded+=delegate{if(detailView!=null)detailView.SizeChanged-=ViewScaleChanged;detailView=null;};
        }
        void AttachScale(object sender,RoutedEventArgs args)
        {
            for(DependencyObject parent=VisualTreeHelper.GetParent(this);parent!=null;parent=VisualTreeHelper.GetParent(parent)){
                detailView=parent as Viewbox;
                if(detailView!=null){detailView.SizeChanged+=ViewScaleChanged;break;}
            }
            InvalidateVisual();
        }
        void ViewScaleChanged(object sender,SizeChangedEventArgs args){InvalidateVisual();}
        protected override void OnDpiChanged(DpiScale oldDpi,DpiScale newDpi)
        {
            base.OnDpiChanged(oldDpi,newDpi);
            InvalidateVisual();
        }
        internal bool ShowsTime { get {var t=Format.S(widget,"type");return t=="date"||t=="clock";} }
        internal void SetLogicalSize(double width,double height)
        {
            if(baseWidth==width&&baseHeight==height)return;
            baseWidth=Math.Max(1,width);baseHeight=Math.Max(1,height);faceGeometry=null;InvalidateVisual();
        }
        internal void UpdateTime(DateTime now){if(!ShowsTime)return;time=now;InvalidateVisual();}
        internal void SetAttachment(string nextEdge,string style,CornerEnds ends=CornerEnds.None,bool extend=true)
        {
            if(attachedEdge==nextEdge && edgeStyle==style && Ends==ends && ExtendCorner==extend)return;
            attachedEdge=nextEdge;edgeStyle=style;Ends=ends;ExtendCorner=extend;faceGeometry=null;InvalidateVisual();
        }
        internal void FitDetailBounds()
        {
            if(Ends==CornerEnds.None || !ExtendCorner || ContentOnly)return;
            double t=EdgeShape.Shoulder(attachedEdge,edgeStyle,baseWidth,baseHeight,EdgeShape.JoinedRadius(Format.N(theme,"radius",22),Ends),!SharedBacking);
            Margin=new Thickness(attachedEdge=="right"?t:0,attachedEdge=="bottom"?t:0,attachedEdge=="left"?t:0,attachedEdge=="top"?t:0);
        }
        internal string ItemId {get{return Format.S(widget,"id");}}
        internal string Surface {get{return Format.S(widget,"surface");}}
        Geometry faceGeometry;
        Geometry FaceGeometry()
        {
            if(faceGeometry!=null)return faceGeometry;
            var rect=new Rect(0,0,baseWidth,baseHeight);
            int radius=Format.N(theme,"radius",22);
            if(ContentOnly)faceGeometry=new RectangleGeometry(rect);
            else if(compact && edgeStyle!="floating")
                faceGeometry=EdgeShape.Contour(attachedEdge,edgeStyle,baseWidth,baseHeight,radius,0,!SharedBacking,Ends,ExtendCorner);
            else{
                double r=Math.Min(radius,Math.Min(baseWidth,baseHeight)/2);
                faceGeometry=new RectangleGeometry(rect,r,r);
            }
            if(!faceGeometry.IsFrozen)faceGeometry.Freeze();
            return faceGeometry;
        }
        internal Geometry CanvasFace(Rect placement)
        {
            var shape=FaceGeometry().Clone();
            shape.Transform=new MatrixTransform(placement.Width/baseWidth,0,0,placement.Height/baseHeight,placement.X,placement.Y);
            shape.Freeze();return shape;
        }
        internal bool ContainsFace(Point relative,double width,double height)
        {
            if(width<=0 || height<=0)return false;
            bool interior=relative.X>=0 && relative.Y>=0 && relative.X<width && relative.Y<height;
            if(ContentOnly)return interior;
            if(!interior && (Ends==CornerEnds.None || !ExtendCorner))return false;
            return FaceGeometry().FillContains(new Point(relative.X*baseWidth/width,relative.Y*baseHeight/height),.025,ToleranceType.Absolute);
        }
        internal bool IntersectsSelection(Rect area,Rect placement)
        {
            if(area.IsEmpty || placement.Width<=0 || placement.Height<=0)return false;
            if(ContentOnly)return area.IntersectsWith(placement);
            double sx=baseWidth/placement.Width,sy=baseHeight/placement.Height;
            var local=new Rect((area.X-placement.X)*sx,(area.Y-placement.Y)*sy,area.Width*sx,area.Height*sy);
            var contour=FaceGeometry();
            return contour.Bounds.IntersectsWith(local) &&
                contour.FillContainsWithDetail(new RectangleGeometry(local),.025,ToleranceType.Absolute)!=IntersectionDetail.Empty;
        }
        static Color C(string h){return (Color)ColorConverter.ConvertFromString(h);}
        static Color Mix(Color a,Color b,double amount)
        {
            return Color.FromRgb((byte)Math.Round(a.R+(b.R-a.R)*amount),(byte)Math.Round(a.G+(b.G-a.G)*amount),(byte)Math.Round(a.B+(b.B-a.B)*amount));
        }
        static Brush Solid(Color c){var b=new SolidColorBrush(c);b.Freeze();return b;}
        static Pen Stroke(Brush brush,double width){var p=new Pen(brush,width){StartLineCap=PenLineCap.Round,EndLineCap=PenLineCap.Round,LineJoin=PenLineJoin.Round};p.Freeze();return p;}
        void MeasurePixelScale()
        {
            var dpi=VisualTreeHelper.GetDpi(this);
            pixelsX=dpi.DpiScaleX*ActualWidth/baseWidth;pixelsY=dpi.DpiScaleY*ActualHeight/baseHeight;
            originX=originY=0;
            Visual root=this;
            for(Visual next=VisualTreeHelper.GetParent(root) as Visual;next!=null;next=VisualTreeHelper.GetParent(root) as Visual)root=next;
            if(root==this)return;
            var transform=TransformToAncestor(root);
            var unit=transform.TransformBounds(new Rect(0,0,1,1));
            if(unit.Width>0&&unit.Height>0){pixelsX*=unit.Width;pixelsY*=unit.Height;}
            Point offset=transform.Transform(new Point(0,0));
            originX=offset.X*dpi.DpiScaleX/pixelsX;originY=offset.Y*dpi.DpiScaleY/pixelsY;
        }
        double StrokeWidth(double dips)
        {
            double scale=Math.Min(pixelsX,pixelsY);
            return Math.Max(1,Math.Round(dips*scale,MidpointRounding.AwayFromZero))/scale;
        }
        static double CenterOnPixels(double center,double width,double scale)
        {
            return Math.Round((center-width/2)*scale,MidpointRounding.AwayFromZero)/scale+width/2;
        }
        Rect SnappedFrame(Rect centerline,double weight)
        {
            double left=CenterOnPixels(centerline.Left,weight,pixelsX),right=CenterOnPixels(centerline.Right,weight,pixelsX);
            double top=CenterOnPixels(centerline.Top,weight,pixelsY),bottom=CenterOnPixels(centerline.Bottom,weight,pixelsY);
            return new Rect(left,top,Math.Max(0,right-left),Math.Max(0,bottom-top));
        }
        void PushFrameGuides(Rect box,double weight)
        {
            double half=weight/2;
            // Retained artwork can move between screen pixels during a drag. WPF applies these
            // edge guidelines after all layout, viewbox and drag transforms have been applied.
            dc.PushGuidelineSet(new GuidelineSet(new[]{box.Left-half,box.Left+half,box.Right-half,box.Right+half},
                new[]{box.Top-half,box.Top+half,box.Bottom-half,box.Bottom+half}));
        }
        Rect Frame(Brush fill,Brush border,Rect centerline,double radius,double weight)
        {
            var box=SnappedFrame(centerline,weight);
            PushFrameGuides(box,weight);
            dc.DrawRoundedRectangle(fill,Stroke(border,weight),box,radius,radius);
            dc.Pop();
            return box;
        }
        static LinearGradientBrush Wash(Color first,Color middle,Color last)
        {
            var b=new LinearGradientBrush {StartPoint=new Point(0,.1),EndPoint=new Point(1,.9)};
            b.GradientStops.Add(new GradientStop(first,0));b.GradientStops.Add(new GradientStop(middle,.57));b.GradientStops.Add(new GradientStop(last,1));b.Freeze();return b;
        }
        internal static Brush Wallpaper(Json theme)
        {
            if(SystemParameters.HighContrast)return SystemColors.WindowBrush;
            string primary=ThemeColor(theme,"accent"),second=ThemeColor(theme,"accent2");
            string key=primary+"|"+second;
            DrawingBrush cached;if(backdrops.TryGetValue(key,out cached))return cached;
            var accent=C(primary);var secondary=C(second);
            var scene=new DrawingGroup();
            using(var g=scene.Open()){
                var bounds=new Rect(0,0,1000,600);
                g.PushClip(new RectangleGeometry(bounds));
                g.DrawRectangle(Wash(C("#282828"),Mix(C("#292929"),accent,.08),C("#151515")),null,bounds);
                // Broad sweeping contours give placement a visual reference without exposing the user's wallpaper.
                Ridge(g,-95,45,49,accent,0);
                Ridge(g,92,47,40,secondary,1);
                Ridge(g,198,31,27,accent,2);
                g.Pop();
            }
            scene.Freeze();cached=new DrawingBrush(scene){ViewboxUnits=BrushMappingMode.Absolute,Viewbox=new Rect(0,0,1000,600),Stretch=Stretch.Fill};cached.Freeze();
            if(backdrops.Count>=24)backdrops.Clear();backdrops[key]=cached;return cached;
        }
        static void Ridge(DrawingContext g,double dy,int step,int lines,Color tint,int layer)
        {
            double a=layer==1?100:0;
            var shape=new StreamGeometry();
            using(var s=shape.Open()){
                s.BeginFigure(new Point(-50,350+dy),true,true);
                s.BezierTo(new Point(150+a,335+dy),new Point(253,510+dy),new Point(460,448+dy),true,false);
                s.BezierTo(new Point(670,389+dy),new Point(661+a,92+dy),new Point(1050,50+dy),true,false);
                s.LineTo(new Point(1050,850),true,false);s.LineTo(new Point(-50,850),true,false);
            }
            shape.Freeze();
            var dark=layer==0?C("#292929"):layer==1?C("#1D1D1D"):C("#171717");
            g.DrawGeometry(Wash(Mix(dark,tint,layer==0?.17:.12),Mix(dark,tint,.055),dark),null,shape);
            g.PushClip(shape);
            for(int i=0;i<lines;i++){
                double n=(i*i*.10+i*3.6), warp=Math.Sin(i/14.0)*step, off=dy+n;
                var contour=new StreamGeometry();
                using(var s=contour.Open()){
                    s.BeginFigure(new Point(-50,350+off+warp*.3),false,false);
                    s.BezierTo(new Point(150+a,335+off),new Point(253+warp,510+off),new Point(460+warp,448+off),true,false);
                    s.BezierTo(new Point(670+warp,389+off),new Point(661+a+warp,92+off),new Point(1050,50+off-warp*.5),true,false);
                }
                contour.Freeze();
                byte alpha=(byte)(i==0?97:Math.Max(10,57-i*1.1));
                var pen=Stroke(Solid(Color.FromArgb(alpha,tint.R,tint.G,tint.B)),i==0?1.65:i%5==0?1.15:.75);
                g.DrawGeometry(null,pen,contour);
            }
            g.Pop();
        }
        protected override void OnRender(DrawingContext context)
        {
            base.OnRender(context);
            if(ActualWidth<=0 || ActualHeight<=0)return;
            dc=context;hc=SystemParameters.HighContrast;
            double w=baseWidth,h=baseHeight;
            MeasurePixelScale();
            string type=Format.S(widget,"type");
            Color background=C(ThemeColor(theme,"background")), bg=compact?background:C(ThemeColor(theme,"panel"));
            Color a=C(ThemeColor(theme,"accent")), b=C(ThemeColor(theme,"accent2"));
            Color edge=C(ThemeColor(theme,"border")),textColor=C(ThemeColor(theme,"text"));
            string finish=Format.S(theme,"finish","soft");
            double r=Math.Min(Math.Min(w,h)/2,Format.N(theme,"radius",22));
            ink=hc?SystemColors.WindowTextBrush:Palette.Get(ThemeColor(theme,"text"));
            muted=hc?SystemColors.WindowTextBrush:Palette.Get(ThemeColor(theme,"muted"));
            accent=hc?ink:Solid(a);secondary=hc?ink:Solid(b);track=hc?SystemColors.HighlightBrush:Solid(Mix(bg,C(ThemeColor(theme,"muted")),.20));
            string icon=Format.S(theme,"iconColor");
            iconOverride=hc || icon.Length==0?null:Palette.Get(icon);
            Color fillColor=bg,edgeColor=edge;
            if(finish=="tonal"){fillColor=Mix(bg,a,.16);edgeColor=Mix(fillColor,a,.20);}
            else if(finish=="outline"){fillColor=background;edgeColor=Mix(edge,a,.48);}
            else if(finish=="glass"){fillColor=Mix(bg,b,.06);edgeColor=Mix(edge,textColor,.18);}
            else edgeColor=Mix(bg,edge,.75);
            Brush fill=hc?SystemColors.WindowBrush:Solid(fillColor);
            if(!hc && (finish=="glass" || type=="clock" && finish!="outline" && h>48)){
                Color top=finish=="glass"?Mix(fillColor,textColor,.105):Mix(fillColor,a,.08);
                var gradient=new LinearGradientBrush{StartPoint=new Point(0,0),EndPoint=new Point(1,1)};
                gradient.GradientStops.Add(new GradientStop(top,0));
                gradient.GradientStops.Add(new GradientStop(fillColor,.54));
                gradient.GradientStops.Add(new GradientStop(Mix(fillColor,background,.28),1));
                gradient.Freeze();fill=gradient;
            }
            Brush border=hc?SystemColors.HighlightBrush:Solid(edgeColor);
            dc.PushTransform(new ScaleTransform(ActualWidth/w,ActualHeight/h));
            cornerInset=0;
            double weight=StrokeWidth(hc||finish=="outline"?2:1.5);
            double radius=Math.Max(0,r-weight/2);
            bool attached=compact && edgeStyle!="floating" && !ContentOnly;
            double opacity=hc?1:absoluteBar?BackingOpacity:Format.N(theme,"backgroundOpacity",100)*BackingOpacity/100;
            var centerline=Rect.Empty;
            if(ContentOnly){
                var local=new Rect(0,0,w,h);
                dc.PushClip(new RectangleGeometry(local));
                if(SharedDetailBackdrop!=null){
                    if(scene!=null)scene.Draw(dc,sceneRegion,w,h,false);
                    dc.DrawRectangle(SharedDetailBackdrop,null,local);
                }
            }
            else if(attached){
                double corners=EdgeShape.JoinedRadius(Format.N(theme,"radius",22),Ends);
                var contour=FaceGeometry();
                PaintBackdropSample(contour,w,h,opacity);
                if(opacity<1)dc.PushOpacity(opacity);
                dc.DrawGeometry(border,null,contour);
                dc.DrawGeometry(fill,null,EdgeShape.Contour(attachedEdge,edgeStyle,w,h,corners,weight,!SharedBacking,Ends,ExtendCorner));
                if(opacity<1)dc.Pop();
                dc.PushClip(contour);
                double shoulder=EdgeShape.Shoulder(attachedEdge,edgeStyle,w,h,corners,!SharedBacking);
                double dx=Format.Vertical(attachedEdge)?0:shoulder,dy=Format.Vertical(attachedEdge)?shoulder:0;
                dc.PushTransform(new TranslateTransform(dx,dy));w-=2*dx;h-=2*dy;
            }else{
                centerline=SnappedFrame(new Rect(weight/2,weight/2,Math.Max(0,w-weight),Math.Max(0,h-weight)),weight);
                PushFrameGuides(centerline,weight);
                if(opacity<1){
                    var silhouette=centerline;silhouette.Inflate(weight/2,weight/2);
                    PaintBackdropSample(JoinedSilhouette(new RectangleGeometry(silhouette,radius+weight/2,radius+weight/2),silhouette,radius>0?radius+weight/2:0),w,h,opacity);
                    dc.PushOpacity(opacity);
                    if(!PaintJoinedFace(fill,border,centerline,radius,weight))dc.DrawRoundedRectangle(fill,Stroke(border,weight),centerline,radius,radius);
                    dc.Pop();
                }else if(!PaintJoinedFace(fill,border,centerline,radius,weight))dc.DrawRoundedRectangle(fill,null,centerline,radius,radius);
                // The pen straddles the snapped rectangle. Keep artwork inside its inner edge.
                var interior=centerline;
                interior.Inflate(-weight/2,-weight/2);
                double rx=Math.Max(0,Math.Min(radius,centerline.Width/2)-weight/2);
                double ry=Math.Max(0,Math.Min(radius,centerline.Height/2)-weight/2);
                dc.PushClip(interior.IsEmpty?Geometry.Empty:new RectangleGeometry(interior,rx,ry));
                // A card heading starting here clears the corner at 45 degrees on the inner arc.
                if(!compact && h>46)cornerInset=weight+Math.Max(rx,ry)*(1-1/Math.Sqrt(2));
            }
            bool fitted=compact && Format.S(widget,"barHeightMode")=="content";
            if(type=="spacer"){}
            // Mirrors the runtime: a narrow brightness button centres its percentage until the row has room for the icon too.
            else if(type=="brightness" && Format.B(widget,"brightnessShowPercent",true) && w<(Format.ReadoutIcon(widget)?(fitted?52:60):74) && h<=46)
                Text(BarPreviewSizing.Caption(widget,time),2,0,Math.Max(7,Math.Min(13,(w-4)*.39)),ink,w-4,face,h,false,false,TextAlignment.Center);
            else if(attached && edgeStyle=="melt" && BarPreviewSizing.MeltRow.Applies(type,w,h,fitted))
                MeltContentFace(type,w,h,fitted);
            else if(compact && Format.IconOnlyItem(widget))IconOnlyFace(type,w,h);
            else if(compact && type=="systemArea")SystemAreaFace(w,h);
            else if(type=="mediaProgress")ProgressFace(w,h);
            else if(Format.AppContent(widget))AppContentFace(type,w,h,fitted);
            else if(type=="tasks")TaskRows(w,h);
            else if(type=="visualizer")Visualizer(w,h);
            else if(type=="clock" && !fitted)Clock(w,h);
            else if(compact && !fitted && BarPreviewSizing.ResponsiveReadout(type))ReadoutRow(type,w,h);
            else if(h<=46 || fitted || (compact && w<74 && (type=="notifications" || type=="brightness")))Compact(type,w,h);
            else Card(type,w,h);
            if(attached)dc.Pop();
            dc.Pop();
            if(!centerline.IsEmpty){
                if(opacity>=1 && !Joined)dc.DrawRoundedRectangle(null,Stroke(border,weight),centerline,radius,radius); // WidgetJoins.cs paints a joined outline
                dc.Pop();
            }
            dc.Pop();dc=null;
        }
        void Text(string s,double x,double y,double size,Brush color,double max,Typeface font=null,double rowHeight=0,bool fit=false,bool wrap=false,TextAlignment alignment=TextAlignment.Left)
        {
            if(String.IsNullOrEmpty(s)||max<=2||size<1)return;
            var ft=new FormattedText(s,CultureInfo.CurrentCulture,FlowDirection.LeftToRight,font??face,size,color,VisualTreeHelper.GetDpi(this).PixelsPerDip);
            if(fit&&ft.WidthIncludingTrailingWhitespace>max)
                ft.SetFontSize(Math.Max(8,Math.Floor(size*max/ft.WidthIncludingTrailingWhitespace)));
            ft.MaxTextWidth=max;ft.TextAlignment=alignment;
            ft.Trimming=wrap && (Format.S(widget,"type")=="note" || compact && edgeStyle=="melt" && !ContentOnly)?TextTrimming.None:TextTrimming.CharacterEllipsis;
            if(wrap){if(rowHeight>0)ft.MaxTextHeight=Math.Max(1,rowHeight);}else ft.MaxLineCount=1;
            if(rowHeight>0)y+=(rowHeight-ft.Height)/2;
            dc.DrawText(ft,new Point(x,y));
        }
        void Line(double x,double y,double xx,double yy,Brush b,double width)
        {
            double weight=StrokeWidth(width);
            bool vertical=Math.Abs(x-xx)<.0001,horizontal=Math.Abs(y-yy)<.0001;
            if(vertical||horizontal){
                if(vertical)x=xx=CenterOnPixels(x,weight,pixelsX);
                if(horizontal)y=yy=CenterOnPixels(y,weight,pixelsY);
                dc.PushGuidelineSet(new GuidelineSet(vertical?new[]{x-weight/2,x+weight/2}:null,
                                                      horizontal?new[]{y-weight/2,y+weight/2}:null));
            }
            dc.DrawLine(Stroke(b,weight),new Point(x,y),new Point(xx,yy));
            if(vertical||horizontal)dc.Pop();
        }
        void Line(Point a,Point b,Brush color,double width){Line(a.X,a.Y,b.X,b.Y,color,width);}
        void Ring(Point center,double radius,Brush color,double width)
        {
            var box=new Rect(center.X-radius,center.Y-radius,2*radius,2*radius);
            Frame(null,color,box,2*radius,StrokeWidth(width));
        }
        static Point Polar(Point c,double radius,double minutes){double angle=minutes*Math.PI/30-Math.PI/2;return new Point(c.X+radius*Math.Cos(angle),c.Y+radius*Math.Sin(angle));}
        void Dial(Point c,double rad,bool analog)
        {
            double minute=time.Minute;
            Color baseColor=C(ThemeColor(theme,compact?"background":"panel")), tint=C(ThemeColor(theme,"accent"));
            var dialFace=hc?SystemColors.WindowBrush:Solid(Mix(baseColor,tint,analog?.13:.06));
            dc.DrawEllipse(dialFace,null,c,rad,rad);
            if(analog){
                for(int i=0;i<60;i++){
                    bool major=i%5==0;if(!major&&rad*Math.Min(pixelsX,pixelsY)<40)continue;
                    Line(Polar(c,rad*(major?.81:.88),i),Polar(c,rad*.93,i),major?muted:track,major?1.7:1);
                }
                Line(Polar(c,rad*.09,((time.Hour%12)*5+minute/12)+30),Polar(c,rad*.46,(time.Hour%12)*5+minute/12),ink,Math.Max(2.4,rad*.075));
                Line(c,Polar(c,rad*.68,minute),accent,Math.Max(1.8,rad*.048));
                // The runtime's thin second hand when the clock shows seconds.
                if(Format.B(widget,"clockSeconds",false))Line(Polar(c,rad*.14,time.Second+30),Polar(c,rad*.78,time.Second),muted,Math.Max(1,rad*.022));
                dc.DrawEllipse(accent,null,c,2.7,2.7);
            }else{
                int step=rad*Math.Min(pixelsX,pixelsY)<16?5:1;
                for(int i=0;i<60;i+=step)Line(Polar(c,rad*(i%5==0?.75:.83),i),Polar(c,rad*.95,i),i<minute?accent:track,rad>33?1.65:1.15);
                dc.DrawEllipse(ink,null,Polar(c,rad*.86,minute),Math.Max(2,rad*.067),Math.Max(2,rad*.067));
                if(time.Hour>=6&&time.Hour<18){
                    Ring(c,rad*.145,accent,1.6);
                    for(int i=0;i<8;i++)Line(Polar(c,rad*.22,i*7.5),Polar(c,rad*.275,i*7.5),accent,1.3);
                }else{
                    dc.DrawEllipse(accent,null,c,rad*.22,rad*.22);dc.DrawEllipse(dialFace,null,new Point(c.X+rad*.11,c.Y-rad*.095),rad*.19,rad*.19);
                }
            }
        }
        string ShortTime(){return Format.PreviewTime(widget,time);}
        // Large numerals use the display optical size when the theme uses another cut of Segoe UI Variable.
        Typeface DisplayFace()
        {
            string font=Format.S(theme,"font","Segoe UI Variable Text");
            if(font!="Segoe UI Variable Text" && font!="Segoe UI Variable Small")return bold;
            return new Typeface(new FontFamily("Segoe UI Variable Display, "+font+", Segoe UI"),FontStyles.Normal,FontWeights.SemiBold,FontStretches.Normal);
        }
        void Clock(double w,double h)
        {
            string style=Format.S(widget,"style",Format.S(widget,"clockFace","digital"));bool analog=style=="analog";
            bool dateVisible=compact || Format.B(widget,"clockShowDate",true);
            if(h<=46){
                CompactRow("clock",ShortTime(),w,h);return;
            }
            double px=Math.Max(cornerInset,Math.Min(23,w*.07));
            bool showDial=w>=260&&h>=94&&style!="minimal";double rad=Math.Min(49,Math.Min((h-2*px)/2,w*.125));
            double used=showDial?rad*2+28:0;double available=w-2*px-used;
            var date=time.ToString(w>200?"d MMMM yyyy":"MMM d",CultureInfo.CurrentCulture);
            if(analog&&w>=200&&w>=h*1.28){
                rad=Math.Min(h*.35,w*.19);Dial(new Point(px+rad,h*.5),rad,true);
                double left=px+2*rad+Math.Max(14,w*.055);double gutter=w-left-8;
                Text(ShortTime(),left,dateVisible?h*.26:0,Math.Min(36,Math.Min(h*.28,gutter/(ShortTime().Length*.58))),ink,gutter,bold,dateVisible?0:h);
                if(dateVisible)Text(date,left,h*.62,Math.Min(14,h*.12),muted,gutter);return;
            }
            if(analog){Dial(new Point(w*.5,h*.5),Math.Max(8,Math.Min(w,h)*.34),true);return;}
            string digital=ShortTime();
            var numerals=DisplayFace();
            if(dateVisible&&h>=100&&style!="minimal"){
                // Matches the runtime face: large numerals, then the weekday and date on one line.
                double rowTop=px*.55,high=h*.66;
                Text(digital,px-1,rowTop,Math.Min(72,(high-rowTop)*.98),ink,available+4,numerals,high-rowTop,true);
                string weekday=time.ToString("dddd, "+CultureInfo.CurrentCulture.DateTimeFormat.MonthDayPattern,CultureInfo.CurrentCulture);
                Text(weekday,px,high,Math.Min(15,h*.15),accent,available,face,h-px*.75-high,true);
            }else{
                double top=h*.10,space=h*.59;
                double fontSize=Math.Max(12,Math.Min(69,Math.Min(space,available/(digital.Length*.56))));
                Text(digital,px-1,dateVisible?top-5:0,fontSize,ink,available+4,numerals,dateVisible?0:h);
                if(dateVisible)Text(date,px,h*.735,Math.Max(10,Math.Min(15,h*.12)),style=="minimal"?muted:accent,w-2*px-used+8);
            }
            if(showDial)Dial(new Point(w-px-rad,h*.49),rad,false);
        }
        void Compact(string type,double w,double h)
        {
            if(type=="spacer")return;
            string label=type=="gpu"&&gpuNames.Length>0?"17%  "+gpuNames[0]:BarPreviewSizing.BarCaption(widget,time);
            CompactRow(type,label,w,h);
        }
        void TaskRows(double w,double h)
        {
            var apps=BarPreviewSizing.ExampleApps;
            int count=BarPreviewSizing.PreviewAppCount;
            if(count==0){CompactRow("activeWindow","Open apps",w,h);return;}
            var metrics=new BarPreviewSizing.TaskMetrics(widget);
            bool dynamicHeight=Format.S(widget,compact?"barHeightMode":"heightMode","fixed")!="fixed";
            bool fixedSideMelt=compact && !dynamicHeight && !ContentOnly && edgeStyle=="melt" && Format.Vertical(attachedEdge);
            var grid=new BarPreviewSizing.TaskGrid(count,w,h,dynamicHeight,widget,fixedSideMelt);
            double cellWidth=w/grid.Columns,cellHeight=grid.CellHeight;
            if(metrics.Span>0)cellWidth=Math.Min(cellWidth,metrics.Span);
            int nameLimit=Format.N(widget,"taskLabelMaxChars",0);
            double pad=h<=46?Math.Min(12,Math.Min(h*.3125,w*.16)):
                Math.Min(Math.Min(Math.Max(9,Math.Min(21,w*.06)),w*.13),h*.17);
            pad=Math.Max(pad,cornerInset);
            double inset=Math.Min(pad,cellWidth*.16);
            double radius=Format.N(theme,"radius",22);
            string edge=compact&&edgeStyle!="floating"&&!ContentOnly?attachedEdge:"floating";
            bool vertical=Format.Vertical(edge);
            double shoulder=vertical?(baseHeight-h)/2:(baseWidth-w)/2;
            double outerRadius=edge=="floating"?Math.Min(radius,Math.Min(w,h)/2):
                Math.Min(radius,Math.Min((vertical?h:w)/2,(vertical?w:h)-shoulder));
            string marker=Format.S(widget,"taskIndicator","underline");
            // With icons, the icon and name move together as one group (see the runtime's tasksBar).
            string groupAlign=Format.S(widget,"taskLabelAlignment","center");
            string align=metrics.Icons?"left":groupAlign;
            var labelAlignment=align=="center"?TextAlignment.Center:align=="right"?TextAlignment.Right:TextAlignment.Left;
            Brush active=hc?SystemColors.WindowBrush:Solid(Mix(C(ThemeColor(theme,compact?"background":"panel")),C(ThemeColor(theme,"accent")),.13));
            int shown=Math.Min(count,grid.Columns*grid.Rows);
            for(int i=0;i<shown;i++){
                double left=i%grid.Columns*cellWidth,top=grid.Top+(i/grid.Columns)*cellHeight;
                bool more=i==shown-1&&i+1<count,focused=i==0&&!more;
                var cell=new TaskCellGeometry(new Rect(left,top,cellWidth,cellHeight),w,h,radius,outerRadius,edge,!ContentOnly,marker,metrics.Names,
                    pixelsX,pixelsY,originX+(baseWidth-w)/2,originY+(baseHeight-h)/2);
                if(cell.Chip.Width<=0 || cell.Chip.Height<=0)continue;
                if(focused)dc.DrawGeometry(active,null,cell.Highlight());
                double labelPad=cell.HorizontalGap(inset);
                double textLeft=Math.Max(cell.Content.Left,cell.Cell.Left+labelPad);
                double textRight=Math.Min(cell.Content.Right,cell.Cell.Right-labelPad);
                if(metrics.Icons){
                    double available=metrics.Names?textRight-textLeft:cell.Content.Width;
                    double size=Math.Max(0,Math.Min(cell.IconSize(metrics.IconSize),Math.Min(cell.Content.Height,available)));
                    double shift=0;
                    if(metrics.Names && groupAlign!="left" && size>0){
                        string name=more?"More apps":BarPreviewSizing.ShortName(i<apps.Length?apps[i]:"App "+(i+1),nameLimit);
                        var measure=new FormattedText(name,CultureInfo.CurrentCulture,FlowDirection.LeftToRight,focused?bold:face,
                            cell.LabelSize,ink,VisualTreeHelper.GetDpi(this).PixelsPerDip);
                        double group=size+cell.HorizontalGap(6)+measure.WidthIncludingTrailingWhitespace;
                        if(group<available)shift=groupAlign=="right"?available-group:(available-group)/2;
                    }
                    double x=metrics.Names?cell.X(textLeft+shift):cell.X(cell.Content.Left+(cell.Content.Width-size)/2);
                    double y=cell.Y(cell.Content.Top+(cell.Content.Height-size)/2);
                    if(size>0 && compact && edgeStyle=="melt" && !ContentOnly){
                        var room=metrics.Names?new Rect(textLeft,cell.Content.Top,available,cell.Content.Height):cell.Content;
                        var bounds=BarPreviewSizing.FitMeltIcon(edge,w,h,radius,room,x,y,size,pixelsX,pixelsY,
                            originX+(baseWidth-w)/2,originY+(baseHeight-h)/2);
                        if(bounds.IsEmpty)size=0;else{x=bounds.X;y=bounds.Y;size=bounds.Width;}
                    }
                    if(size>0){
                        if(more){
                            for(int n=-1;n<=1;n++)
                                dc.DrawEllipse(ink,null,new Point(x+size*(.5+.25*n),y+size*.5),size*.07,size*.07);
                        }else if(i<apps.Length)dc.DrawImage(TaskPreviewIcons.Get(i),new Rect(x,y,size,size));
                        else Glyph("activeWindow",x,y,size,muted);
                    }
                    if(size>0)textLeft=x+size+cell.HorizontalGap(6);
                }
                if(metrics.Names && cell.Content.Height>0){
                    dc.PushClip(new RectangleGeometry(cell.Content));
                    string label=more?"More apps":BarPreviewSizing.ShortName(i<apps.Length?apps[i]:"App "+(i+1),nameLimit);
                    Text(label,textLeft,cell.Content.Top,cell.LabelSize,ink,textRight-textLeft,focused?bold:face,cell.Content.Height,alignment:labelAlignment);
                    dc.Pop();
                }
                if(focused && !cell.Marker.IsEmpty){
                    var mark=cell.Marker;
                    dc.DrawRoundedRectangle(accent,null,mark,mark.Height/2,mark.Height/2);
                }
            }
        }
        void CompactRow(string type,string label,double w,double h)
        {
            if((type=="notifications" || (type=="brightness" && Format.ReadoutIcon(widget) && !Format.B(widget,"brightnessShowPercent",true))) && w<74){
                double s=Math.Min(17,Math.Min(w,h)-4);
                if(s>0)CompactGlyph(type,(w-s)/2,(h-s)/2,s,iconOverride??accent);
                return;
            }
            // Keep these logical insets in step with the native compact widget renderer.
            double inset=Math.Min(12,Math.Min(h*.3125,w*.16));
            bool clock=type=="clock";
            bool fitted=compact && Format.S(widget,"barHeightMode")=="content";
            bool icon=w>=(fitted?52:clock?80:60) && Format.ReadoutIcon(widget);
            const double iconSize=14,gap=7;
            double labelLeft=inset;
            if(type=="combo"){
                // Mirrors the runtime's combined row: one icon, placed left, right, between the values or not at all.
                string part=Format.IconPart(widget),place=Format.S(widget,"iconPlacement","left");
                var partColor=part=="memory"||part=="volume"||part=="network"||part=="battery"||part=="batteryRate"?secondary:accent;
                double comboSize=Math.Min(14,h*.53);
                if(place=="none"){Text(label,inset,0,comboSize,ink,w-2*inset,face,h);return;}
                if(place=="right"){
                    Text(label,inset,0,comboSize,ink,w-2*inset-iconSize-gap,face,h);
                    CompactGlyph(part,w-inset-iconSize,(h-iconSize)/2,iconSize,iconOverride??partColor);return;
                }
                var values=new List<string>();
                foreach(var p in Format.Parts(widget)){var one=new Json(widget);one["type"]=p;values.Add(BarPreviewSizing.Caption(one,time));}
                if(place=="middle" && values.Count>=2){
                    var first=new FormattedText(values[0],CultureInfo.CurrentCulture,FlowDirection.LeftToRight,face,comboSize,ink,VisualTreeHelper.GetDpi(this).PixelsPerDip);
                    double x=inset;
                    Text(values[0],x,0,comboSize,ink,w-inset-x,face,h);
                    x+=first.WidthIncludingTrailingWhitespace+gap;
                    CompactGlyph(part,x,(h-iconSize)/2,iconSize,iconOverride??partColor);
                    x+=iconSize+gap;
                    string separator=widget.ContainsKey("separator")?Format.S(widget,"separator"):Format.DefaultSeparator;
                    Text(String.Join(separator,values.GetRange(1,values.Count-1)),x,0,comboSize,ink,Math.Max(0,w-inset-x),face,h);
                    return;
                }
                CompactGlyph(part,inset,(h-iconSize)/2,iconSize,iconOverride??partColor);
                Text(label,inset+iconSize+gap,0,comboSize,ink,Math.Max(0,w-2*inset-iconSize-gap),face,h);
                return;
            }
            if(icon){
                var color=!fitted && (type=="memory"||type=="volume"||type=="network")?secondary:accent;
                CompactGlyph(type,inset,(h-iconSize)/2,iconSize,iconOverride??color);
                labelLeft+=iconSize+gap;
            }
            double size=clock?Math.Min(16,h*.47):Math.Min(14,h*.53);
            bool wrap=Format.S(widget,"barHeightMode")=="content";
            double right=w-inset;
            if(type=="nowPlaying" && compact){
                // Mirrors the runtime's bar row: a hairline of the position and previous / play / next buttons.
                if(Format.B(widget,"mediaProgress",true) && h>=24){
                    double y=h-Math.Max(2.5,h*.07);
                    dc.DrawRectangle(Solid(Mix(C(ThemeColor(theme,"panel")),C(ThemeColor(theme,"muted")),.25)),null,new Rect(inset,y-1,w-2*inset,2));
                    dc.DrawRectangle(accent,null,new Rect(inset,y-1,(w-2*inset)*.44,2));
                }
                if(Format.B(widget,"mediaBarControls",true) && w>=200 && h>=30){
                    string[] glyphs={"","",""};
                    for(int i=0;i<3;i++){
                        double x=right-98+i*34,top=(h-28)/2;
                        if(i==1)dc.DrawRoundedRectangle(Solid(Mix(C(ThemeColor(theme,"panel")),C(ThemeColor(theme,"text")),.08)),null,new Rect(x,top,30,28),8,8);
                        Text(glyphs[i],x+8,top+7,14,ink,20,symbols,14);
                    }
                    right-=104;
                }
            }
            Text(label,labelLeft,0,size,ink,right-labelLeft,clock||type=="date"?bold:face,h,clock&&!wrap,wrap);
        }
        void CompactGlyph(string type,double x,double y,double s,Brush color)
        {
            if(type=="activeWindow"){
                double nominal=hc?2:1.5;
                var box=Frame(null,color,new Rect(x+s*.05,y+s*.13,s*.9,s*.73),1,StrokeWidth(nominal));
                if(s*pixelsY>=8)Line(box.Left,y+s*.34,box.Right,y+s*.34,color,nominal);
            }else if(type=="clock"){
                var center=new Point(x+s*.5,y+s*.5);
                double nominal=hc?2:1.5;
                Ring(center,s*.42,color,nominal);
                if(s*Math.Min(pixelsX,pixelsY)>=7){
                    Line(center.X,y+s*.2,center.X,y+s*.52,color,nominal);
                    Line(center.X,y+s*.52,x+s*.72,y+s*.62,color,nominal);
                }
            }else if(type=="fans")FanGlyph(x,y,s,color);
            else{
                Text(Editor.Icon(PreviewGlyph(type)),x,y,s,color,s*1.5,symbols,s);
                PrivacyDot(type,x,y,s,color);
            }
        }
        static readonly Typeface symbols=new Typeface(new FontFamily("Segoe MDL2 Assets"),FontStyles.Normal,FontWeights.Normal,FontStretches.Normal);
        void Glyph(string type,double x,double y,double size,Brush brush)
        {
            if(type=="fans"){FanGlyph(x,y,size,iconOverride??brush);return;}
            Text(Editor.Icon(PreviewGlyph(type)),x,y,size,iconOverride??brush,size*1.5,symbols);
            PrivacyDot(type,x,y,size,iconOverride??brush);
        }
        // The privacy sample has only the microphone in use: the runtime then draws a microphone with
        // the recording dot in its corner (a camera only while the camera is in use).
        internal static string PreviewGlyph(string type){return type=="privacy"?"microphone":type;}
        void PrivacyDot(string type,double x,double y,double s,Brush color)
        {
            if(type!="privacy")return;
            double r=Math.Max(1.2,s*.1);
            dc.DrawEllipse(hc?color:Palette.Get("#F7630C"),null,new Point(x+s*.84,y+s*.16),r,r);
        }
        void Visualizer(double w,double h)
        {
            bool tiny=h<=46;
            double pad=tiny?7:Math.Max(cornerInset,Math.Min(18,w*.07)),top=tiny?5:pad+23,bottom=h-(tiny?5:pad);
            if(!tiny){
                bool glyph=w>=126;
                if(glyph)Glyph("visualizer",pad,pad,13,accent);
                double left=pad+(glyph?21:0);
                Text(Format.S(widget,"visualizerMode")=="waveform"?"Waveform":"Spectrum",left,pad-2,12,muted,w-pad-left,bold);
            }
            if(top>=bottom || w<=2*pad)return;
            bool wave=Format.S(widget,"visualizerMode",Format.S(widget,"style"))=="waveform";
            int count=wave?32:Format.N(widget,"visualizerBands",32);double step=(w-2*pad)/count;
            Color first=((SolidColorBrush)accent).Color,last=((SolidColorBrush)secondary).Color;
            var previous=new Point(pad,(top+bottom)/2);
            for(int i=0;i<count;i++){
                double t=(double)i/(count-1),x=pad+i*step;
                var color=hc?ink:Solid(Mix(first,last,t));
                if(wave){
                    var at=new Point(x,(top+bottom)/2-Math.Sin(t*24)*Math.Sin(Math.PI*t)*(bottom-top)*.38);
                    if(i>0)Line(previous,at,color,1.8);previous=at;
                }else{
                    double amount=2+(bottom-top-2)*(.16+.62*Math.Abs(Math.Sin(t*15))*Math.Sin(Math.PI*t));
                    dc.DrawRoundedRectangle(color,null,new Rect(x,bottom-amount,Math.Max(.4,step*.78),amount),2,2);
                }
            }
        }
        void Card(string type,double w,double h)
        {
            if(type=="spacer")return;
            double pad=Math.Max(cornerInset,Math.Min(18,w*.07)),top=Math.Max(cornerInset,Math.Min(15,h*.13));
            if(type=="gpu"||type=="system"){ReadoutSample(type,w,h);return;}
            if(type=="fans"){FansCard(w,h,pad);return;}
            double title=Math.Max(10,Math.Min(14,h*.15));
            if(type=="cores"){
                pad=Math.Max(cornerInset,ContentResize.CardPadding(w,h,hc?0:Format.N(theme,"radius",22),ContentResize.CardBorder(theme,monitorScale),!compact));
                top=pad;title=12;
            }
            bool glyph=w>=126 && type!="cores";
            Brush headerColor=type=="memory"||type=="network"||type=="battery"||type=="batteryRate"||type=="system"?secondary:accent;
            // "Show label" off: no caption row; the reading or grid starts at the top inset.
            bool caption=Format.CardCaption(widget);
            if(glyph&&caption)Glyph(type,pad,top,title,headerColor);
            double labelLeft=pad+(glyph?title+7:0);
            string headerText=type=="cores"?(Format.B(widget,"logicalThreads",false)?"Logical processors":"Physical cores"):Format.Label(type);
            if(type=="memory"){
                string reading=Format.S(widget,"memoryValue");
                if(reading=="available")headerText="Available memory";
                if(reading=="percent")headerText="Memory in use";
            }
            // The runtime's card captions for the local readouts.
            if(type=="vpn")headerText="VPN";else if(type=="privacy")headerText="Camera and microphone";
            else if(type=="lockKeys")headerText="Keyboard";
            if(caption)Text(headerText,labelLeft,top-1,title,muted,w-pad-labelLeft,bold);
            if(type=="note"){
                string note=BarPreviewSizing.NoteDisplay(Format.S(widget,"noteText",""));
                dc.PushClip(new RectangleGeometry(new Rect(pad,top+22,Math.Max(0,w-2*pad),Math.Max(0,h-top-22-pad))));
                Text(note.Length==0?"Click to write":note,pad,top+22,14,ink,w-2*pad,null,0,false,true);dc.Pop();return;
            }
            if(type=="cores"){
                int count=CpuTopology.Count(Format.B(widget,"logicalThreads",false));
                var grid=CoreCells.Measure(w,h,pad,count,caption);
                if(grid.Columns==0)return;
                int cols=grid.Columns;
                double cw=grid.Width,ch=grid.Height,cy=caption?pad+25:pad,gap=grid.Gap;
                if(caption)Text("28%",w-pad-56,top-2,15,accent,56,bold,0,true,false,TextAlignment.Right);
                string mode=Format.S(widget,"coreLabels","index");
                for(int i=0;i<count;i++){
                    int load=12+i*17%53; var tint=hc?track:Solid(Mix(((SolidColorBrush)track).Color,((SolidColorBrush)secondary).Color,load/100.0));
                    double x=pad+(i%cols)*cw,y=cy+(i/cols)*ch,r=Math.Min(6,(ch-gap)*.24);
                    dc.DrawRoundedRectangle(tint,null,new Rect(x,y,cw-gap,ch-gap),r,r);
                    if(mode!="none" && grid.LabelsFit(mode)){
                        var bg=((SolidColorBrush)tint).Color;
                        var fg=!hc && bg.R*.30+bg.G*.59+bg.B*.11>126?Palette.Get("#15161A"):ink;
                        double inset=Math.Min(6,cw/10),font=ch>24?11:9;
                        if(mode=="usage")font=Math.Min(font,(cw-gap-inset)/2.8);
                        Text(mode=="usage"?load+"%":(i+1).ToString(),x+inset,y,font,fg,cw-gap-inset,bold,ch-gap);
                    }
                }
                return;
            }
            if(type=="nowPlaying"||type=="lyrics"||type=="cpu"){
                double border=ContentResize.CardBorder(theme,monitorScale);
                double cardPad=ContentResize.CardPadding(w,h,hc?0:Format.N(theme,"radius",22),border,!compact);
                if(type=="cpu")HardwareSample(w,h,cardPad,caption?cardPad+22:cardPad+2);
                else MediaSample(type,w,h,cardPad,type=="lyrics"&&h<72?22:cardPad+(type=="lyrics"?22:24));
                return;
            }
            string text="—", sub="";
            if(type=="memory"){
                text=BarPreviewSizing.Caption(widget,time);sub=Format.S(widget,"memoryValue")=="percent"?"24.2 GiB / 32.0 GiB":"of 32.0 GiB";
                if(h<84)sub="";
                if(h>=86){
                    double bar=Math.Max(1,w-2*pad),level=Format.S(widget,"memoryValue")=="available"?.244:.756;
                    dc.DrawRoundedRectangle(track,null,new Rect(pad,h-pad-4,bar,4),2,2);
                    dc.DrawRoundedRectangle(secondary,null,new Rect(pad,h-pad-4,bar*level,4),2,2);
                }
            }else if(type=="network"){
                bool send=Format.S(widget,"networkValue")=="send";
                text=Format.PreviewRate(widget,!send);sub=Format.PreviewRate(widget,send);
                if(h<84&&Format.S(widget,"networkValue")=="both")text=BarPreviewSizing.Caption(widget,time);
                if(h<84)sub="";
                if(h>=84 && Format.S(widget,"networkValue")=="both"){
                    double y=caption?top+title+6:top,row=Math.Max(1,(h-pad-y)/2),rowFont=Math.Min(24,Math.Max(12,row*.72));
                    Text(text,pad,y,rowFont,ink,w-2*pad,bold,row);Text(sub,pad,y+row,rowFont,ink,w-2*pad,bold,row);
                    return;
                }
            }else if(type=="storage" && Format.S(widget,"storageDrive","system")=="all" && h>=86){
                // One row per fixed drive with a bar of the space in use, as the runtime draws it.
                string[] rows={Format.SystemDriveLetter()+":  128 GiB free of 476 GiB",Format.OtherDriveLetter()+": Data  800 GiB free of 931 GiB"};double[] used={1-128.0/476,1-800.0/931};
                double y0=caption?top+24:top,row=Math.Max(26,Math.Min(40,(h-pad-y0)/2)),bar=Math.Max(1,w-2*pad);
                for(int i=0;i<2;i++){
                    double y=y0+row*i;if(y+22>h-pad+.5)break;
                    Text(rows[i],pad,y,12,ink,w-2*pad);
                    dc.DrawRoundedRectangle(track,null,new Rect(pad,y+18,bar,4),2,2);
                    dc.DrawRoundedRectangle(secondary,null,new Rect(pad,y+18,bar*used[i],4),2,2);
                }
                return;
            }else if(type=="vpn" || type=="privacy" || type=="lockKeys" || type=="storage"){
                text=BarPreviewSizing.Caption(widget,time);sub=BarPreviewSizing.ReadoutDetail(widget);
                if(h<84)sub="";
                double level=BarPreviewSizing.ReadoutLevel(widget);
                if(h>=86 && !Double.IsNaN(level)){
                    double bar=Math.Max(1,w-2*pad);
                    dc.DrawRoundedRectangle(track,null,new Rect(pad,h-pad-4,bar,4),2,2);
                    dc.DrawRoundedRectangle(secondary,null,new Rect(pad,h-pad-4,bar*level,4),2,2);
                }
            }else if(type=="note" || type=="tray" || type=="uptime" || type=="startMenu" || type=="notifications" || type=="brightness" || type=="volume"){
                text=BarPreviewSizing.Caption(widget,time);
            }else if(type=="date"){text=Format.PreviewDate(widget,time);}
            else if(type=="addon"){text=Format.S(widget,"addonId","Addon");}
            if(sub==""&&text=="—")sub="Runtime reading";
            double start=caption?top+title+3:top;double size=Math.Min(30,Math.Min(w*.15,(h-start-2)*(sub==""?.80:.49)));
            Text(text,pad,start,size,ink,w-pad*2,bold);if(sub!="")Text(sub,pad,start+size*1.28,Math.Min(12,h*.13),muted,w-pad*2);
        }
    }
}

