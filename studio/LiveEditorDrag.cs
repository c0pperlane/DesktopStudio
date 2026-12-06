using System;
using System.Collections.Generic;
using System.Linq;
using System.Windows;
using System.Windows.Automation;
using System.Windows.Controls;
using System.Windows.Input;
using System.Windows.Media;
using System.Windows.Media.Animation;
using System.Windows.Shapes;
using Json = System.Collections.Generic.Dictionary<string, object>;

namespace DesktopStudio
{
    // Live edit input: the editor's drag engine at 1:1, plus what a full-size desktop needs on top of
    // it: eight resize handles, distance readouts, grid placement, neighbours that glide aside, and
    // keyboard placement.
    internal sealed partial class Editor
    {
        sealed partial class LiveSession
        {
            static readonly DragSnapSettings NoSnap=new DragSnapSettings{Enabled=false};
            const int GridStep=8;

            void HookInput()
            {
                Canvas.PreviewMouseLeftButtonDown+=CanvasDown;
                Canvas.PreviewMouseMove+=CanvasMove;
                Canvas.PreviewMouseLeftButtonUp+=CanvasUp;
                Canvas.LostMouseCapture+=delegate{if(ed.drag!=null || ed.marquee!=null)ed.CancelPreviewDrag();ClearReadouts();RefreshChrome();};
                Canvas.MouseLeave+=delegate{if(ed.drag==null)ed.ShowPointedItem(Canvas,null);};
                Canvas.PreviewKeyDown+=CanvasKeyDown;
                Canvas.DragOver+=delegate(object sender,DragEventArgs e){
                    e.Effects=e.Data.GetDataPresent("DesktopStudio.WidgetType")?DragDropEffects.Copy:DragDropEffects.None;e.Handled=true;
                };
                Canvas.Drop+=delegate(object sender,DragEventArgs e){
                    if(!e.Data.GetDataPresent("DesktopStudio.WidgetType"))return;
                    e.Handled=true;
                    CloseLibrary(false);
                    ed.AddAt((string)e.Data.GetData("DesktopStudio.WidgetType"),e.GetPosition(Canvas));
                    Canvas.Focus();
                };
                Chrome.PreviewMouseMove+=ChromeMove;
                Chrome.PreviewMouseLeftButtonUp+=ChromeUp;
                Chrome.LostMouseCapture+=delegate{if(resize!=null)EndResize(true);};
            }

            // ------------------------------------------------------------ Mouse
            void CanvasDown(object sender,MouseButtonEventArgs e)
            {
                var point=e.GetPosition(Canvas);
                if(e.ClickCount==2){
                    var hit=ed.PointedItemAt(Canvas,point);
                    if(hit!=null){
                        ed.CancelPreviewDrag();
                        if(!ed.selectedIds.Contains(hit.ItemId) || ed.selectedIds.Count!=1)ed.Choose(hit.ItemId);
                        OpenInspector(false);
                        e.Handled=true;return;
                    }
                }
                Canvas.Focus();
                if(!ed.StartPreviewDrag(point,Keyboard.Modifiers))return;
                if(ed.drag!=null && !ed.liveSnap)ed.drag.Settings=NoSnap;
                if(!Canvas.CaptureMouse())ed.CancelPreviewDrag();
                e.Handled=true;
            }

            void CanvasMove(object sender,MouseEventArgs e)
            {
                var point=e.GetPosition(Canvas);
                if(ed.drag==null && ed.marquee==null){
                    var art=ed.PointedItemAt(Canvas,point);
                    ed.ShowPointedItem(Canvas,art);
                    Canvas.Cursor=OverGrip(point)?Cursors.SizeNWSE:art!=null?Cursors.SizeAll:null;
                    return;
                }
                if(e.LeftButton!=MouseButtonState.Pressed){ed.CancelPreviewDrag();ClearReadouts();RefreshChrome();return;}
                ed.UpdatePreviewDrag(point,Keyboard.Modifiers);
                AfterDragUpdate();
            }

            void CanvasUp(object sender,MouseButtonEventArgs e)
            {
                if(ed.drag==null && ed.marquee==null)return;
                e.Handled=true;
                var point=e.GetPosition(Canvas);var modifiers=Keyboard.Modifiers;
                var d=ed.drag;
                ClearReadouts();
                // On the grid, the drop keeps the grid position the ghost showed.
                if(d!=null && ed.liveGrid && !d.Resize && (modifiers&ModifierKeys.Control)==0 && new Rect(0,0,Canvas.Width,Canvas.Height).Contains(point)){
                    ed.UpdatePreviewDrag(point,modifiers);
                    if(d.Moving && d.Surface!=null && !Format.IsBar(d.Surface)){
                        ApplyGrid(d,ed.PreciseAxis(d,true),ed.PreciseAxis(d,false));
                        ed.CancelPreviewDrag();
                        ed.Change(()=>ed.CommitPlacement(d),"Moved widget.");
                        return;
                    }
                }
                ed.FinishPreviewDrag(point,modifiers);
                RefreshChrome();
            }

            // The editor's own corner grip on bar widgets that can be resized.
            bool OverGrip(Point point)
            {
                var item=ed.Choice;Rect at;
                if(item==null || !HasResizeGrip(item) || !Format.IsBar(Format.S(item,"surface")) || !ed.bounds.TryGetValue(Format.S(item,"id"),out at))return false;
                var c=ed.GripCenter(item,at);
                return Math.Abs(c.X-point.X)<=5.5 && Math.Abs(c.Y-point.Y)<=5.5;
            }

