using System;
using System.Collections.Generic;
using System.Linq;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Input;
using System.Windows.Media;
using Json = System.Collections.Generic.Dictionary<string, object>;

namespace DesktopStudio
{
    internal sealed partial class Editor
    {
        // The layout stays untouched until mouse-up. Bounds remain the original hit map
        // even as peers make room, so a moving insertion slot cannot oscillate.
        sealed class PreviewDrag
        {
            internal Json Item, Desktop, Bar;
            internal string Id, Source, Surface, Group, Reference;
            internal DragSnapSettings Settings;
            internal Json Before;
            internal Json[] Peers;
            internal Rect[] Siblings;
            internal Point Down, Grip, LastPoint;
            internal Rect Original;
            internal Rect Proposed=Rect.Empty;
            internal bool Resize, Moving;
            internal bool ResizeWidth, ResizeHeight;
            internal Vector ResizeDirection;
            internal int X, Y, Width, Height;
            internal bool RailSnapX, RailSnapY;
            internal int RailPosX, RailPosY;
            internal string[] GpuNames;
            internal Json ResizeTheme;
            internal Size FreeArea,FreeSize;
            internal double Radius;
            internal Canvas Ghost;
            internal WidgetFrame Outline;
            internal Border Target, VerticalGuide, HorizontalGuide;
            internal WidgetArt DesktopArt, BarArt;
            internal TranslateTransform Translation=new TranslateTransform();
            internal TranslateTransform FrameOffset=new TranslateTransform();
            internal readonly List<string> Shifted=new List<string>();
            internal List<string> Joined=new List<string>(); // joined desktop cards that follow (WidgetJoins.cs)
        }
        PreviewDrag drag;
        static readonly string[] BarSizeKeys={"width","height","barWidthMode","barHeightMode"};

        PreviewDrag CreatePlacement(Json item)
        {
            var desktop=new Json(item);
            var bar=new Json(item);
            string source=Format.S(item,"surface");
            if(Format.IsBar(source))Format.MoveToSurface(desktop,"desktop");
            else Format.MoveToSurface(bar,"top");
            var siblings=new List<Rect>();
            var joined=Format.IsBar(source)?new List<string>():JoinedWith(Format.S(item,"id"));
            foreach(var widget in Format.Each(layout)){
                string id=Format.S(widget,"id");
                Rect r;
                if(widget==item || selectedIds.Contains(id) || joined.Contains(id) || Format.IsBar(Format.S(widget,"surface")) || !bounds.TryGetValue(id,out r))continue;
                siblings.Add(new Rect(r.X/ratio,r.Y/ratio,r.Width/ratio,r.Height/ratio));
            }
            return new PreviewDrag{Item=item,Id=Format.S(item,"id"),Source=source,Siblings=siblings.ToArray(),Joined=joined,ResizeTheme=Format.EffectiveTheme(layout,item),
                Settings=Format.DragSnapping(layout),Desktop=desktop,Bar=bar,Peers=Format.Each(layout).Where(w=>w!=item&&
                    Format.IsBar(Format.S(w,"surface"))&&bounds.ContainsKey(Format.S(w,"id"))).ToArray()};
        }

