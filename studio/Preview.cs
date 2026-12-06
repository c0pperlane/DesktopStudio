using System;
using System.Linq;
using System.Collections.Generic;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Media;
using System.Windows.Shapes;
using System.Windows.Input;
using Json = System.Collections.Generic.Dictionary<string, object>;

namespace DesktopStudio
{
    internal sealed partial class Editor
    {
        readonly Dictionary<string,Rect> bounds=new Dictionary<string,Rect>();
        readonly Dictionary<string,WidgetArt> artwork=new Dictionary<string,WidgetArt>();
        readonly List<FrameworkElement> selectionChrome=new List<FrameworkElement>();
        sealed class BarFace
        {
            internal WidgetArt Art;
            internal Rect Bounds;
            internal bool Contains(Point p)
            {
                return !Bounds.IsEmpty && Art.ContainsFace(new Point(p.X-Bounds.X,p.Y-Bounds.Y),Bounds.Width,Bounds.Height);
            }
        }
        readonly Dictionary<string,BarFace> barFaces=new Dictionary<string,BarFace>();
        WidgetArt pointedItem;
        readonly Path pointerHighlight=new Path{IsHitTestVisible=false};

        bool ContainsPreviewItem(WidgetArt art,Rect placement,Point point)
        {
            if(!art.ContainsFace(new Point(point.X-placement.X,point.Y-placement.Y),placement.Width,placement.Height))return false;
            BarFace bar;
            return !art.ContentOnly || (barFaces.TryGetValue(art.Surface,out bar) && bar.Contains(point));
        }
        bool IntersectsPreviewItem(WidgetArt art,Rect placement,Rect area)
        {
            if(!art.ContentOnly)return art.IntersectsSelection(area,placement);
            BarFace bar;
            return barFaces.TryGetValue(art.Surface,out bar) &&
                bar.Art.IntersectsSelection(Rect.Intersect(area,placement),bar.Bounds);
        }
        WidgetArt PointedItemAt(Canvas canvas,Point point)
        {
            // Visit widget slots in paint order, including any lower card showing
            // through the gap at the upper card's rounded corner.
            for(int i=canvas.Children.Count-1;i>=0;--i){
                var art=canvas.Children[i] as WidgetArt;
                Rect placement;
                if(art!=null && !art.SharedBacking && bounds.TryGetValue(art.ItemId,out placement) &&
                    ContainsPreviewItem(art,placement,point))return art;
            }
            return null;
        }
        Geometry CanvasItemFace(WidgetArt art)
        {
            var shape=art.CanvasFace(bounds[art.ItemId]);
            if(!art.ContentOnly)return shape;
            var bar=barFaces[art.Surface];
            return Geometry.Combine(shape,bar.Art.CanvasFace(bar.Bounds),GeometryCombineMode.Intersect,null,.025,ToleranceType.Absolute);
        }
        void ShowPointedItem(Canvas canvas,WidgetArt art)
        {
            if(art==pointedItem)return;
            pointedItem=art;
            if(art==null){canvas.Children.Remove(pointerHighlight);pointerHighlight.Data=null;return;}
            pointerHighlight.Fill=SystemParameters.HighContrast?SystemColors.HighlightBrush:Brushes.White;
            pointerHighlight.Opacity=SystemParameters.HighContrast?.27:.085;
            pointerHighlight.Data=CanvasItemFace(art);
            if(!canvas.Children.Contains(pointerHighlight))canvas.Children.Add(pointerHighlight);
        }
        PreviewBackdrop previewBackdrop;
        bool previewBlurEnabled;
        double ratio=1;
        Rect PlacementArea(string reference)
        {
            var display=displaySizes[MonitorIndex];
            PreviewDisplayAreas areas;
            // "work" is the area before Desktop Studio's own bars reserve space, as in the runtime,
            // so turning on Reserve bar edges never moves desktop widgets.
            if(displayAreas.TryGetValue(display.Item1,out areas))return reference=="screen"?areas.Screen:areas.Bars;
            return new Rect(0,0,display.Item2,display.Item3);
        }
        Rect PreviewBarArea
        {
            get {
                var display=displaySizes[MonitorIndex];
                PreviewDisplayAreas areas;
                return displayAreas.TryGetValue(display.Item1,out areas)?areas.Bars:new Rect(0,0,display.Item2,display.Item3);
            }
        }
        static MonitorSides EdgeSide(string edge)
        {
            return edge=="top"?MonitorSides.Top:edge=="bottom"?MonitorSides.Bottom:edge=="left"?MonitorSides.Left:MonitorSides.Right;
        }
        Rect BarArea(string edge,string style)
        {
            var area=PreviewBarArea;
            MonitorContact contact;
            if(!displaySides.TryGetValue(displaySizes[MonitorIndex].Item1,out contact))return area;
            bool replaced=edge!="top" && (contact.ReplacedNativeEdge&EdgeSide(edge))!=0;
            if(!replaced && (style=="floating" || (contact.AutoHideStrip&EdgeSide(edge))==0))return area;
            var screen=PlacementArea("screen");
            var start=area.TopLeft;var end=area.BottomRight;
            if(edge=="bottom")end.Y=screen.Bottom;
            else if(edge=="right")end.X=screen.Right;
            else if(edge=="top")start.Y=screen.Top;
            else start.X=screen.Left;
            return new Rect(start,end);
        }
        Rect BarCanvasArea(string edge,string style)
        {
            var area=BarArea(edge,style);
            area.Scale(ratio,ratio);
            return area;
        }
        static Rect OffsetRect(Rect rect,double x,double y)
        {
            if(!rect.IsEmpty)rect.Offset(x,y);
            return rect;
        }
        CornerEnds MeltScreenEnds(string edge)
        {
            MonitorContact contact;
            if(MonitorIndex>=displaySizes.Count || !displaySides.TryGetValue(displaySizes[MonitorIndex].Item1,out contact))return CornerEnds.None;
            return MeltScreenEnds(edge,contact.Available|((contact.AutoHideStrip|contact.ReplacedNativeEdge)&EdgeSide(edge)));
        }
        static CornerEnds MeltScreenEnds(string edge,MonitorSides sides)
        {
            bool side=Format.Vertical(edge);
            var primary=EdgeSide(edge);
            if((sides&primary)==0)return CornerEnds.None;
            return ((sides&(side?MonitorSides.Top:MonitorSides.Left))!=0?CornerEnds.Start:CornerEnds.None)|
                ((sides&(side?MonitorSides.Bottom:MonitorSides.Right))!=0?CornerEnds.End:CornerEnds.None);
        }
        CornerEnds MeltEnds(string edge,string style,Rect rect,double width,double height,double zoom)
        {
            if(style!="melt" || rect.IsEmpty)return CornerEnds.None;
            return PlacedMeltEnds(edge,MeltScreenEnds(edge),rect,width,height,zoom/displaySizes[MonitorIndex].Item4);
        }
        static CornerEnds PlacedMeltEnds(string edge,CornerEnds available,Rect rect,double width,double height,double pixel)
        {
            // Placement and the monitor preview are in zoomed DIPs; test contact at native pixel precision.
            double e=pixel*.49999;
            if(Math.Abs(edge=="top"?rect.Top:edge=="bottom"?height-rect.Bottom:edge=="left"?rect.Left:width-rect.Right)>e)return CornerEnds.None;
            bool side=Format.Vertical(edge);
            if(Math.Abs(side?rect.Top:rect.Left)>e)available&=~CornerEnds.Start;
            if(Math.Abs(side?height-rect.Bottom:width-rect.Right)>e)available&=~CornerEnds.End;
            return available;
        }
        bool CornerReturnFits(string edge,Rect rect,double width,double height,double zoom,double shoulder)
        {
            if(SystemParameters.HighContrast)return false;
            double room=edge=="top"?height-rect.Bottom:edge=="bottom"?rect.Top:edge=="left"?width-rect.Right:rect.Left;
            var screen=displaySizes[MonitorIndex];
            MonitorContact contact;displaySides.TryGetValue(screen.Item1,out contact);
            double reveal=edge=="top"?contact.Reveal.Bottom:edge=="bottom"?contact.Reveal.Top:edge=="left"?contact.Reveal.Right:contact.Reveal.Left;
            return Math.Round(room*screen.Item4/zoom,MidpointRounding.AwayFromZero)-reveal>=Math.Ceiling(shoulder*screen.Item4-1e-8);
        }
        void AttachAt(WidgetArt art,string edge,string style,Rect rect,int radius)
        {
            SetPreviewBackdrop(art,rect,false);
            var area=BarCanvasArea(edge,style);
            var local=OffsetRect(rect,-area.Left,-area.Top);
            CornerEnds ends=art.ContentOnly?CornerEnds.None:MeltEnds(edge,style,local,area.Width,area.Height,ratio);
            double shoulder=ends==CornerEnds.None?0:EdgeShape.Shoulder(edge,style,rect.Width/ratio,rect.Height/ratio,radius,!art.SharedBacking);
            art.SetAttachment(edge,style,ends,shoulder>0 && CornerReturnFits(edge,local,area.Width,area.Height,ratio,shoulder));
        }
        void SetPreviewBackdrop(WidgetArt art,Rect placement,bool detail)
        {
            if(previewBackdrop==null)return;
            Rect region=placement;
            if(region.IsEmpty || region.Width<=0 || region.Height<=0)
                region=new Rect(previewBackdrop.Monitor.Width*.3,previewBackdrop.Monitor.Height*.45,
                    Math.Max(1,art.Width),Math.Max(1,art.Height));
            else region.Scale(1/ratio,1/ratio);
            art.SetBackdrop(previewBackdrop,region,detail,previewBlurEnabled);
        }
        void SetDetailBackdrop(WidgetArt art,string surface,Rect placement)
        {
            SetPreviewBackdrop(art,placement,true);
            BarFace face;
            if(!art.ContentOnly || placement.IsEmpty || !barFaces.TryGetValue(surface,out face) || face.Bounds.IsEmpty)return;
            var region=OffsetRect(placement,-face.Bounds.Left,-face.Bounds.Top);
            art.SharedDetailBackdrop=new VisualBrush(face.Art){ViewboxUnits=BrushMappingMode.Absolute,Viewbox=region,Stretch=Stretch.Fill};
        }
        internal void Paint()
        {
            inventoryPaintPending=false;
            CancelPreviewDrag();
            if(displaySizes.Count==0)return;
            var canvas=Get<Canvas>("PreviewCanvas");var space=Get<Grid>("CanvasSpace");
            var screen=PlacementArea("screen");
            double availableWidth=space.ActualWidth,availableHeight=space.ActualHeight;
            if(availableWidth<5||availableHeight<5){availableWidth=500;availableHeight=280;}
            // Live edit (LiveEditor.cs) paints the full-size overlay: 1 DIP per monitor DIP.
            ratio=live!=null?1:Math.Min(availableWidth/screen.Width,availableHeight/screen.Height);if(ratio<=0||Double.IsNaN(ratio))return;
            double width=screen.Width*ratio,height=screen.Height*ratio;
            ShowPointedItem(canvas,null);
            canvas.Width=width;canvas.Height=height;canvas.Children.Clear();bounds.Clear();artwork.Clear();selectionChrome.Clear();
            barFaces.Clear();
            var theme=Format.Theme(layout);
            canvas.Background=live!=null?live.Wallpaper:WidgetArt.Wallpaper(theme);
            if(previewBackdrop==null || previewBackdrop.Wallpaper!=canvas.Background || previewBackdrop.Monitor!=screen.Size)
                previewBackdrop=new PreviewBackdrop(canvas.Background,screen.Size);
            previewBlurEnabled=SurfaceMaterial.WindowsBlurEnabled();
            double screenCorner=Format.EdgeStyle(layout,"top")=="melt" || Format.EdgeStyle(layout,"dock")=="melt"?0:Math.Min(13,13*ratio);
            canvas.Clip=new RectangleGeometry(new Rect(0,0,width,height),screenCorner,screenCorner);
            var widgets=Format.Each(layout).Where(w=>DisplayOf(w)==MonitorIndex&&Format.B(w,"enabled",true)).ToArray();
            LoadPreviewInventory(widgets);
            double clearance=SideClearance(widgets);
            foreach(string surface in new[]{"top","dock"}){
                var items=widgets.Where(w=>Format.S(w,"surface")==surface).ToArray();
                string edge=Format.Edge(layout,surface),style=Format.EdgeStyle(layout,surface);
                var barArea=BarCanvasArea(edge,style);
                var slots=BarPlacements(items,edge,barArea.Width,barArea.Height,ratio,style,clearance).ToArray();
                if(Format.OneBar(layout,surface)){
                    var face=OffsetRect(BackingBounds(slots,edge,style,barArea.Width,barArea.Height,ratio,clearance),barArea.X,barArea.Y);
                    var backing=new WidgetArt(new Json{{"type","spacer"}},Format.EffectiveTheme(layout,null),true,1,1,DateTime.Now)
                        {SharedBacking=true,IsHitTestVisible=false};
                    backing.SetBarMaterial(layout,surface);
                    barFaces[surface]=new BarFace{Bounds=face,Art=backing};
                    backing.SetAttachment(edge,style);Panel.SetZIndex(backing,-1);canvas.Children.Add(backing);
                    PositionBacking(surface,face);
                }
                foreach(var slot in slots)
                    DrawWidget(slot.Key,OffsetRect(slot.Value,barArea.X,barArea.Y));
            }
            foreach(var w in widgets.Where(w=>!Format.IsBar(Format.S(w,"surface")))){
                var area=PlacementArea(Format.S(w,"positionReference","work"));
                var size=DesktopCardSizing.Measure(w,Format.EffectiveTheme(layout,w),area.Size,displaySizes[MonitorIndex].Item4);
                DrawWidget(w,DesktopPreviewRect(area,Format.N(w,"x",0),Format.N(w,"y",0),
                    (int)size.Width,(int)size.Height));
            }
            ApplyCardJoins(widgets);
            DrawIdleIsland(canvas,width,ratio);
            DrawSelectionChrome(selectedIds);
            DrawCostBadges(canvas,width,height);
            if(canvas.IsMouseOver && Mouse.LeftButton==MouseButtonState.Released)
                ShowPointedItem(canvas,PointedItemAt(canvas,Mouse.GetPosition(canvas)));
            DrawDetail(widgets);
            AfterPaintAccessibility();
            if(widgets.Length==0){
                var t=Text("Drag a widget onto this display",12,false);t.Foreground=Brush("#BDBDBD");t.Width=width;t.TextAlignment=TextAlignment.Center;
                Canvas.SetTop(t,Math.Max(0,height/2-9));canvas.Children.Add(t);
            }
            LivePainted();
        }
        // The native bar is laid out in monitor DIPs. Apply thumbnail zoom only after measuring each row.
        double SideClearance(IEnumerable<Json> widgets)
        {
            var top=widgets.Where(w=>Format.S(w,"surface")=="top").ToArray();
            if(top.Length==0)return 0;
            string style=Format.EdgeStyle(layout,"top");
            string side=Format.Edge(layout,"dock");
            var area=BarArea("top",style);
            double origin=area.Top-BarArea(side,Format.EdgeStyle(layout,"dock")).Top;
            var slots=BarPlacements(top,"top",area.Width,area.Height,1,style).ToArray();
            if(slots.Length==0)return 0;
            bool shared=Format.OneBar(layout,"top");
            Func<Rect,Json,double> bottom=(placed,item)=>{
                if(style!="melt" || !Format.Vertical(side))return placed.Bottom;
                var ends=MeltEnds("top",style,placed,area.Width,area.Height,1);
                var wall=side=="left"?CornerEnds.Start:CornerEnds.End;
                if((ends&wall)==0)return placed.Bottom;
                double radius=SystemParameters.HighContrast?0:Format.N(Format.EffectiveTheme(layout,item),"radius",22);
                double shoulder=EdgeShape.Shoulder("top",style,placed.Width,placed.Height,radius,!shared);
                double scale=displaySizes[MonitorIndex].Item4,extra=Math.Ceiling(shoulder*scale)/scale;
                return CornerReturnFits("top",placed,area.Width,area.Height,1,shoulder)?placed.Bottom+extra:placed.Bottom;
            };
            double depth=shared?bottom(BackingBounds(slots,"top",style,area.Width,area.Height,1,0),null):
                slots.Max(slot=>bottom(slot.Value,slot.Key));
            return origin+depth+BarSpacing.Gap(layout,"top",style)+2;
        }