            // After every engine update: grid, readouts and gliding neighbours.
            internal void AfterDragUpdate()
            {
                var d=ed.drag;
                ClearReadouts();
                AnimateShifts();
                if(d==null || !d.Moving || d.Surface==null){return;}
                HideHandles();
                if(d.Resize || Format.IsBar(d.Surface)){
                    if(!d.Proposed.IsEmpty)Pill(Format.SurfaceNames[Math.Max(0,Array.IndexOf(Format.Surfaces,d.Surface))]+
                        (d.Group!=null?" · "+(d.Group=="left"?"start":d.Group=="right"?"end":"centre"):""),d.Proposed,false);
                    return;
                }
                // Precise placement (PrecisionDrag.cs) leaves the grid aside per crept axis only.
                bool preciseX=ed.PreciseAxis(d,true),preciseY=ed.PreciseAxis(d,false);
                bool precise=preciseX||preciseY;
                if(ed.liveGrid)ApplyGrid(d,preciseX,preciseY);
                var area=ed.PlacementArea(d.Reference);
                var shown=ed.DesktopPreviewRect(area,d.X,d.Y,d.Width,d.Height);
                Measure(shown,area,ed.BarInsetsFor(d.Reference,area,d.Id),d.Siblings,d.X,d.Y,d.Width,d.Height,precise,false);
            }

            internal void Announce(string text){Say(text,false);}

            // Grid placement: positions that did not snap to a guide land on multiples of 8 DIP.
            void ApplyGrid(PreviewDrag d,bool preciseX,bool preciseY)
            {
                var area=ed.PlacementArea(d.Reference);
                int limitX=Math.Max(0,LogicalDip(area.Width)-d.Width),limitY=Math.Max(0,LogicalDip(area.Height)-d.Height);
                bool bypass=(Keyboard.Modifiers&ModifierKeys.Alt)!=0;
                if(bypass)return;
                if(!preciseX && (d.VerticalGuide==null || d.VerticalGuide.Visibility!=Visibility.Visible))
                    d.X=Math.Max(0,Math.Min(limitX,(int)Math.Round(d.X/(double)GridStep)*GridStep));
                if(!preciseY && (d.HorizontalGuide==null || d.HorizontalGuide.Visibility!=Visibility.Visible))
                    d.Y=Math.Max(0,Math.Min(limitY,(int)Math.Round(d.Y/(double)GridStep)*GridStep));
                ed.ShowGhost(d,ed.DesktopPreviewRect(area,d.X,d.Y,d.Width,d.Height));
            }

            // ------------------------------------------------------------ Gliding neighbours
            // The engine moves bar peers aside with a fresh translation; ease each one there instead.
            readonly Dictionary<WidgetArt,TranslateTransform> glides=new Dictionary<WidgetArt,TranslateTransform>();
            void AnimateShifts()
            {
                foreach(var art in ed.artwork.Values){
                    TranslateTransform mine;
                    glides.TryGetValue(art,out mine);
                    var current=art.RenderTransform as TranslateTransform;
                    Vector target;
                    if(current!=null && current!=mine)target=new Vector(current.X,current.Y);
                    else if(current==null && mine!=null)target=new Vector(0,0);
                    else continue;
                    if(mode==LiveMode.Headless || !LiveReveal.MotionAllowed){glides.Remove(art);continue;}
                    double fromX=mine!=null?mine.X:0,fromY=mine!=null?mine.Y:0;
                    if(Math.Abs(fromX-target.X)<.01 && Math.Abs(fromY-target.Y)<.01 && mine!=null){art.RenderTransform=mine;continue;}
                    var glide=new TranslateTransform(fromX,fromY);
                    var ease=new CubicEase{EasingMode=EasingMode.EaseOut};
                    glide.BeginAnimation(TranslateTransform.XProperty,new DoubleAnimation(target.X,TimeSpan.FromMilliseconds(150)){EasingFunction=ease});
                    glide.BeginAnimation(TranslateTransform.YProperty,new DoubleAnimation(target.Y,TimeSpan.FromMilliseconds(150)){EasingFunction=ease});
                    art.RenderTransform=glide;
                    glides[art]=glide;
                }
            }
            void ForgetShifts(){glides.Clear();}

            // ------------------------------------------------------------ Readouts
            readonly List<UIElement> readouts=new List<UIElement>();
            Brush AccentBrush{get{return SystemParameters.HighContrast?SystemColors.HighlightBrush:Palette.Get(accent);}}
            Brush AccentInk{get{return SystemParameters.HighContrast?SystemColors.HighlightTextBrush:Palette.InkOn(accent);}}

            void ClearReadouts()
            {
                foreach(var r in readouts)Chrome.Children.Remove(r);
                readouts.Clear();
            }
            void AddReadout(UIElement element){readouts.Add(element);Chrome.Children.Add(element);}

            // What the readout last showed, for the self-tests: the padding to the nearest edge (the
            // area's, or a bar's inner edge) and to the nearest widget on each axis; int.MinValue = none.
            internal int ReadEdgeX=int.MinValue,ReadEdgeY=int.MinValue,ReadWidgetX=int.MinValue,ReadWidgetY=int.MinValue;
            internal string ReadText="";
            internal bool ReadPrecise;