        void BeginDrag(object sender,MouseButtonEventArgs e)
        {
            var canvas=(Canvas)sender;
            canvas.Focus();
            if(!StartPreviewDrag(e.GetPosition(canvas),Keyboard.Modifiers))return;
            if(!canvas.CaptureMouse())CancelPreviewDrag();
            e.Handled=true;
        }
        bool StartPreviewDrag(Point point,ModifierKeys modifiers=ModifierKeys.None)
        {
            CancelPreviewDrag();
            var canvas=Get<Canvas>("PreviewCanvas");
            ShowPointedItem(canvas,null);
            var hit=PointedItemAt(canvas,point);
            bool modified=(modifiers&(ModifierKeys.Control|ModifierKeys.Shift))!=0;
            Rect selectedRect;
            bool handle=false;
            if(!modified && selectedIds.Count==1 && Choice!=null && HasResizeGrip(Choice) && bounds.TryGetValue(selected,out selectedRect)){
                Point center=GripCenter(Choice,selectedRect);
                handle=Math.Abs(center.X-point.X)<=5.5 && Math.Abs(center.Y-point.Y)<=5.5;
                if(handle)hit=artwork[selected];
            }
            if(hit==null||modified||(selectedIds.Count>1&&selectedIds.Contains(hit.ItemId))){
                BeginBoxSelection(point,hit==null?null:hit.ItemId,modifiers,hit==null||modified);
                return true;
            }
            Rect rect=bounds[hit.ItemId];
            if(hit.ItemId!=selected||mode!="layout")Choose(hit.ItemId);
            drag=CreatePlacement(Choice);
            drag.Down=point;
            drag.Original=rect;
            drag.Grip=new Point(point.X-rect.Left,point.Y-rect.Top);
            drag.Resize=handle;
            if(drag.Resize){
                drag.ResizeDirection=ResizeDirection(drag.Item);
                if(Format.IsBar(drag.Source)){
                    drag.Group=Format.S(drag.Item,"group");
                    drag.Before=Format.Each(layout).SkipWhile(w=>w!=drag.Item).Skip(1).FirstOrDefault(w=>
                        drag.Peers.Contains(w)&&Format.S(w,"surface")==drag.Source&&Format.S(w,"group")==drag.Group);
                }
                drag.ResizeTheme=Format.EffectiveTheme(layout,drag.Item);
                string type=Format.S(drag.Item,"type");
                if(type=="tasks")RefreshPreviewTaskCount();
                if(type=="system"||type=="gpu")drag.GpuNames=ContentResizeMetrics.GpuNames;
            }
            return true;
        }