        void PositionBacking(string surface,Rect rect)
        {
            BarFace face;if(!barFaces.TryGetValue(surface,out face))return;
            var art=face.Art;
            art.Visibility=rect.IsEmpty?Visibility.Hidden:Visibility.Visible;
            if(rect.IsEmpty)return;
            AttachAt(art,Format.Edge(layout,surface),Format.EdgeStyle(layout,surface),rect,Format.SurfaceRadius(layout,surface));
            art.Width=rect.Width;art.Height=rect.Height;
            art.SetLogicalSize(rect.Width/ratio,rect.Height/ratio);
            Canvas.SetLeft(art,rect.Left);Canvas.SetTop(art,rect.Top);
        }
        Rect BackingBounds(IEnumerable<KeyValuePair<Json,Rect>> slots,string edge,string style,double width,double height,double zoom,double clearance)
        {
            Rect union=Rect.Empty;foreach(var slot in slots)union.Union(slot.Value);
            if(union.IsEmpty)return union;
            bool side=Format.Vertical(edge);
            // With a common item size the shared bar keeps its full thickness around smaller items.
            string surface=edge=="top"?"top":"dock";
            double thick=BarSpacing.Band(layout,surface)*zoom;
            if(thick>0){
                double gap=BarSpacing.Gap(layout,surface,style)*zoom;
                union.Union(edge=="bottom"?new Rect(union.X,height-gap-thick,union.Width,thick):
                            edge=="top"?new Rect(union.X,gap,union.Width,thick):
                            edge=="left"?new Rect(gap,union.Y,thick,union.Height):new Rect(width-gap-thick,union.Y,thick,union.Height));
            }
            double start=side?Math.Min(height,clearance*zoom):0,axis=side?height:width;
            double margin=style=="floating"?Math.Min(6*zoom,Math.Max(0,(axis-start-zoom)/2)):0;
            if(edge=="top"){
                double y=Math.Min(union.Top,Math.Min(style=="floating"?6*zoom:0,Math.Max(0,height-zoom)));
                return new Rect(margin,y,Math.Max(0,width-2*margin),union.Bottom-y);
            }
            return side?new Rect(union.Left,start+margin,union.Width,Math.Max(0,height-start-2*margin)):
                new Rect(margin,union.Top,Math.Max(0,width-2*margin),union.Height);
        }
        string TileStyle(string surface){return Format.OneBar(layout,surface)?"floating":Format.EdgeStyle(layout,surface);}
        IEnumerable<KeyValuePair<Json,Rect>> BarPlacements(Json[] items,string edge,double width,double height,double zoom,string style="floating",double topClearance=0)
        {
            bool continuous=Format.OneBar(layout,edge=="top"?"top":"dock");
            var slots=BarIslands(items,edge,width,height,zoom,style,topClearance,continuous?"floating":style);
            if(edge=="top" && MonitorIndex==0 && IslandPreferences.Enabled(layout)){
                var idle=IdleIslandBounds(width,zoom);
                idle.Offset(0,(PreviewBarArea.Top-BarArea("top",style).Top)*zoom);
                slots=slots.Select(slot=>new KeyValuePair<Json,Rect>(slot.Key,ClearIsland(slot.Value,idle,zoom,height)));
            }
            if(continuous){
                var row=slots.ToArray();var band=BackingBounds(row,edge,style,width,height,zoom,topClearance);
                slots=row.Select(slot=>{
                    Rect at=slot.Value;
                    if(Format.Vertical(edge))at.X=band.X+(band.Width-at.Width)/2;
                    else {
                        double y=band.Y+(band.Height-at.Height)/2;
                        at.Y=edge=="top"?Math.Max(at.Y,y):y;
                    }
                    return new KeyValuePair<Json,Rect>(slot.Key,at);
                });
            }
            return slots;
        }
        IEnumerable<KeyValuePair<Json,Rect>> BarIslands(Json[] items,string edge,double width,double height,double zoom,string style,double topClearance,string tileStyle)
        {
            if(items.Length==0)yield break;
            const double margin=6;
            double gap=2;
            bool vertical=Format.Vertical(edge);
            double displayScale=displaySizes[MonitorIndex].Item4;
            MonitorContact contact;
            double nativeDepth=edge!="top" && Format.B(layout,"matchWindowsTaskbarSize",false) &&
                displaySides.TryGetValue(displaySizes[MonitorIndex].Item1,out contact)?contact.NativeTaskbarPixels/displayScale:0;
            string surface=edge=="top"?"top":"dock";
            double crossInset=BarSpacing.Gap(layout,surface,style);
            int commonItem=BarSpacing.Item(layout,surface);
            // Matches the runtime: a floating bottom dock that has replaced Explorer's bottom taskbar
            // centers each item on the taskbar's band, so the dock and the revealed taskbar line up.
            // An explicit gap from the screen edge takes precedence.
            MonitorContact taskbar;
            double nativeLine=edge=="bottom" && style=="floating" && Format.B(layout,"dockOnTaskbarLine",false) && !BarSpacing.CustomGap(layout,surface) &&
                displaySides.TryGetValue(displaySizes[MonitorIndex].Item1,out taskbar) &&
                (taskbar.ReplacedNativeEdge&EdgeSide("bottom"))!=0 && taskbar.NativeTaskbarPixels>0?taskbar.NativeTaskbarPixels/displayScale:0;
            var work=new Size(width/zoom,height/zoom);
            double axis=vertical?work.Height:work.Width,cross=vertical?work.Width:work.Height;
            string modeKey=vertical?"barHeightMode":"barWidthMode",percentKey=vertical?"barHeightPercent":"barWidthPercent";
            bool fullLength=style!="floating" && items.Any(w=>Format.S(w,modeKey)=="percent" && Format.N(w,percentKey,0)==100);
            double start=vertical?Math.Min(topClearance,axis):0;
            if(start>=axis)yield break;
            var rows=Format.Groups.Select(g=>items.Where(w=>Format.S(w,"group","left")==g).ToArray()).ToArray();
            var sizes=new Dictionary<Json,Size>();
            foreach(var item in items){
                var theme=Format.EffectiveTheme(layout,item);
                var size=BarPreviewSizing.Measure(item,theme,edge,tileStyle,work,0,displayScale,nativeDepth);
                if(vertical && size.Width>cross-crossInset)
                    size=BarPreviewSizing.Measure(item,theme,edge,tileStyle,work,Math.Max(1,cross-crossInset),displayScale,nativeDepth);
                if(commonItem>0){if(vertical)size.Width=commonItem;else size.Height=commonItem;}
                sizes.Add(item,size);
            }
            // Floating items thinner than the bar are centred across it, as in the runtime.
            double band=Math.Max(BarSpacing.Band(layout,surface),sizes.Values.Max(s=>vertical?s.Width:s.Height));
            double endInset=fullLength?0:margin;
            if(style=="melt" && tileStyle=="floating"){
                double depth=Math.Min(cross,sizes.Values.Max(size=>vertical?size.Width:size.Height));
                int corner=Format.SurfaceRadius(layout,surface);
                endInset=Math.Max(endInset,EdgeShape.BackingEndInset(axis-start,depth,corner,displayScale));
            }
            endInset=Math.Min(endInset,Math.Max(0,(axis-start-1)/2));
            var seats=tileStyle=="melt"?MeltScreenEnds(edge):CornerEnds.None;
            double startInset=start==0 && (seats&CornerEnds.Start)!=0?0:endInset;
            if((seats&CornerEnds.End)!=0)endInset=0;
            double room=Math.Max(1,axis-start-startInset-endInset);
            var lengths=items.ToDictionary(item=>item,item=>vertical?sizes[item].Height:sizes[item].Width);
            bool dynamic=items.Any(item=>Format.S(item,modeKey,"fixed")!="fixed");
            if(dynamic){
                int gaps=Math.Max(0,items.Length-1);
                if(gaps>0)gap=Math.Min(gap,Math.Max(0,(room-items.Length)/gaps));
                double excess=lengths.Values.Sum()+gaps*gap-room;
                // Percent items give way first, so a full-length strip leaves fitted neighbors their size.
                foreach(string mode in new[]{"percent","content","fixed"}){
                    if(excess<=0)break;
                    var group=items.Where(item=>Format.S(item,modeKey,"fixed")==mode).ToArray();
                    double shrink=group.Sum(item=>Math.Max(0,lengths[item]-1));
                    if(shrink<=0)continue;
                    double factor=Math.Min(1,excess/shrink);
                    foreach(var item in group)lengths[item]-=(lengths[item]-1)*factor;
                    excess-=shrink*factor;
                }
            }
            var totals=rows.Select(row=>row.Sum(w=>lengths[w])+Math.Max(0,row.Length-1)*gap).ToArray();
            double groupGap=gap;
            if(!dynamic){
                // Preserve the original packing and placement of existing fixed-size strips.
                double requested=totals.Sum()+gap*rows.Count(row=>row.Length>0);
                double scale=requested>room?room/requested:1;
                foreach(var item in items)lengths[item]*=scale;
                for(int i=0;i<totals.Length;i++)totals[i]*=scale;
                gap*=scale;
            }
            double end=axis-endInset,first=start+startInset;
            double leftLimit=first+totals[0]+(rows[0].Length>0?groupGap:0);
            double rightLimit=end-totals[2]-(rows[2].Length>0?groupGap:0)-totals[1];
            double center=Math.Max(leftLimit,Math.Min((axis+start-totals[1])/2,rightLimit));
            double[] starts={first,center,end-totals[2]};
            for(int i=0;i<rows.Length;i++){
                double position=starts[i];
                foreach(var item in rows[i]){
                    double length=lengths[item];
                    var size=sizes[item];
                    if(!vertical && Format.S(item,"barHeightMode")=="content" && Math.Abs(size.Width-length)>.001){
                        size=BarPreviewSizing.Measure(item,Format.EffectiveTheme(layout,item),edge,tileStyle,work,length,displayScale,nativeDepth);
                        if(commonItem>0)size.Height=commonItem;
                    }
                    double depth=Math.Max(1,Math.Min(cross-crossInset,vertical?size.Width:size.Height));
                    double centre=style=="floating" && band>depth?Math.Floor((band-depth)*displayScale/2)/displayScale:0;
                    double inset=edge=="top"||edge=="left"?crossInset+centre:cross-crossInset-depth-centre;
                    if(nativeLine>0){
                        double fullDepth=Math.Min(cross,vertical?size.Width:size.Height);
                        if(fullDepth<=nativeLine+.0001){depth=Math.Max(1,fullDepth);inset=cross-depth-Math.Floor((nativeLine-depth)*displayScale/2)/displayScale;}
                    }
                    var rect=vertical?new Rect(inset*zoom,position*zoom,depth*zoom,length*zoom):
                        new Rect(position*zoom,inset*zoom,length*zoom,depth*zoom);
                    if(nativeDepth>0 && style=="melt" && Math.Abs(depth-nativeDepth)<.0001){
                        bool shared=tileStyle=="floating";
                        var ends=shared?MeltScreenEnds(edge):MeltEnds(edge,style,rect,width,height,zoom);
                        if(shared && vertical && start>0)ends&=~CornerEnds.Start;
                        if(ends!=CornerEnds.None && !SystemParameters.HighContrast){
                            double corner=shared?Format.SurfaceRadius(layout,surface):Format.N(Format.EffectiveTheme(layout,item),"radius",22);
                            double extent=shared?axis-start:length;
                            double tail=Math.Floor(displayScale*Math.Min(Math.Min(shared?12:10,corner),
                                Math.Min(extent/(shared?6:8),depth/(shared?4:5)))+.000001)/displayScale*zoom;
                            if(vertical){rect.Width-=tail;if(edge=="right")rect.X+=tail;}
                            else {rect.Height-=tail;rect.Y+=tail;}
                        }
                    }
                    yield return new KeyValuePair<Json,Rect>(item,rect);
                    position+=length+gap;
                }
            }
        }
        const double SelectionOutset=2;
        static bool HasResizeGrip(Json item)
        {return !Format.IsBar(Format.S(item,"surface"))||Format.S(item,"type")=="tasks"||ContentResize.HasReadoutStops(item);}