            // The position and size, plus the exact padding to the nearest edge and the nearest widget on
            // each axis, in whole DIPs as they will be saved. Precise placement dashes the lines and adds
            // a "Precise" chip.
            void Measure(Rect rect,Rect area,BarInsets insets,Rect[] siblings,int x,int y,int width,int height,bool precise,bool sizeFirst)
            {
                ReadEdgeX=ReadEdgeY=ReadWidgetX=ReadWidgetY=int.MinValue;ReadText="";ReadPrecise=precise;
                if(rect.IsEmpty)return;
                siblings=siblings??new Rect[0];
                int firstX=Double.IsNaN(insets.Left)?0:LogicalDip(insets.Left),lastX=Double.IsNaN(insets.Right)?LogicalDip(area.Width):LogicalDip(insets.Right);
                int firstY=Double.IsNaN(insets.Top)?0:LogicalDip(insets.Top),lastY=Double.IsNaN(insets.Bottom)?LogicalDip(area.Height):LogicalDip(insets.Bottom);
                // A card tucked under a bar (flush with the area's own edge) measures from that edge.
                if(x<firstX)firstX=0;
                if(x+width>lastX)lastX=LogicalDip(area.Width);
                if(y<firstY)firstY=0;
                if(y+height>lastY)lastY=LogicalDip(area.Height);
                double cx=rect.Left+rect.Width/2,cy=rect.Top+rect.Height/2;
                // Edges: the nearer side on each axis.
                int left=x-firstX,right=lastX-(x+width),top=y-firstY,bottom=lastY-(y+height);
                bool toLeft=left<=right,toTop=top<=bottom;
                ReadEdgeX=toLeft?left:right;ReadEdgeY=toTop?top:bottom;
                if(toLeft)Span(area.Left+firstX,rect.Left,cy,true,precise,ReadEdgeX);else Span(rect.Right,area.Left+lastX,cy,true,precise,ReadEdgeX);
                if(toTop)Span(area.Top+firstY,rect.Top,cx,false,precise,ReadEdgeY);else Span(rect.Bottom,area.Top+lastY,cx,false,precise,ReadEdgeY);
                // Widgets: the nearest one beside (sharing some height) or above/below (sharing some width).
                int bestX=int.MaxValue,bestY=int.MaxValue;double fromX=0,toX=0,atX=0,fromY=0,toY=0,atY=0;bool widgetLeft=false,widgetTop=false;
                foreach(var s in siblings){
                    int sl=LogicalDip(s.Left-area.Left),sr=LogicalDip(s.Right-area.Left),st=LogicalDip(s.Top-area.Top),sb=LogicalDip(s.Bottom-area.Top);
                    bool rows=sb>y && st<y+height,cols=sr>x && sl<x+width;
                    if(rows){
                        double across=(Math.Max(rect.Top,s.Top)+Math.Min(rect.Bottom,s.Bottom))/2;
                        if(sr<=x && x-sr<bestX){bestX=x-sr;fromX=s.Right;toX=rect.Left;atX=across;widgetLeft=true;}
                        if(sl>=x+width && sl-(x+width)<bestX){bestX=sl-(x+width);fromX=rect.Right;toX=s.Left;atX=across;widgetLeft=false;}
                    }
                    if(cols){
                        double across=(Math.Max(rect.Left,s.Left)+Math.Min(rect.Right,s.Right))/2;
                        if(sb<=y && y-sb<bestY){bestY=y-sb;fromY=s.Bottom;toY=rect.Top;atY=across;widgetTop=true;}
                        if(st>=y+height && st-(y+height)<bestY){bestY=st-(y+height);fromY=rect.Bottom;toY=s.Top;atY=across;widgetTop=false;}
                    }
                }
                // Far neighbours are named in the caption only, so the lines stay about the card's surroundings.
                if(bestX!=int.MaxValue){ReadWidgetX=bestX;if(bestX<=MeasureReach && (widgetLeft!=toLeft || Math.Abs(atX-cy)>10))Span(fromX,toX,atX,true,precise,bestX);}
                if(bestY!=int.MaxValue){ReadWidgetY=bestY;if(bestY<=MeasureReach && (widgetTop!=toTop || Math.Abs(atY-cx)>10))Span(fromY,toY,atY,false,precise,bestY);}
                string place="x "+x+"   y "+y,size=width+" × "+height;
                string main=sizeFirst?size+"   "+place:place+"   "+size;
                string gaps="edge "+(toLeft?"← ":"→ ")+ReadEdgeX+"  "+(toTop?"↑ ":"↓ ")+ReadEdgeY;
                if(ReadWidgetX!=int.MinValue || ReadWidgetY!=int.MinValue){
                    gaps+="     widget";
                    if(ReadWidgetX!=int.MinValue)gaps+=(widgetLeft?" ← ":" → ")+ReadWidgetX;
                    if(ReadWidgetY!=int.MinValue)gaps+=(widgetTop?"  ↑ ":"  ↓ ")+ReadWidgetY;
                }
                ReadText=main+" | "+gaps+(precise?" | Precise":"");
                ReadoutPill(main,gaps,precise,rect);
            }

            // The position caption with a second line of paddings and, in precise placement, a chip.
            const int MeasureReach=480;
            void ReadoutPill(string main,string sub,bool precise,Rect rect)
            {
                bool contrast=SystemParameters.HighContrast;
                var ink=contrast?SystemColors.WindowTextBrush:Palette.Get("#F2F2F2");
                var head=new StackPanel{Orientation=Orientation.Horizontal};
                head.Children.Add(new TextBlock{Text=main,FontSize=11.5,FontWeight=FontWeights.SemiBold,Foreground=ink,VerticalAlignment=VerticalAlignment.Center});
                if(precise)head.Children.Add(new Border{Background=AccentBrush,CornerRadius=new CornerRadius(4),Padding=new Thickness(5,0,5,1),Margin=new Thickness(8,0,0,0),
                    VerticalAlignment=VerticalAlignment.Center,Child=new TextBlock{Text="Precise",FontSize=10.5,FontWeight=FontWeights.SemiBold,Foreground=AccentInk}});
                var stack=new StackPanel();
                stack.Children.Add(head);
                stack.Children.Add(new TextBlock{Text=sub,FontSize=10.5,Foreground=ink,Opacity=contrast?1:.78,Margin=new Thickness(0,1,0,0)});
                var label=new Border{Child=stack,CornerRadius=new CornerRadius(7),Padding=new Thickness(7,2,7,3),IsHitTestVisible=false,SnapsToDevicePixels=true,
                    Background=contrast?SystemColors.WindowBrush:Palette.Get("#E6161616"),BorderBrush=contrast?SystemColors.WindowTextBrush:Palette.Get("#40FFFFFF"),
                    BorderThickness=new Thickness(1)};
                AutomationProperties.SetName(label,main+", "+sub+(precise?", precise":""));
                label.Measure(new Size(Double.PositiveInfinity,Double.PositiveInfinity));
                var size=label.DesiredSize;
                double y=rect.Top-size.Height-8;
                double x=Math.Max(4,Math.Min(Size.Width-size.Width-4,rect.Left));
                // Above the card unless that covers the screen edge or a bar's items; then below it.
                var above=new Rect(x,y,size.Width,size.Height);
                if(y<4 || new[]{"top","dock"}.Select(b=>ed.BarExtent(b,null)).Any(b=>!b.IsEmpty && b.IntersectsWith(above)))y=rect.Bottom+8;
                y=Math.Min(Size.Height-size.Height-4,y);
                System.Windows.Controls.Canvas.SetLeft(label,Math.Round(x*Scale)/Scale);System.Windows.Controls.Canvas.SetTop(label,Math.Round(y*Scale)/Scale);
                AddReadout(label);
            }