        void DragMove(object sender,MouseEventArgs e)
        {
            if(drag==null&&marquee==null){
                var canvas=(Canvas)sender;
                ShowPointedItem(canvas,PointedItemAt(canvas,e.GetPosition(canvas)));
                return;
            }
            if(e.LeftButton!=MouseButtonState.Pressed){CancelPreviewDrag();return;}
            UpdatePreviewDrag(e.GetPosition((Canvas)sender),Keyboard.Modifiers);
        }
        bool UpdateGuideModifier(KeyEventArgs e)
        {
            var key=e.Key==Key.System?e.SystemKey:e.Key;
            if(drag==null || !drag.Moving || (key!=Key.LeftAlt && key!=Key.RightAlt && key!=Key.LeftShift && key!=Key.RightShift && key!=Key.LeftCtrl && key!=Key.RightCtrl))return false;
            if(!e.IsRepeat)UpdatePreviewDrag(drag.LastPoint,Keyboard.Modifiers);
            return true;
        }
        void UpdatePreviewDrag(Point point,ModifierKeys modifiers=ModifierKeys.None)
        {
            if(marquee!=null){UpdateBoxSelection(point);return;}
            var d=drag;
            if(d==null)return;
            d.LastPoint=point;
            if(!d.Moving){
                if(Math.Abs(point.X-d.Down.X)<SystemParameters.MinimumHorizontalDragDistance&&
                    Math.Abs(point.Y-d.Down.Y)<SystemParameters.MinimumVerticalDragDistance)return;
                d.Moving=true;
                CreateGhost(d);
            }
            // Slow, deliberate movement suspends snapping (PrecisionDrag.cs).
            point=TrackPrecision(d,point,d.Resize || !Format.IsBar(d.Source));
            var canvas=Get<Canvas>("PreviewCanvas");
            bool outsideCanvas=!d.Resize && !new Rect(0,0,canvas.Width,canvas.Height).Contains(point);
            // Outside the editor window the widget follows the pointer in a ghost of its own.
            TrackPreviewDragOutside(d,outsideCanvas);
            if(outsideCanvas){
                d.Ghost.Visibility=Visibility.Hidden;
                d.Target.Visibility=Visibility.Hidden;
                HideGuides(d);
                RestorePeers(d);
                MoveJoined(d,Rect.Empty);
                d.Surface=null;
                artwork[d.Id].Visibility=Visibility.Visible;
                foreach(var chrome in selectionChrome)chrome.Visibility=Visibility.Visible;
                return;
            }
            artwork[d.Id].Visibility=Visibility.Hidden;
            foreach(var chrome in selectionChrome)chrome.Visibility=Visibility.Hidden;
            d.Ghost.Visibility=Visibility.Visible;
            var placement=CalculatePlacement(d,point,canvas,true,modifiers);
            ShowGhost(d,placement);
            ShowPrecisionCue(d,placement);
            MoveJoined(d,placement);
            if(!d.Resize)ShowComboHint(d.Item,point,modifiers);
        }
        void CreateGhost(PreviewDrag d)
        {
            var canvas=Get<Canvas>("PreviewCanvas");
            var theme=Format.EffectiveTheme(layout,d.Item);
            d.Radius=Format.N(theme,"radius",22)*ratio;
            var accent=SystemParameters.HighContrast?SystemColors.HighlightBrush:Brush(Format.S(theme,"accent"));
            d.Ghost=new Canvas{IsHitTestVisible=false,RenderTransform=d.Translation};
            d.Outline=SelectionFrame(accent);
            d.Outline.RenderTransform=d.FrameOffset;
            d.Ghost.Children.Add(d.Outline);
            d.Target=new Border{BorderBrush=accent,CornerRadius=new CornerRadius(5),
                Opacity=.65,Visibility=Visibility.Hidden,IsHitTestVisible=false};
            d.Target.SetResourceReference(Border.BorderThicknessProperty,"ControlBorderWidth");
            d.VerticalGuide=NewDragGuide(canvas,accent);
            d.HorizontalGuide=NewDragGuide(canvas,accent);
            Panel.SetZIndex(d.Target,1);Panel.SetZIndex(d.Ghost,2);
            canvas.Children.Add(d.Target);canvas.Children.Add(d.Ghost);
        }
        void ShowGhost(PreviewDrag d,Rect rect)
        {
            bool bar=Format.IsBar(d.Surface);
            var art=bar?d.BarArt:d.DesktopArt;
            if(art==null){
                var theme=Format.EffectiveTheme(layout,d.Item);
                art=new WidgetArt(bar?d.Bar:d.Desktop,theme,bar,d.Width,d.Height,DateTime.Now,displaySizes[MonitorIndex].Item4,d.GpuNames);
                if(bar)d.BarArt=art;else d.DesktopArt=art;
                d.Ghost.Children.Insert(0,art);
            }
            var other=bar?d.DesktopArt:d.BarArt;
            if(other!=null)other.Visibility=Visibility.Hidden;
            string edge=Format.Edge(layout,d.Surface),style=Format.EdgeStyle(layout,d.Surface);
            art.SetBarMaterial(layout,d.Surface);
            AttachAt(art,edge,style,rect,(int)Math.Round(d.Radius/ratio));
            d.Outline.SetAttachment(edge,TileStyle(d.Surface),ratio,d.Radius/ratio,art.Ends,art.ExtendCorner);
            art.Visibility=Visibility.Visible;
            art.SetLogicalSize(bar?rect.Width/ratio:d.Width,bar?rect.Height/ratio:d.Height);
            double outset=art.Ends==CornerEnds.None?SelectionOutset:0;
            if(art.Width!=rect.Width||art.Height!=rect.Height||d.Outline.Width!=rect.Width+2*outset){
                art.Width=rect.Width;art.Height=rect.Height;
                d.Outline.Width=rect.Width+2*outset;d.Outline.Height=rect.Height+2*outset;
            }
            double radius=Math.Min(d.Radius,Math.Min(rect.Width,rect.Height)/2);
            if(d.Outline.CornerRadius.TopLeft!=Math.Max(2,radius+SelectionOutset))
                d.Outline.CornerRadius=new CornerRadius(Math.Max(2,radius+SelectionOutset));
            // The widget follows fractional pointer coordinates. Keep its outline's origin on a device pixel.
            var dpi=VisualTreeHelper.GetDpi(d.Ghost);
            d.FrameOffset.X=Math.Round((rect.X-outset)*dpi.DpiScaleX)/dpi.DpiScaleX-rect.X;
            d.FrameOffset.Y=Math.Round((rect.Y-outset)*dpi.DpiScaleY)/dpi.DpiScaleY-rect.Y;
            d.Translation.X=rect.X;d.Translation.Y=rect.Y;
            d.Proposed=rect;
        }