        Vector ResizeDirection(Json item)
        {
            string surface=Format.S(item,"surface");
            if(!Format.IsBar(surface))return new Vector(1,1);
            string edge=Format.Edge(layout,surface);
            bool farGroup=Format.S(item,"group")=="right";
            return new Vector(edge=="right"||(!Format.Vertical(edge)&&farGroup)?-1:1,
                edge=="bottom"||(Format.Vertical(edge)&&farGroup)?-1:1);
        }

        Point GripCenter(Json item,Rect rect)
        {
            var direction=ResizeDirection(item);
            double dx=Math.Min(2.5,rect.Width/2),dy=Math.Min(2.5,rect.Height/2);
            return new Point(direction.X>0?rect.Right-dx:rect.Left+dx,direction.Y>0?rect.Bottom-dy:rect.Top+dy);
        }
        static WidgetFrame SelectionFrame(Brush accent)
        {
            var frame=new WidgetFrame{BorderBrush=accent,IsHitTestVisible=false,SnapsToDevicePixels=true};
            frame.SetResourceReference(Border.BorderThicknessProperty,"FocusBorderWidth");
            return frame;
        }
        void DrawWidget(Json w,Rect placement)
        {
            string id=Format.S(w,"id");
            bounds[id]=placement;var canvas=Get<Canvas>("PreviewCanvas");
            var theme=Format.EffectiveTheme(layout,w);
            bool compact=Format.IsBar(Format.S(w,"surface"));
            var art=new WidgetArt(w,theme,compact,placement.Width/ratio,
                placement.Height/ratio,DateTime.Now,displaySizes[MonitorIndex].Item4){
                Width=placement.Width,Height=placement.Height};
            string surface=Format.S(w,"surface");
            string edge=Format.Edge(layout,surface),style=Format.EdgeStyle(layout,surface);
            art.SetBarMaterial(layout,surface);
            AttachAt(art,edge,style,placement,Format.N(theme,"radius",22));
            artwork[id]=art;
            Canvas.SetLeft(art,placement.X);Canvas.SetTop(art,placement.Y);canvas.Children.Add(art);
        }
        void DrawSelectionChrome(HashSet<string> ids)
        {
            var canvas=Get<Canvas>("PreviewCanvas");
            foreach(var element in selectionChrome)canvas.Children.Remove(element);
            selectionChrome.Clear();
            if(ids.Count==0)return;
            foreach(var w in Format.Each(layout)){
                string id=Format.S(w,"id");
                Rect placement;
                if(!ids.Contains(id)||!bounds.TryGetValue(id,out placement))continue;
                var theme=Format.EffectiveTheme(layout,w);
                var art=artwork[id];
                var stroke=SystemParameters.HighContrast?SystemColors.HighlightBrush:Brush(Format.S(theme,"accent"));
                FrameworkElement frame;
                if(art.ContentOnly){
                    var face=CanvasItemFace(art);
                    frame=new Path{Data=face,Clip=face,Stroke=stroke,IsHitTestVisible=false,
                        StrokeThickness=2*((Thickness)window.FindResource("FocusBorderWidth")).Left};
                }else{
                    var outline=SelectionFrame(stroke);
                    double radius=Format.N(theme,"radius",22);
                    outline.SetAttachment(Format.Edge(layout,art.Surface),TileStyle(art.Surface),ratio,radius,art.Ends,art.ExtendCorner);
                    double outset=art.Ends==CornerEnds.None?SelectionOutset:0;
                    outline.Width=placement.Width+2*outset;outline.Height=placement.Height+2*outset;
                    double r=Math.Min(radius*ratio,Math.Min(placement.Width,placement.Height)/2);
                    outline.CornerRadius=new CornerRadius(Math.Max(2,r+outset));
                    Canvas.SetLeft(outline,placement.Left-outset);Canvas.SetTop(outline,placement.Top-outset);
                    frame=outline;
                }
                Panel.SetZIndex(frame,1);canvas.Children.Add(frame);selectionChrome.Add(frame);
                if(ids.Count==1&&HasResizeGrip(w)){
                    var handle=new Ellipse{Width=7,Height=7,Fill=stroke,IsHitTestVisible=false};
                    var center=GripCenter(w,placement);
                    Canvas.SetLeft(handle,center.X-3.5);Canvas.SetTop(handle,center.Y-3.5);Panel.SetZIndex(handle,1);canvas.Children.Add(handle);selectionChrome.Add(handle);
                }
            }
        }
        void DrawDetail(Json[] widgets)
        {
            var host=Get<Viewbox>("DetailHost");var title=Get<TextBlock>("DetailTitle");
            // Appearance > Panels styles a shell panel, not a widget: show that panel (PanelPreview.cs).
            if(mode=="theme" && appearancePage=="panels"){DrawPanelDetail();return;}
            var selection=SelectedWidgets;
            if(selection.Length>1){
                var strip=new StackPanel{Orientation=Orientation.Horizontal};
                foreach(var w in selection.Take(3)){
                    string s=Format.S(w,"surface"),edgeName=Format.Edge(layout,s);
                    bool bar=Format.IsBar(s);
                    Rect at;
                    double dw=Format.N(w,"width",316),dh=Format.N(w,"height",126);
                    if(bounds.TryGetValue(Format.S(w,"id"),out at)){dw=at.Width/ratio;dh=at.Height/ratio;}
                    var sample=new WidgetArt(w,Format.EffectiveTheme(layout,w),bar,dw,dh,DateTime.Now,displaySizes[MonitorIndex].Item4){Width=dw,Height=dh};
                    WidgetArt placed;
                    artwork.TryGetValue(Format.S(w,"id"),out placed);
                    sample.SetAttachment(edgeName,Format.EdgeStyle(layout,s),placed==null?CornerEnds.None:placed.Ends,placed!=null && placed.ExtendCorner);
                    sample.SetBarMaterial(layout,s);
                    SetDetailBackdrop(sample,s,at);
                    sample.FitDetailBounds();
                    strip.Children.Add(new Viewbox{Width=126,Height=82,Margin=new Thickness(strip.Children.Count==0?0:8,0,0,0),Child=sample});
                }
                ShowDetail(strip,0,82);
                title.Text=selection.Length>3?"Selection preview · 3 of "+selection.Length+" widgets":"Selection preview · "+selection.Length+" widgets";
                return;
            }
            var item=Choice??widgets.FirstOrDefault(v=>Format.S(v,"type")=="clock")??widgets.FirstOrDefault();
            if(item==null){ShowDetail(null,0,0);title.Text="Widget preview";return;}
            string type=Format.S(item,"type"),surface=Format.S(item,"surface"),edge=Format.Edge(layout,surface);
            bool compact=Format.IsBar(surface);
            string location=surface=="top"?"Top bar":surface=="dock"?(edge=="left"?"Left dock":edge=="right"?"Right dock":"Bottom dock"):"Desktop preview";
            title.Text=Format.Label(type)+" · "+location;
            var theme=Format.EffectiveTheme(layout,item);
            double width=Format.N(item,"width",316),height=Format.N(item,"height",126);
            Rect placement;
            if(bounds.TryGetValue(Format.S(item,"id"),out placement)){width=placement.Width/ratio;height=placement.Height/ratio;}
            else if(compact){var screen=displaySizes[MonitorIndex];var size=BarPreviewSizing.Measure(item,theme,edge,TileStyle(surface),new Size(screen.Item2,screen.Item3),0,screen.Item4);width=size.Width;height=size.Height;}
            if(type=="tasks")title.Text+=" · Sample apps";
            if(type=="activeWindow")title.Text+=" · Sample window";
            if(type=="lyrics"||type=="nowPlaying")title.Text+=" · Sample track";
            if(type=="cpu"||type=="cores"||type=="gpu"||type=="network"||type=="memory"||type=="system")title.Text+=" · Sample readings";
            AppendCost(title,item);
            var art=new WidgetArt(item,theme,compact,width,height,DateTime.Now,displaySizes[MonitorIndex].Item4){Width=width,Height=height};
            WidgetArt source;
            artwork.TryGetValue(Format.S(item,"id"),out source);
            art.SetAttachment(edge,Format.EdgeStyle(layout,surface),source==null?CornerEnds.None:source.Ends,source!=null && source.ExtendCorner);
            art.SetBarMaterial(layout,surface);SetDetailBackdrop(art,surface,placement);art.FitDetailBounds();ShowDetail(art,width,height);
        }
        void CanvasKey(object sender,KeyEventArgs e)
        {
            if(drag!=null||marquee!=null){
                if(e.Key==Key.Escape)CancelPreviewDrag();
                e.Handled=true;return;
            }
            if(NavigateCanvas(e))return;
            if(e.Key==Key.A&&Keyboard.Modifiers==ModifierKeys.Control){SetSelectedIds(bounds.Keys);e.Handled=true;Note(bounds.Count+" widgets selected.",false);return;}
            if(e.Key==Key.Escape&&selectedIds.Count>0){Choose("");e.Handled=true;return;}
            if(selectedIds.Count>1 && e.Key==Key.Delete){
                var items=SelectedWidgets;
                Change(()=>{var list=Format.Widgets(layout);foreach(var item in items)list.Remove(item);selected="";},"Removed "+items.Length+" widgets.");
                e.Handled=true;return;
            }
            var w=Choice;if(w==null)return;
            if(e.Key==Key.Delete){Remove(w);e.Handled=true;return;}
            int delta=Keyboard.Modifiers.HasFlag(ModifierKeys.Shift)?12:1;
            int x=e.Key==Key.Left?-delta:e.Key==Key.Right?delta:0,y=e.Key==Key.Up?-delta:e.Key==Key.Down?delta:0;
            if(x==0&&y==0)return;e.Handled=true;
            if(Format.IsBar(Format.S(w,"surface"))){
                int deltaAlong=Format.Vertical(Format.Edge(layout,Format.S(w,"surface")))?y:x;
                if(deltaAlong!=0)Reorder(w,Math.Sign(deltaAlong));return;
            }
            Rect area=PlacementArea(Format.S(w,"positionReference","work"));
            Change(()=>{w["x"]=Math.Max(0,Math.Min(LogicalDip(area.Width)-Format.N(w,"width",160),Format.N(w,"x",0)+x));w["y"]=Math.Max(0,Math.Min(LogicalDip(area.Height)-Format.N(w,"height",60),Format.N(w,"y",0)+y));},"Nudged widget.","nudge:"+Format.S(w,"id"));
        }
    }
}