            // A thin measuring line from `from` to `to` along one axis at `across`, with its length.
            void Span(double from,double to,double across,bool horizontal,bool dashed=false,int value=int.MinValue)
            {
                double length=to-from;
                if(length<.5)return;
                double px=1/Scale;
                double at=Math.Round(across*Scale)/Scale;
                if(dashed){
                    // Dash lengths are in stroke thicknesses: 4 and 3 DIP.
                    var dash=new Line{Stroke=AccentBrush,StrokeThickness=px,StrokeDashArray=new DoubleCollection{4/px,3/px},IsHitTestVisible=false};
                    if(horizontal){dash.X1=from;dash.X2=to;dash.Y1=dash.Y2=at+px/2;}else{dash.Y1=from;dash.Y2=to;dash.X1=dash.X2=at+px/2;}
                    AddReadout(dash);
                }else{
                    var line=new Rectangle{Fill=AccentBrush,IsHitTestVisible=false,SnapsToDevicePixels=true};
                    if(horizontal){line.Width=length;line.Height=px;System.Windows.Controls.Canvas.SetLeft(line,from);System.Windows.Controls.Canvas.SetTop(line,at);}
                    else{line.Width=px;line.Height=length;System.Windows.Controls.Canvas.SetLeft(line,at);System.Windows.Controls.Canvas.SetTop(line,from);}
                    AddReadout(line);
                }
                foreach(double end in new[]{from,to}){
                    var tick=new Rectangle{Fill=AccentBrush,IsHitTestVisible=false};
                    if(horizontal){tick.Width=px;tick.Height=9;System.Windows.Controls.Canvas.SetLeft(tick,Math.Min(end,to-px));System.Windows.Controls.Canvas.SetTop(tick,at-4);}
                    else{tick.Width=9;tick.Height=px;System.Windows.Controls.Canvas.SetLeft(tick,at-4);System.Windows.Controls.Canvas.SetTop(tick,Math.Min(end,to-px));}
                    AddReadout(tick);
                }
                var label=Label((value!=int.MinValue?value:(int)Math.Round(length)).ToString());
                label.Measure(new Size(Double.PositiveInfinity,Double.PositiveInfinity));
                var size=label.DesiredSize;
                double mid=from+length/2;
                double lx=horizontal?mid-size.Width/2:at+6,ly=horizontal?at-size.Height-4:mid-size.Height/2;
                // Short spans at the screen edge keep their number on screen.
                lx=Math.Max(4,Math.Min(Size.Width-size.Width-4,lx));ly=Math.Max(4,Math.Min(Size.Height-size.Height-4,ly));
                System.Windows.Controls.Canvas.SetLeft(label,Math.Round(lx*Scale)/Scale);System.Windows.Controls.Canvas.SetTop(label,Math.Round(ly*Scale)/Scale);
                AddReadout(label);
            }

            Border Label(string text)
            {
                var t=new TextBlock{Text=text,FontSize=11.5,FontWeight=FontWeights.SemiBold,Foreground=AccentInk};
                return new Border{Child=t,Background=AccentBrush,CornerRadius=new CornerRadius(6),Padding=new Thickness(6,1,6,2),IsHitTestVisible=false,
                    SnapsToDevicePixels=true};
            }

            // A caption just above (or below) `rect`.
            void Pill(string text,Rect rect,bool track)
            {
                var label=Label(text);
                if(!SystemParameters.HighContrast){label.Background=Palette.Get("#E6161616");((TextBlock)label.Child).Foreground=Palette.Get("#F2F2F2");
                    label.BorderBrush=Palette.Get("#40FFFFFF");label.BorderThickness=new Thickness(1);}
                label.Measure(new Size(Double.PositiveInfinity,Double.PositiveInfinity));
                var size=label.DesiredSize;
                double y=rect.Top-size.Height-8;
                if(y<4)y=rect.Bottom+8;
                double x=Math.Max(4,Math.Min(Size.Width-size.Width-4,rect.Left));
                System.Windows.Controls.Canvas.SetLeft(label,Math.Round(x*Scale)/Scale);System.Windows.Controls.Canvas.SetTop(label,Math.Round(y*Scale)/Scale);
                if(track)AddReadout(label);else AddReadout(label);
            }

            // ------------------------------------------------------------ Selection handles
            readonly List<UIElement> handles=new List<UIElement>();
            static readonly int[,] HandleSides={{-1,-1},{0,-1},{1,-1},{1,0},{1,1},{0,1},{-1,1},{-1,0}};
            static readonly string[] HandleNames={"top left","top","top right","right","bottom right","bottom","bottom left","left"};