        Rect CalculatePlacement(PreviewDrag d,Point point,Canvas canvas,bool preview,ModifierKeys modifiers=ModifierKeys.None)
        {
            if(d.Resize&&Format.IsBar(d.Source))return ResizeBarItem(d,point,canvas,modifiers);
            double band=Math.Max(17,48*ratio);
            string dockEdge=Format.Edge(layout,"dock");
            var barArea=BarCanvasArea(dockEdge,Format.EdgeStyle(layout,"dock"));
            var topArea=BarCanvasArea("top",Format.EdgeStyle(layout,"top"));
            bool side=Format.Vertical(dockEdge);
            double clearance=side?Math.Min(barArea.Height,SideClearance(d.Peers.Concat(new[]{d.Item}))*ratio):0;
            string onBacking=barFaces.Where(pair=>pair.Value.Contains(point)).Select(pair=>pair.Key).FirstOrDefault();
            bool overDock=side?point.Y>=barArea.Top+clearance&&(dockEdge=="left"?point.X<barArea.Left+band:point.X>barArea.Right-band):point.Y>barArea.Bottom-band;
            // A broad sidebar tile remains a drop target across its full face.
            bool stayFree=d.Resize || (!Format.IsBar(d.Source)&&(modifiers&ModifierKeys.Shift)!=0);
            var hovered=stayFree?null:d.Peers.FirstOrDefault(peer=>{
                string id=Format.S(peer,"id");return ContainsPreviewItem(artwork[id],bounds[id],point);
            });
            string surface=stayFree?Format.S(d.Desktop,"surface"):hovered!=null?Format.S(hovered,"surface"):
                !d.Resize&&onBacking!=null?onBacking:!d.Resize&&point.Y<topArea.Top+band?"top":!d.Resize&&overDock?"dock":Format.S(d.Desktop,"surface");
            bool bar=Format.IsBar(surface),vertical=side&&surface=="dock";
            if(surface=="top")barArea=topArea;
            double axisStart=vertical?barArea.Top+clearance:barArea.Left;
            double axisLength=vertical?barArea.Height-clearance:barArea.Width;
            double position=vertical?point.Y:point.X;
            double third=axisLength/3;
            string group=hovered!=null?Format.S(hovered,"group"):
                bar?(position<axisStart+third?"left":position>axisStart+2*third?"right":"center"):null;
            Json before=null;
            if(bar){
                foreach(var peer in d.Peers){
                    if(Format.S(peer,"surface")!=surface||Format.S(peer,"group")!=group)continue;
                    Rect rect=bounds[Format.S(peer,"id")];
                    double midpoint=vertical?rect.Y+rect.Height/2:rect.X+rect.Width/2;
                    if(position<midpoint){before=peer;break;}
                }
            }
            bool changed=surface!=d.Surface||group!=d.Group||before!=d.Before;
            d.Surface=surface;d.Group=group;d.Before=before;
            var model=bar?d.Bar:d.Desktop;
            d.Width=Format.N(model,"width",160);d.Height=Format.N(model,"height",32);
            if(!bar){
                d.Reference=d.Settings.Enabled&&!d.Resize?d.Settings.Reference:Format.S(d.Desktop,"positionReference","work");
                var size=PlacementArea(d.Reference).Size;
                if(size!=d.FreeArea){
                    d.FreeArea=size;
                    d.FreeSize=DesktopCardSizing.Measure(d.Desktop,d.ResizeTheme,size,displaySizes[MonitorIndex].Item4);
                }
                d.Width=(int)d.FreeSize.Width;d.Height=(int)d.FreeSize.Height;
            }
            if(d.Resize){
                double scale=displaySizes[MonitorIndex].Item4;
                Rect work=PlacementArea(Format.S(d.Item,"positionReference","work"));
                int maxWidth=MaximumResizeDip(work.Right-d.Original.Left/ratio,scale,8192);
                int maxHeight=MaximumResizeDip(work.Bottom-d.Original.Top/ratio,scale,4320);
                bool resizeWidth=point.X!=d.Down.X,resizeHeight=point.Y!=d.Down.Y;
                d.ResizeWidth=resizeWidth;d.ResizeHeight=resizeHeight;
                if(resizeWidth)d.Width=Math.Max(16,Math.Min(maxWidth,LogicalDip((d.Original.Width+point.X-d.Down.X)/ratio)));
                if(resizeHeight)d.Height=Math.Max(16,Math.Min(maxHeight,LogicalDip((d.Original.Height+point.Y-d.Down.Y)/ratio)));
                if(d.Settings.Enabled&&(modifiers&ModifierKeys.Alt)==0&&!PreciseDrag(d)){
                    if(Format.S(d.Item,"type")=="tasks"){
                        int rawWidth=d.Width,rawHeight=d.Height;
                        ContentResize.SnapTasks(d.Item,scale,resizeWidth,resizeHeight,ref d.Width,ref d.Height,ContentResize.Tolerance);
                        if(resizeWidth&&d.Width>maxWidth)d.Width=rawWidth;
                        if(resizeHeight&&d.Height>maxHeight)d.Height=rawHeight;
                    }else if(Format.S(d.Item,"type")=="cores"){
                        int count=CpuTopology.Count(Format.B(d.Item,"logicalThreads",false));
                        ContentResize.SnapCoreGrid(d.Item,d.ResizeTheme,scale,count,resizeWidth,resizeHeight,ref d.Width,ref d.Height,maxWidth,maxHeight);
                    }else if(resizeHeight)
                        d.Height=ContentResize.ReadoutHeight(d.Item,d.ResizeTheme,d.Width,d.Height,scale,d.GpuNames==null?0:d.GpuNames.Length,maxHeight);
                }
                if(resizeWidth && !resizeHeight && Format.S(d.Item,"heightMode")=="content")
                    d.Height=(int)DesktopCardSizing.Measure(model,d.ResizeTheme,work.Size,scale,d.Width).Height;
            }
            if(preview&&changed){
                RestorePeers(d);
                if(Format.IsBar(d.Source)&&surface!=d.Source)ArrangeDragBar(d,d.Source,false,canvas);
                if(side && surface!="dock" && d.Source!="dock" && (d.Source=="top" || surface=="top"))
                    ArrangeDragBar(d,"dock",false,canvas);
            }
            if(bar){
                if(preview)HideGuides(d);
                if(preview&&changed){
                    Rect rect=ArrangeDragBar(d,surface,true,canvas);
                    double start=axisStart+(group=="left"?0:group=="right"?2*third:third);
                    d.Target.Width=vertical?Math.Min(band,barArea.Width):third;
                    d.Target.Height=vertical?third:Math.Min(band,barArea.Height);
                    Canvas.SetLeft(d.Target,vertical?(dockEdge=="left"?barArea.Left:barArea.Right-d.Target.Width):start);
                    Canvas.SetTop(d.Target,vertical?start:surface=="top"?barArea.Top:barArea.Bottom-d.Target.Height);
                    BarFace shared;
                    if(barFaces.TryGetValue(surface,out shared) && shared.Art.Visibility==Visibility.Visible){
                        if(vertical){Canvas.SetLeft(d.Target,Canvas.GetLeft(shared.Art));d.Target.Width=shared.Art.Width;}
                        else{Canvas.SetTop(d.Target,Canvas.GetTop(shared.Art));d.Target.Height=shared.Art.Height;}
                    }
                    d.Target.Visibility=Visibility.Visible;
                    return rect;
                }
                return preview?d.Proposed:Rect.Empty;
            }
            if(preview)d.Target.Visibility=Visibility.Hidden;
            d.Reference=d.Settings.Enabled&&!d.Resize?d.Settings.Reference:Format.S(d.Desktop,"positionReference","work");
            Rect area=PlacementArea(d.Reference);
            var sample=DesktopPreviewRect(area,0,0,d.Width,d.Height);
            // Retain the exact grab point within a surface. On undocking keep its
            // relative position within the expanded desktop face.
            double dx=d.Grip.X,dy=d.Grip.Y;
            if(!d.Resize && !d.Original.IsEmpty && d.Original.Width>0 && d.Original.Height>0){
                dx=dx*sample.Width/d.Original.Width;dy=dy*sample.Height/d.Original.Height;
            }
            double x=d.Resize?ResizeAnchor(d.Item,"x",d.Original.X/ratio-area.X,d.Width,area.Width):(point.X-dx)/ratio-area.X;
            double y=d.Resize?ResizeAnchor(d.Item,"y",d.Original.Y/ratio-area.Y,d.Height,area.Height):(point.Y-dy)/ratio-area.Y;
            bool altBypass=d.Resize || (modifiers&ModifierKeys.Alt)!=0;
            // Rail lock: while riding a vertical guide along Y (or a horizontal guide along X) into a
            // corner, never drop the snapped rail and never suppress corner snapping on the moving axis.
            bool ridingRailX=!altBypass && d.RailSnapX && Math.Abs(x-d.RailPosX)<=6+1e-9 && precision.SpeedY>=precision.SpeedX;
            bool ridingRailY=!altBypass && d.RailSnapY && Math.Abs(y-d.RailPosY)<=6+1e-9 && precision.SpeedX>=precision.SpeedY;
            if(ridingRailX){ClearPreciseAxis(d,true);if(!d.RailSnapY)ClearPreciseAxis(d,false);}
            if(ridingRailY){ClearPreciseAxis(d,false);if(!d.RailSnapX)ClearPreciseAxis(d,true);}
            bool railLockX=ridingRailX,railLockY=ridingRailY;
            bool bypassX=altBypass || (!railLockX && PreciseAxis(d,true));
            bool bypassY=altBypass || (!railLockY && !(ridingRailX && !d.RailSnapY) && PreciseAxis(d,false));
            if(ridingRailY && !d.RailSnapX)bypassX=altBypass;
            // Neighbours beside or above/below where the card is held take priority (DragGuides.cs);
            // a side with a bar measures from the bar's inner edge (BarEdgeGuides.cs).
            var insets=BarInsetsFor(d.Reference,area,d.Id);
            var snapX=FindAxisSnap(x,area.Width,d.Width,d.Settings,bypassX,d.Siblings,true,area.Left,y+area.Top,d.Height,insets.Left,insets.Right);
            var snapY=FindAxisSnap(y,area.Height,d.Height,d.Settings,bypassY,d.Siblings,false,area.Top,x+area.Left,d.Width,insets.Top,insets.Bottom);
            bool snappedX=!Double.IsNaN(snapX.Guide),snappedY=!Double.IsNaN(snapY.Guide);
            if(snappedX && !d.RailSnapX)ClearPreciseAxis(d,true);
            if(snappedY && !d.RailSnapY)ClearPreciseAxis(d,false);
            d.RailSnapX=snappedX;if(snappedX)d.RailPosX=snapX.Position;
            d.RailSnapY=snappedY;if(snappedY)d.RailPosY=snapY.Position;
            d.X=snapX.Position;d.Y=snapY.Position;
            if(preview){
                PositionGuide(d.VerticalGuide,true,snapX.Guide,area);
                PositionGuide(d.HorizontalGuide,false,snapY.Guide,area);
            }
            return DesktopPreviewRect(area,d.X,d.Y,d.Width,d.Height);
        }