            void HideHandles()
            {
                foreach(var h in handles)Chrome.Children.Remove(h);
                handles.Clear();
            }

            internal int HandleCount{get{return handles.Count;}}

            // Eight handles around a single selected desktop widget, and its name and size above it.
            internal void RefreshChrome()
            {
                HideHandles();
                if(ended || resize!=null || ed.drag!=null)return;
                var item=ed.Choice;Rect at;
                if(item==null || Format.IsBar(Format.S(item,"surface")) || !ed.bounds.TryGetValue(Format.S(item,"id"),out at))return;
                var caption=Label(Format.Label(Format.S(item,"type"))+"   "+LogicalDip(at.Width)+" × "+LogicalDip(at.Height));
                if(!SystemParameters.HighContrast){caption.Background=Palette.Get("#E6161616");((TextBlock)caption.Child).Foreground=Palette.Get("#F2F2F2");
                    caption.BorderBrush=Palette.Get("#40FFFFFF");caption.BorderThickness=new Thickness(1);}
                caption.Measure(new Size(Double.PositiveInfinity,Double.PositiveInfinity));
                double cy=at.Top-caption.DesiredSize.Height-10;
                // Above the widget unless that would cover the screen edge or a top bar item.
                var above=new Rect(at.Left,cy,caption.DesiredSize.Width,caption.DesiredSize.Height);
                bool covers=cy<4 || Format.Each(ed.layout).Any(w=>{Rect r;return Format.IsBar(Format.S(w,"surface")) && ed.bounds.TryGetValue(Format.S(w,"id"),out r) && r.IntersectsWith(above);});
                if(covers)cy=at.Bottom+10;
                System.Windows.Controls.Canvas.SetLeft(caption,Math.Round(Math.Max(4,at.Left)*Scale)/Scale);
                System.Windows.Controls.Canvas.SetTop(caption,Math.Round(cy*Scale)/Scale);
                handles.Add(caption);Chrome.Children.Add(caption);
                double o=SelectionOutset;
                var frame=new Rect(at.Left-o,at.Top-o,at.Width+2*o,at.Height+2*o);
                for(int i=0;i<8;i++){
                    int hx=HandleSides[i,0],hy=HandleSides[i,1];
                    if((hx==0 && frame.Width<36) || (hy==0 && frame.Height<36))continue;
                    double x=hx<0?frame.Left:hx>0?frame.Right:frame.Left+frame.Width/2;
                    double y=hy<0?frame.Top:hy>0?frame.Bottom:frame.Top+frame.Height/2;
                    var knob=new Border{Width=9,Height=9,CornerRadius=new CornerRadius(2.5),BorderThickness=new Thickness(1.5),
                        BorderBrush=AccentBrush,Background=SystemParameters.HighContrast?SystemColors.WindowBrush:Palette.Get("#FFFFFF"),IsHitTestVisible=false,
                        HorizontalAlignment=HorizontalAlignment.Center,VerticalAlignment=VerticalAlignment.Center};
                    // A larger, invisible target around each knob.
                    var target=new Grid{Width=18,Height=18,Background=Brushes.Transparent,Cursor=hx*hy>0?Cursors.SizeNWSE:hx*hy<0?Cursors.SizeNESW:hx!=0?Cursors.SizeWE:Cursors.SizeNS};
                    target.Children.Add(knob);
                    AutomationProperties.SetName(target,"Resize "+HandleNames[i]);
                    int sx=hx,sy=hy;
                    target.MouseLeftButtonDown+=(s,e)=>{BeginResize(sx,sy,e.GetPosition(Canvas));e.Handled=true;};
                    System.Windows.Controls.Canvas.SetLeft(target,Math.Round((x-9)*Scale)/Scale);
                    System.Windows.Controls.Canvas.SetTop(target,Math.Round((y-9)*Scale)/Scale);
                    handles.Add(target);Chrome.Children.Add(target);
                }
            }

            // ------------------------------------------------------------ Resizing desktop widgets
            sealed class LiveResize
            {
                internal Json Item,Model,Theme;
                internal string Id,Reference;
                internal int Hx,Hy,X,Y,Width,Height;
                internal bool ChangedWidth,ChangedHeight;
                internal Rect Start,Area;
                internal Point Down;
                internal WidgetArt Ghost,Original;
                internal string[] GpuNames;
                internal Rectangle GuideX,GuideY;
                internal BarInsets Insets;
                internal Rect[] Siblings;
            }
            LiveResize resize;
            internal bool ResizePrecise{get{return resize!=null && ed.PreciseDrag(resize);}}

            internal void BeginResize(int hx,int hy,Point down)
            {
                var item=ed.Choice;Rect at;
                if(item==null || Format.IsBar(Format.S(item,"surface")) || !ed.bounds.TryGetValue(Format.S(item,"id"),out at))return;
                ed.CancelPreviewDrag();
                string id=Format.S(item,"id");
                var theme=Format.EffectiveTheme(ed.layout,item);
                var r=new LiveResize{Item=item,Id=id,Hx=hx,Hy=hy,Start=at,Down=down,Theme=theme,Model=new Json(item),
                    Reference=Format.S(item,"positionReference","work")};
                r.Area=ed.PlacementArea(r.Reference);
                r.Insets=ed.BarInsetsFor(r.Reference,r.Area,id);
                r.Siblings=Format.Each(ed.layout).Where(w=>Format.S(w,"id")!=id && !Format.IsBar(Format.S(w,"surface")) && ed.bounds.ContainsKey(Format.S(w,"id")))
                    .Select(w=>ed.bounds[Format.S(w,"id")]).ToArray();
                string type=Format.S(item,"type");
                if(type=="system" || type=="gpu")r.GpuNames=ContentResizeMetrics.GpuNames;
                r.Width=LogicalDip(at.Width);r.Height=LogicalDip(at.Height);r.X=Format.N(item,"x",0);r.Y=Format.N(item,"y",0);
                r.Ghost=new WidgetArt(r.Model,theme,false,at.Width,at.Height,DateTime.Now,Scale,r.GpuNames){Width=at.Width,Height=at.Height};
                r.Ghost.SetBarMaterial(ed.layout,"desktop");
                WidgetArt original;
                if(ed.artwork.TryGetValue(id,out original)){r.Original=original;original.Visibility=Visibility.Hidden;}
                foreach(var chrome in ed.selectionChrome)chrome.Visibility=Visibility.Hidden;
                r.GuideX=new Rectangle{Fill=AccentBrush,IsHitTestVisible=false,Visibility=Visibility.Hidden};
                r.GuideY=new Rectangle{Fill=AccentBrush,IsHitTestVisible=false,Visibility=Visibility.Hidden};
                Chrome.Children.Add(r.Ghost);Chrome.Children.Add(r.GuideX);Chrome.Children.Add(r.GuideY);
                resize=r;
                HideHandles();
                if(mode!=LiveMode.Headless)Chrome.CaptureMouse();
                UpdateResize(down,ModifierKeys.None);
            }

            void ChromeMove(object sender,MouseEventArgs e)
            {
                if(resize==null)return;
                if(e.LeftButton!=MouseButtonState.Pressed){EndResize(true);return;}
                UpdateResize(e.GetPosition(Canvas),Keyboard.Modifiers);
                e.Handled=true;
            }
            void ChromeUp(object sender,MouseButtonEventArgs e)
            {
                if(resize==null)return;
                UpdateResize(e.GetPosition(Canvas),Keyboard.Modifiers);
                CommitResize();
                e.Handled=true;
            }

            // Snaps a moving edge to the nearest candidate within 6 DIP; NaN when nothing is near.
            static double SnapEdge(ref double edge,IEnumerable<double> candidates)
            {
                double best=6+1e-9,hit=Double.NaN;
                foreach(double c in candidates){double d=Math.Abs(c-edge);if(d<best){best=d;hit=c;}}
                if(!Double.IsNaN(hit))edge=hit;
                return hit;
            }
            IEnumerable<double> EdgeCandidates(LiveResize r,bool horizontal,DragSnapSettings settings)
            {
                double lead=horizontal?r.Insets.Left:r.Insets.Top,trail=horizontal?r.Insets.Right:r.Insets.Bottom;
                double start=horizontal?r.Area.Left:r.Area.Top,end=horizontal?r.Area.Right:r.Area.Bottom;
                if(settings.Edges){yield return start;yield return end;}
                // A side with a bar measures from the bar's inner edge (BarEdgeGuides.cs).
                if(!Double.IsNaN(trail))end=start+trail;
                if(!Double.IsNaN(lead))start+=lead;
                if(settings.Edges){if(!Double.IsNaN(lead))yield return start;if(!Double.IsNaN(trail))yield return end;}
                foreach(int p in settings.Paddings){yield return start+p;yield return end-p;}
                foreach(var w in Format.Each(ed.layout)){
                    string id=Format.S(w,"id");Rect s;
                    if(id==r.Id || Format.IsBar(Format.S(w,"surface")) || !ed.bounds.TryGetValue(id,out s))continue;
                    double near=horizontal?s.Left:s.Top,far=horizontal?s.Right:s.Bottom;
                    if(settings.Edges){yield return near;yield return far;}
                    foreach(int p in settings.Paddings){yield return near-p;yield return far+p;}
                }
            }