        int ResizeAnchor(Json item,string key,double origin,int length,double span)
        {
            int saved=Format.N(item,key,0);
            double scale=displaySizes[MonitorIndex].Item4;
            return PlacedPixels(saved,length,span,scale)==LogicalDip(origin*scale)?saved:LogicalDip(origin);
        }
        static int MaximumResizeDip(double room,double scale,int limit)
        {
            int pixels=LogicalDip(room*scale);
            int maximum=Math.Min(limit,LogicalDip(pixels/scale));
            if(LogicalDip(maximum*scale)>pixels)maximum--;
            return Math.Max(16,maximum);
        }
        static void CopySetting(Json target,Json source,string key)
        {
            object value;
            if(source.TryGetValue(key,out value))target[key]=value;else target.Remove(key);
        }

        Rect ResizeBarItem(PreviewDrag d,Point point,Canvas canvas,ModifierKeys modifiers)
        {
            string edge=Format.Edge(layout,d.Source);
            bool side=Format.Vertical(edge);
            int dx=(int)Math.Round((point.X-d.Down.X)*d.ResizeDirection.X/ratio);
            int dy=(int)Math.Round((point.Y-d.Down.Y)*d.ResizeDirection.Y/ratio);
            int previousWidth=d.Width,previousHeight=d.Height;
            bool movedX=dx!=0,movedY=dy!=0,sameAxes=d.Surface!=null&&d.ResizeWidth==movedX&&d.ResizeHeight==movedY;
            d.ResizeWidth=movedX;d.ResizeHeight=movedY;d.Surface=d.Source;
            d.Width=Math.Max(side?32:16,Math.Min(side?216:8192,LogicalDip(d.Original.Width/ratio)+dx));
            d.Height=Math.Max(20,Math.Min(120,LogicalDip(d.Original.Height/ratio)+dy));
            foreach(string key in BarSizeKeys)CopySetting(d.Bar,d.Item,key);
            if(d.ResizeWidth)d.Bar["barWidthMode"]="fixed";
            if(d.ResizeHeight)d.Bar["barHeightMode"]="fixed";
            if(d.Settings.Enabled&&(modifiers&ModifierKeys.Alt)==0&&!PreciseDrag(d)){
                double scale=displaySizes[MonitorIndex].Item4;
                bool melt=TileStyle(d.Source)=="melt";
                if(Format.S(d.Item,"type")=="tasks"){
                    int rawWidth=d.Width,rawHeight=d.Height;
                    ContentResize.SnapTasks(d.Bar,scale,d.ResizeWidth,d.ResizeHeight,ref d.Width,ref d.Height,ContentResize.Tolerance,
                        edge,melt,Format.N(d.ResizeTheme,"radius",22));
                    if(d.ResizeWidth&&d.Width>(side?216:8192))d.Width=rawWidth;
                    if(d.ResizeHeight&&d.Height>120)d.Height=rawHeight;
                }
                else if(Format.S(d.Item,"type")=="cores"){
                    int count=CpuTopology.Count(Format.B(d.Item,"logicalThreads",false));
                    ContentResize.SnapCoreGrid(d.Bar,d.ResizeTheme,scale,count,d.ResizeWidth,d.ResizeHeight,ref d.Width,ref d.Height,side?216:8192,120,edge,melt);
                }
                else if(d.ResizeHeight)d.Height=ContentResize.ReadoutHeight(d.Bar,d.ResizeTheme,d.Width,d.Height,scale,
                    d.GpuNames==null?0:d.GpuNames.Length,120,edge,melt);
            }
            if(d.ResizeWidth)d.Bar["width"]=Math.Max(side?32:16,Math.Min(side?216:8192,d.Width));
            if(d.ResizeHeight)d.Bar["height"]=Math.Max(20,Math.Min(120,d.Height));
            if(sameAxes && !d.Proposed.IsEmpty && d.Width==previousWidth && d.Height==previousHeight)return d.Proposed;
            RestorePeers(d);
            d.Target.Visibility=Visibility.Hidden;HideGuides(d);
            return ArrangeDragBar(d,d.Source,true,canvas);
        }