            internal void UpdateResize(Point point,ModifierKeys modifiers)
            {
                var r=resize;if(r==null)return;
                var settings=ed.liveSnap?Format.DragSnapping(ed.layout):NoSnap;
                // Slow, deliberate movement suspends snapping and content stops (PrecisionDrag.cs).
                point=ed.TrackPrecision(r,point,false);
                bool precise=ed.PreciseDrag(r);
                bool snap=settings.Enabled && (modifiers&ModifierKeys.Alt)==0 && !precise;
                double l=r.Start.Left,t=r.Start.Top,rt=r.Start.Right,b=r.Start.Bottom;
                double dx=point.X-r.Down.X,dy=point.Y-r.Down.Y;
                if(r.Hx<0)l+=dx;else if(r.Hx>0)rt+=dx;
                if(r.Hy<0)t+=dy;else if(r.Hy>0)b+=dy;
                double guideX=Double.NaN,guideY=Double.NaN;
                if(snap){
                    if(r.Hx<0)guideX=SnapEdge(ref l,EdgeCandidates(r,true,settings));
                    else if(r.Hx>0)guideX=SnapEdge(ref rt,EdgeCandidates(r,true,settings));
                    if(r.Hy<0)guideY=SnapEdge(ref t,EdgeCandidates(r,false,settings));
                    else if(r.Hy>0)guideY=SnapEdge(ref b,EdgeCandidates(r,false,settings));
                }
                l=Math.Max(r.Area.Left,l);t=Math.Max(r.Area.Top,t);rt=Math.Min(r.Area.Right,rt);b=Math.Min(r.Area.Bottom,b);
                if(rt-l<16){if(r.Hx<0)l=rt-16;else rt=l+16;}
                if(b-t<16){if(r.Hy<0)t=b-16;else b=t+16;}
                r.ChangedWidth|=r.Hx!=0 && Math.Abs(dx)>=.5;r.ChangedHeight|=r.Hy!=0 && Math.Abs(dy)>=.5;
                int maxWidth=MaximumResizeDip(r.Hx<0?r.Start.Right-r.Area.Left:r.Area.Right-r.Start.Left,Scale,8192);
                int maxHeight=MaximumResizeDip(r.Hy<0?r.Start.Bottom-r.Area.Top:r.Area.Bottom-r.Start.Top,Scale,4320);
                int width=r.Hx==0?LogicalDip(r.Start.Width):Math.Max(16,Math.Min(maxWidth,LogicalDip(rt-l)));
                int height=r.Hy==0?LogicalDip(r.Start.Height):Math.Max(16,Math.Min(maxHeight,LogicalDip(b-t)));
                bool changedW=r.Hx!=0,changedH=r.Hy!=0;
                // The same content-aware stops as the thumbnail: whole task rows, core grids and readout rows.
                if(snap){
                    string type=Format.S(r.Item,"type");
                    if(type=="tasks")ContentResize.SnapTasks(r.Model,Scale,changedW,changedH,ref width,ref height,ContentResize.Tolerance);
                    else if(type=="cores"){
                        int count=CpuTopology.Count(Format.B(r.Item,"logicalThreads",false));
                        ContentResize.SnapCoreGrid(r.Model,r.Theme,Scale,count,changedW,changedH,ref width,ref height,maxWidth,maxHeight);
                    }else if(changedH)height=ContentResize.ReadoutHeight(r.Model,r.Theme,width,height,Scale,r.GpuNames==null?0:r.GpuNames.Length,maxHeight);
                }
                width=Math.Max(16,Math.Min(maxWidth,width));height=Math.Max(16,Math.Min(maxHeight,height));
                if(changedW)r.Model["width"]=width;
                if(changedH)r.Model["height"]=height;
                if(changedW && !changedH && Format.S(r.Item,"heightMode")=="content")
                    height=(int)DesktopCardSizing.Measure(r.Model,r.Theme,r.Area.Size,Scale,width).Height;
                // The opposite edge stays put: a left or top handle moves the position as the size changes.
                int x=r.Hx<0?Math.Max(0,LogicalDip(r.Start.Right-r.Area.Left)-width):ed.ResizeAnchor(r.Item,"x",r.Start.X-r.Area.X,width,r.Area.Width);
                int y=r.Hy<0?Math.Max(0,LogicalDip(r.Start.Bottom-r.Area.Top)-height):ed.ResizeAnchor(r.Item,"y",r.Start.Y-r.Area.Y,height,r.Area.Height);
                r.X=x;r.Y=y;r.Width=width;r.Height=height;
                var rect=ed.DesktopPreviewRect(r.Area,x,y,width,height);
                r.Ghost.Width=rect.Width;r.Ghost.Height=rect.Height;
                r.Ghost.SetLogicalSize(width,height);
                ed.AttachAt(r.Ghost,Format.Edge(ed.layout,"desktop"),Format.EdgeStyle(ed.layout,"desktop"),rect,Format.N(r.Theme,"radius",22));
                System.Windows.Controls.Canvas.SetLeft(r.Ghost,rect.X);System.Windows.Controls.Canvas.SetTop(r.Ghost,rect.Y);
                ShowResizeGuide(r.GuideX,true,guideX);
                ShowResizeGuide(r.GuideY,false,guideY);
                ClearReadouts();
                Measure(rect,r.Area,r.Insets,r.Siblings,x,y,width,height,precise,true);
            }
            void ShowResizeGuide(Rectangle line,bool vertical,double at)
            {
                if(Double.IsNaN(at)){line.Visibility=Visibility.Hidden;return;}
                double px=1/Scale,pos=Math.Min((vertical?Size.Width:Size.Height)-px,Math.Round(at*Scale)/Scale);
                line.Width=vertical?px:Size.Width;line.Height=vertical?Size.Height:px;
                System.Windows.Controls.Canvas.SetLeft(line,vertical?pos:0);System.Windows.Controls.Canvas.SetTop(line,vertical?0:pos);
                line.Opacity=SystemParameters.HighContrast?1:.8;
                line.Visibility=Visibility.Visible;
            }

            internal void CommitResize()
            {
                var r=resize;if(r==null)return;
                bool width=r.ChangedWidth,height=r.ChangedHeight;
                EndResize(false);
                if(!width && !height){RefreshChrome();return;}
                var item=r.Item;
                ed.Change(()=>{
                    item["x"]=r.X;item["y"]=r.Y;
                    if(width){item["width"]=r.Width;if(item.ContainsKey("widthMode"))item["widthMode"]="fixed";}
                    if(height){item["height"]=r.Height;if(item.ContainsKey("heightMode"))item["heightMode"]="fixed";}
                },"Resized "+Format.Label(Format.S(item,"type"))+" to "+r.Width+" × "+r.Height+".");
            }

            void EndResize(bool cancel)
            {
                var r=resize;if(r==null)return;
                resize=null;
                Chrome.Children.Remove(r.Ghost);Chrome.Children.Remove(r.GuideX);Chrome.Children.Remove(r.GuideY);
                ClearReadouts();
                if(r.Original!=null)r.Original.Visibility=Visibility.Visible;
                foreach(var chrome in ed.selectionChrome)chrome.Visibility=Visibility.Visible;
                if(Chrome.IsMouseCaptured)Chrome.ReleaseMouseCapture();
                if(cancel)RefreshChrome();
            }

            // ------------------------------------------------------------ Keyboard
            void WindowKeyDown(object sender,KeyEventArgs e)
            {
                var key=e.Key==Key.System?e.SystemKey:e.Key;
                if(resize!=null){if(key==Key.Escape){EndResize(true);e.Handled=true;}return;}
                if(ed.drag!=null || ed.marquee!=null){
                    if(key==Key.Escape){ed.CancelPreviewDrag();ClearReadouts();RefreshChrome();}
                    else if(ed.UpdateGuideModifier(e))AfterDragUpdate();
                    e.Handled=true;return;
                }
                if(WindowCommand(key,Keyboard.Modifiers,IsTypingIn(Keyboard.FocusedElement)))e.Handled=true;
            }
            // Esc from a text field or list reaches here only after the control had its say.
            void WindowKeyLate(object sender,KeyEventArgs e)
            {
                if(e.Handled || e.Key!=Key.Escape || Keyboard.Modifiers!=ModifierKeys.None)return;
                if(!IsTypingIn(Keyboard.FocusedElement))return;
                if(InspectorOpen)CloseInspector(true);else if(LibraryOpen)CloseLibrary(true);else Close(true);
                e.Handled=true;
            }