        Rect ArrangeDragBar(PreviewDrag d,string surface,bool includeDragged,Canvas canvas)
        {
            var items=d.Peers.Where(w=>Format.S(w,"surface")==surface).ToList();
            if(includeDragged){
                d.Bar["group"]=d.Group;
                items.Insert(d.Before==null?items.Count:items.IndexOf(d.Before),d.Bar);
            }
            Rect placement=Rect.Empty;
            var tops=d.Peers.Where(w=>Format.S(w,"surface")=="top").ToList();
            if(d.Surface=="top"){var extra=new Json(d.Bar);extra["surface"]="top";tops.Add(extra);}
            double clearance=SideClearance(tops);
            string edge=Format.Edge(layout,surface),style=Format.EdgeStyle(layout,surface);
            var area=BarCanvasArea(edge,style);
            var slots=BarPlacements(items.ToArray(),edge,area.Width,area.Height,ratio,style,clearance).ToArray();
            if(Format.OneBar(layout,surface))PositionBacking(surface,OffsetRect(BackingBounds(slots,edge,style,area.Width,area.Height,ratio,clearance),area.X,area.Y));
            foreach(var slot in slots){
                var placed=OffsetRect(slot.Value,area.X,area.Y);
                if(slot.Key==d.Bar){
                    placement=placed;
                }else{
                    string id=Format.S(slot.Key,"id");
                    Rect original=bounds[id];
                    if(original!=placed){
                        var art=artwork[id];
                        AttachAt(art,edge,style,placed,Format.N(Format.EffectiveTheme(layout,slot.Key),"radius",22));
                        art.Width=placed.Width;art.Height=placed.Height;
                        art.SetLogicalSize(art.Width/ratio,art.Height/ratio);
                        art.RenderTransform=new TranslateTransform(placed.X-original.X,placed.Y-original.Y);
                        d.Shifted.Add(id);
                    }
                }
            }
            return placement;
        }
        void RestorePeers(PreviewDrag d)
        {
            foreach(var face in barFaces)PositionBacking(face.Key,face.Value.Bounds);
            foreach(string id in d.Shifted){
                var art=artwork[id];
                var item=d.Peers.First(w=>Format.S(w,"id")==id);
                string s=Format.S(item,"surface");
                AttachAt(art,Format.Edge(layout,s),Format.EdgeStyle(layout,s),bounds[id],Format.N(Format.EffectiveTheme(layout,item),"radius",22));
                art.ClearValue(UIElement.RenderTransformProperty);
                art.Width=bounds[id].Width;art.Height=bounds[id].Height;
                art.SetLogicalSize(art.Width/ratio,art.Height/ratio);
            }
            d.Shifted.Clear();
        }