            internal bool WindowCommand(Key key,ModifierKeys modifiers,bool typing)
            {
                bool plain=modifiers==ModifierKeys.None,ctrl=modifiers==ModifierKeys.Control,ctrlShift=modifiers==(ModifierKeys.Control|ModifierKeys.Shift);
                if(key==Key.Escape && plain && !typing){
                    if(InspectorOpen)CloseInspector(true);
                    else if(LibraryOpen)CloseLibrary(true);
                    else Close(true);
                    return true;
                }
                if(key==Key.F11 && plain){Close(true);return true;}
                if(key==Key.F && ctrlShift){if(!LibraryOpen)ToggleLibrary(true);else{librarySearch.Focus();librarySearch.SelectAll();}return true;}
                if(typing)return false;
                if(key==Key.Z && ctrl){ed.Undo();return true;}
                if((key==Key.Y && ctrl) || (key==Key.Z && ctrlShift)){ed.Redo();return true;}
                if(key==Key.D && ctrl){ed.DuplicateSelection();return true;}
                if(key==Key.G && ctrl){ToggleGrid();return true;}
                if(key==Key.S && ctrl){if(ed.Save())ShowToast("Saved. Every edit is also saved as you make it.",2200);return true;}
                return false;
            }

            void CanvasKeyDown(object sender,KeyEventArgs e)
            {
                if(e.Handled)return;
                var key=e.Key==Key.System?e.SystemKey:e.Key;
                if(CanvasCommand(key,Keyboard.Modifiers)){e.Handled=true;return;}
                ed.CanvasKey(sender,e);
            }

            // Keys while the desktop has focus. Unhandled ones go to the thumbnail's canvas keys
            // (Ctrl+arrows step through widgets, Ctrl+A selects all).
            internal bool CanvasCommand(Key key,ModifierKeys modifiers)
            {
                bool plain=modifiers==ModifierKeys.None,shift=modifiers==ModifierKeys.Shift;
                if(key==Key.Tab && (plain || shift))return StepSelection(shift?-1:1);
                if((key==Key.Enter || key==Key.Return) && plain && ed.selectedIds.Count>0){OpenInspector(true);return true;}
                if(key==Key.Delete && plain && ed.selectedIds.Count>0){ed.RemoveSelection();return true;}
                int dx=key==Key.Left?-1:key==Key.Right?1:0,dy=key==Key.Up?-1:key==Key.Down?1:0;
                if((dx!=0 || dy!=0) && (plain || shift) && ed.selectedIds.Count>0){
                    int step=shift?10:1;
                    Nudge(dx*step,dy*step);
                    return true;
                }
                return false;
            }

            // Tab walks the widgets in reading order; past the last one focus moves on to the toolbar.
            bool StepSelection(int direction)
            {
                var order=ed.ReadingOrder();
                if(order.Count==0)return false;
                int current=ed.selectedIds.Count==0?-1:order.FindIndex(w=>ed.selectedIds.Contains(Format.S(w,"id")));
                int next=current<0?(direction>0?0:order.Count-1):current+direction;
                if(next<0 || next>=order.Count){ed.Choose("");return false;}
                var widget=order[next];
                ed.Choose(Format.S(widget,"id"));
                Say(ed.DescribeWidget(widget)+". "+(next+1)+" of "+order.Count+".",false);
                return true;
            }

            // Arrow keys: 1 DIP, with Shift 10 DIP, for desktop widgets; a bar widget moves one place.
            internal void Nudge(int dx,int dy)
            {
                var items=ed.SelectedWidgets;
                if(items.Length==0)return;
                if(items.Length==1 && Format.IsBar(Format.S(items[0],"surface"))){
                    int along=Format.Vertical(Format.Edge(ed.layout,Format.S(items[0],"surface")))?dy:dx;
                    if(along!=0)ed.Reorder(items[0],Math.Sign(along));
                    return;
                }
                var desk=items.Where(w=>!Format.IsBar(Format.S(w,"surface"))).ToArray();
                if(desk.Length==0)return;
                var moves=new List<Tuple<Json,int,int>>();
                foreach(var w in desk){
                    var area=ed.PlacementArea(Format.S(w,"positionReference","work"));
                    Rect at;
                    int width=ed.bounds.TryGetValue(Format.S(w,"id"),out at)?LogicalDip(at.Width):Format.N(w,"width",160);
                    int height=ed.bounds.TryGetValue(Format.S(w,"id"),out at)?LogicalDip(at.Height):Format.N(w,"height",60);
                    int x=Math.Max(0,Math.Min(Math.Max(0,LogicalDip(area.Width)-width),Format.N(w,"x",0)+dx));
                    int y=Math.Max(0,Math.Min(Math.Max(0,LogicalDip(area.Height)-height),Format.N(w,"y",0)+dy));
                    moves.Add(Tuple.Create(w,x,y));
                }
                string message=desk.Length==1?"Moved "+Format.Label(Format.S(desk[0],"type"))+" to x "+moves[0].Item2+", y "+moves[0].Item3+".":"Moved "+desk.Length+" widgets.";
                ed.Change(()=>{foreach(var m in moves){m.Item1["x"]=m.Item2;m.Item1["y"]=m.Item3;}},message,
                    "nudge:"+String.Join(",",desk.Select(w=>Format.S(w,"id"))));
                Say(message,false);
            }
        }
    }
}