        void EndDrag(object sender,MouseButtonEventArgs e)
        {
            if(drag==null&&marquee==null)return;
            FinishPreviewDrag(e.GetPosition((Canvas)sender),Keyboard.Modifiers);e.Handled=true;
        }
        void FinishPreviewDrag(Point point,ModifierKeys modifiers=ModifierKeys.None)
        {
            if(marquee!=null){FinishBoxSelection(point);return;}
            var canvas=Get<Canvas>("PreviewCanvas");
            var d=drag;
            if(d==null)return;
            if(!new Rect(0,0,canvas.Width,canvas.Height).Contains(point) && DropPreviewDragOnDesktop(d))return;
            // Ctrl-dropping a bar widget onto another one combines them into one widget.
            if(d.Moving && !d.Resize && (modifiers&ModifierKeys.Control)!=0){
                // The target is the widget the hint named, taken before peers slide back.
                var item=d.Item;
                var target=ComboTargetAt(item,point);
                CancelPreviewDrag();
                CombineOnDrop(item,target);
                return;
            }
            if(comboHint){comboHint=false;Note("");}
            // A rapid gesture can deliver mouse-up before the last coalesced move.
            if(d.Resize || new Rect(0,0,canvas.Width,canvas.Height).Contains(point)){
                UpdatePreviewDrag(point,modifiers);
                if(d.Moving){
                    CancelPreviewDrag();
                    Change(()=>CommitPlacement(d),d.Resize?"Resized widget.":"Moved widget.");
                    return;
                }
            }
            CancelPreviewDrag();
        }
        void CancelPreviewDrag()
        {
            CancelBoxSelection();
            if(outside!=null && outside.FromPreview)EndOutsideDrag();
            var d=drag;
            if(d==null)return;
            drag=null;
            var canvas=Get<Canvas>("PreviewCanvas");
            if(d.Ghost!=null){
                RestorePeers(d);
                MoveJoined(d,Rect.Empty);
                canvas.Children.Remove(d.Ghost);canvas.Children.Remove(d.Target);
                canvas.Children.Remove(d.VerticalGuide);canvas.Children.Remove(d.HorizontalGuide);
                artwork[d.Id].Visibility=Visibility.Visible;
                foreach(var chrome in selectionChrome)chrome.Visibility=Visibility.Visible;
            }
            if(canvas.IsMouseCaptured)canvas.ReleaseMouseCapture();
            FinishInventoryPaint();
        }
        void CommitPlacement(PreviewDrag d)
        {
            var item=d.Item;
            if(d.Surface!=d.Source)Format.MoveToSurface(item,d.Surface);
            if(Format.IsBar(d.Surface)){
                if(d.Resize){
                    foreach(string key in BarSizeKeys)CopySetting(item,d.Bar,key);
                    return;
                }
                item["group"]=d.Group;
                var list=Format.Widgets(layout);
                var next=Format.Each(layout).SkipWhile(w=>w!=item).Skip(1)
                    .FirstOrDefault(w=>d.Peers.Contains(w)&&Format.S(w,"surface")==d.Surface&&Format.S(w,"group")==d.Group);
                if(next!=d.Before){
                    list.Remove(item);
                    if(d.Before==null)list.Add(item);else list.Insert(list.IndexOf(d.Before),item);
                }
            }else{
                if(!d.Resize && d.Surface==d.Source)CommitJoined(d);
                item["x"]=d.X;item["y"]=d.Y;
                if(Format.S(item,"positionReference","work")!=d.Reference){
                    if(d.Reference=="screen")item["positionReference"]="screen";else item.Remove("positionReference");
                }
                if(d.Resize){
                    if(d.ResizeWidth){item["width"]=d.Width;if(item.ContainsKey("widthMode"))item["widthMode"]="fixed";}
                    if(d.ResizeHeight){item["height"]=d.Height;if(item.ContainsKey("heightMode"))item["heightMode"]="fixed";}
                }
            }
        }
        void PlaceNewWidget(Json item,Point point)
        {
            var d=CreatePlacement(item);
            CalculatePlacement(d,point,Get<Canvas>("PreviewCanvas"),false);
            CommitPlacement(d);
        }
    }
}
