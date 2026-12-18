using System;
using System.IO;
using System.Linq;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Input;

namespace DesktopStudio
{
    internal sealed partial class Editor
    {
        internal void TestPreviewDrag()
        {
            TestPreviewHitContours();
            TestSharedHover();
            TestBarSpacing();
            TestMeltCorners();
            TestContinuousDock();
            var canvas=Get<Canvas>("PreviewCanvas");
            var destination=new Point(canvas.Width*.58,canvas.Height*.55);
            AddAt("cpu",destination);
            string id=selected;
            string saved=File.ReadAllText(path);
            int historyBefore=history.Count;
            Rect original=bounds[id];
            var start=new Point(original.X+original.Width*.27,original.Y+original.Height*.41);
            TestDragGuides(id,start,saved,historyBefore);
            var point=start+new Vector(canvas.Width*.09,canvas.Height*.07);
            AssertDrag(StartPreviewDrag(start)&&drag.Id==id,"hit selected widget");
            var originals=canvas.Children.Cast<UIElement>().ToArray();
            var detail=Get<Viewbox>("DetailHost").Child;
            var wallpaper=canvas.Background;
            var art=artwork[id];
            UpdatePreviewDrag(point);
            var ghost=drag.DesktopArt;
            for(int i=1;i<=8;i++)UpdatePreviewDrag(new Point(point.X+i,point.Y));
            UpdatePreviewDrag(point);
            AssertDrag(drag.Moving&&ghost!=null&&ghost==drag.DesktopArt&&art==artwork[id]&&
                canvas.Background==wallpaper&&Get<Viewbox>("DetailHost").Child==detail&&
                originals.All(e=>canvas.Children.Contains(e)),"retained canvas and widget artwork");
            AssertDrag(Math.Abs(drag.Translation.X-(point.X-drag.Grip.X))<=ratio*6.01+.01&&
                Math.Abs(drag.Translation.Y-(point.Y-drag.Grip.Y))<=ratio*6.01+.01,"pointer offset during a snapped drag");
            AssertDrag(history.Count==historyBefore&&File.ReadAllText(path)==saved,"no writes while moving");
            var predicted=new Point(drag.Translation.X,drag.Translation.Y);
            FinishPreviewDrag(point);
            AssertDrag(drag==null&&history.Count==historyBefore+1&&bounds[id].Location==predicted,"single undoable move matches preview");
            Undo();
            AssertDrag(File.ReadAllText(path)==saved,"undo restores persisted coordinates");

            StartPreviewDrag(start);
            UpdatePreviewDrag(point);
            canvas.RaiseEvent(new MouseEventArgs(Mouse.PrimaryDevice,Environment.TickCount){RoutedEvent=Mouse.LostMouseCaptureEvent});
            AssertDrag(drag==null&&artwork[id].Visibility==Visibility.Visible&&bounds[id]==original&&
                history.Count==historyBefore&&File.ReadAllText(path)==saved,"lost capture restores visuals and profile");
            StartPreviewDrag(start);
            UpdatePreviewDrag(point);
            FinishPreviewDrag(new Point(-1,point.Y));
            AssertDrag(history.Count==historyBefore&&File.ReadAllText(path)==saved,"outside release cancels");
            StartPreviewDrag(start);
            FinishPreviewDrag(start);
            AssertDrag(history.Count==historyBefore&&File.ReadAllText(path)==saved,"click selects without editing");

            StartPreviewDrag(start);
            var peer=Format.Each(layout).First(w=>Format.S(w,"surface")=="dock"&&Format.S(w,"group")=="right");
            string peerId=Format.S(peer,"id");
            Rect peerBounds=bounds[peerId];
            var dockPoint=new Point(peerBounds.X+peerBounds.Width*.24,canvas.Height-4);
            UpdatePreviewDrag(dockPoint);
            var barGhost=drag.BarArt;
            AssertDrag(drag.Surface=="dock"&&drag.Group=="right"&&drag.Before==peer&&
                drag.Target.Visibility==Visibility.Visible&&barGhost!=null,"docking target and insertion slot");
            UpdatePreviewDrag(new Point(dockPoint.X+1,dockPoint.Y));
            AssertDrag(barGhost==drag.BarArt,"reuse dock ghost within a slot");
            Rect dockPreview=new Rect(drag.Translation.X,drag.Translation.Y,barGhost.Width,barGhost.Height);
            FinishPreviewDrag(dockPoint);
            AssertDrag(bounds[id]==dockPreview&&Format.Widgets(layout).IndexOf(Choice)<Format.Widgets(layout).IndexOf(peer),
                "committed docking face and insertion order");
            var dockGrip=new Point(dockPreview.X+dockPreview.Width*.7,dockPreview.Y+dockPreview.Height*.3);
            StartPreviewDrag(dockGrip);
            UpdatePreviewDrag(destination);
            AssertDrag(drag.DesktopArt!=null && Math.Abs(drag.DesktopArt.Width-original.Width)<ratio &&
                Math.Abs(drag.Translation.X+drag.DesktopArt.Width*.7-destination.X)<=ratio*6.01+.01,
                "undock restores desktop face and relative grip ("+(drag.DesktopArt==null?"no desktop art":"width "+drag.DesktopArt.Width+" vs "+original.Width+", grip "+(drag.Translation.X+drag.DesktopArt.Width*.7)+" vs "+destination.X)+", ratio "+ratio+", dock face "+dockPreview+")");
            CancelPreviewDrag();
            Undo();

            var corner=new Point(original.Right-2,original.Bottom-2);
            StartPreviewDrag(corner);
            UpdatePreviewDrag(corner+new Vector(10,8));
            AssertDrag(drag.Resize&&drag.DesktopArt.Width>original.Width,"live resize");
            Rect resized=new Rect(drag.Translation.X,drag.Translation.Y,drag.DesktopArt.Width,drag.DesktopArt.Height);
            FinishPreviewDrag(corner+new Vector(10,8));
            AssertDrag(bounds[id]==resized&&history.Count==historyBefore+1,"resize matches saved bounds");
            Undo();
            Undo(); // Remove the isolated test widget.
            TestScreenEdges();
            TestDynamicSize();
            TestFreeCardSizing(destination);
            TestContentResizeGesture(destination);
        }
        void TestFreeCardSizing(Point destination)
        {
            var old=Format.Widget("note","desktop","left",178,71);
            old["barWidthMode"]="content";old["barHeightMode"]="content";
            var theme=Format.Skin("Midnight");var work=new Size(1000,800);
            AssertDrag(DesktopCardSizing.Measure(old,theme,work,1)==new Size(178,71),"bar sizing in a legacy free widget preserves its fixed dimensions");
            old["widthMode"]="percent";old["widthPercent"]=25;old["heightMode"]="content";
            var one=DesktopCardSizing.Measure(old,theme,work,1);
            old["noteText"]=new String('M',300);
            var many=DesktopCardSizing.Measure(old,theme,work,1);
            AssertDrag(one.Width==250 && many.Width==250 && many.Height>one.Height,"wrapped note grows at a percentage of its desktop ("+one+" to "+many+")");
            int count=Format.Each(layout).Count(),undoCount=history.Count;
            AddAt("cpu",destination);
            AssertDrag(Format.Each(layout).Count()==count+1 && history.Count==undoCount+1 &&
                Format.S(Choice,"heightMode")=="content" && Format.S(Choice,"widthMode")=="content","sidebar drop adds exactly one fit-content widget");
            var rect=bounds[selected];var grip=GripCenter(Choice,rect);
            AssertDrag(StartPreviewDrag(grip) && drag.Resize,"new desktop widget resize grip");
            var release=grip+new Vector(Math.Max(12,16*ratio),0);
            UpdatePreviewDrag(release,ModifierKeys.Alt);FinishPreviewDrag(release,ModifierKeys.Alt);
            AssertDrag(Format.S(Choice,"widthMode")=="fixed" && Format.S(Choice,"heightMode")=="content","resize pins only the dragged axis");
            Undo();Undo();
        }
        void TestContentResizeGesture(Point destination)
        {
            AddAt("system",destination);
            string id=selected;
            Change(()=>{Choice["widthMode"]="fixed";Choice["heightMode"]="fixed";Choice["width"]=200;Choice["height"]=154;},"Prepare resize test.");
            string saved=File.ReadAllText(path);
            int before=history.Count;
            var box=bounds[id];
            var grip=new Point(box.Right-2,box.Bottom-2);
            // A 200-DIP System card has two 12-DIP insets and 78 DIP of CPU/memory content.
            var near=grip+new Vector(0,(105-154)*ratio);
            AssertDrag(StartPreviewDrag(grip)&&drag.Resize,"hit System resize grip");
            UpdatePreviewDrag(near);
            AssertDrag(drag.Width==200&&drag.Height==102,"System resize snaps to the complete summary");
            UpdatePreviewDrag(near,ModifierKeys.Alt);
            AssertDrag(drag.Height==105,"Alt releases content stop at the same pointer");
            UpdatePreviewDrag(near);
            var proposed=drag.Proposed;
            AssertDrag(history.Count==before&&File.ReadAllText(path)==saved,"content resize is transient");
            FinishPreviewDrag(near);
            AssertDrag(bounds[id]==proposed&&Format.N(Choice,"height",0)==102&&history.Count==before+1,
                "content stop matches committed size and one undo step");
            Undo();AssertDrag(File.ReadAllText(path)==saved,"undo restores unsnapped profile");
            AssertDrag(StartPreviewDrag(grip)&&drag.Resize,"start edge-limited resize");
            var area=PlacementArea(Format.S(Choice,"positionReference","work"));
            var full=CalculatePlacement(drag,new Point(100000,100000),Get<Canvas>("PreviewCanvas"),false);
            double scale=displaySizes[MonitorIndex].Item4;
            AssertDrag(drag.Width==MaximumResizeDip(area.Right-box.X/ratio,scale,8192)&&
                drag.Height==MaximumResizeDip(area.Bottom-box.Y/ratio,scale,4320)&&
                Math.Abs(full.Left-box.Left)<.001&&Math.Abs(full.Top-box.Top)<.001&&
                full.Right<=area.Right*ratio+.001&&full.Bottom<=area.Bottom*ratio+.001,
                "oversized resize stops at the usable edge with its origin pinned");
            var outside=new Point(100000,100000);
            UpdatePreviewDrag(outside);
            AssertDrag(drag.Proposed==full && drag.Ghost.Visibility==Visibility.Visible,"edge-clamped preview stays visible outside canvas");
            FinishPreviewDrag(outside);
            AssertDrag(bounds[id]==full,"releasing an edge-clamped resize saves its visible size");
            Undo();
            Undo();Undo();
            var task=Format.Each(layout).First(w=>Format.S(w,"type")=="tasks");
            Choose(Format.S(task,"id"));
            Change(()=>{Choice["barWidthMode"]="content";Choice["barHeightMode"]="content";},"Prepare task strip resize.");
            saved=File.ReadAllText(path);
            before=history.Count;
            box=bounds[selected];grip=GripCenter(Choice,box);
            AssertDrag(StartPreviewDrag(grip)&&drag.Resize,"task strip grip on the inward-facing edge");
            int desired=191;
            var pointer=grip+new Vector((desired-LogicalDip(box.Width/ratio))*ratio*drag.ResizeDirection.X,0);
            UpdatePreviewDrag(pointer);
            AssertDrag(drag.Width==192&&Format.S(drag.Bar,"barHeightMode")=="content","task strip snaps width while keeping automatic height");
            proposed=drag.Proposed;
            FinishPreviewDrag(pointer);
            AssertDrag(Format.S(Choice,"barWidthMode")=="fixed"&&Format.S(Choice,"barHeightMode")=="content"
                &&Format.N(Choice,"width",0)==192&&bounds[selected]==proposed&&history.Count==before+1,
                "task strip reflows to its saved preview in a single edit");
            Undo();AssertDrag(File.ReadAllText(path)==saved,"undo restores content-sized task strip");
            Undo();
            var gpu=Format.Widget("gpu","dock","center",200,64);
            Change(()=>{
                Format.Widgets(layout).Clear();Format.Widgets(layout).Add(gpu);
                layout["dockEdge"]="left";layout["dockEdgeStyle"]="melt";layout["dockBackdrop"]="islands";
                gpu["barWidthMode"]="fixed";gpu["barHeightMode"]="fixed";
            },"Prepare Melt adapter resize.");
            Choose(Format.S(gpu,"id"));
            box=bounds[selected];grip=GripCenter(Choice,box);
            AssertDrag(StartPreviewDrag(grip)&&drag.Resize,"Melt Graphics bar grip");
            drag.GpuNames=new[]{"Integrated graphics","Discrete graphics"};
            pointer=grip+new Vector(0,(103-LogicalDip(box.Height/ratio))*ratio);
            UpdatePreviewDrag(pointer);
            AssertDrag(drag.Height==100&&drag.BarArt!=null,"Melt sidebar height includes both 10-DIP shoulders around the 80-DIP GPU body");
            proposed=drag.Proposed;
            FinishPreviewDrag(pointer);
            AssertDrag(Format.N(Choice,"height",0)==100&&bounds[selected]==proposed,"persisted Melt adapter height matches ghost");
            Undo();Undo();
        }
        void TestDragGuides(string id,Point start,string saved,int historyBefore)
        {
            var canvas=Get<Canvas>("PreviewCanvas");
            AssertDrag(StartPreviewDrag(start),"start a magnet test drag");
            // Exercise the monitor guides independently of other sample widgets.
            drag.Siblings=null;
            var prefs=drag.Settings;
            AssertDrag(prefs.Enabled&&prefs.Edges&&prefs.Centers,"default guide preferences");
            Rect area=PlacementArea(prefs.Reference);
            var actual=DesktopCardSizing.Measure(drag.Item,Format.EffectiveTheme(layout,drag.Item),area.Size,displaySizes[MonitorIndex].Item4);
            int cardWidth=(int)actual.Width,cardHeight=(int)actual.Height;
            int extent=(int)Math.Floor(area.Width+.5);
            int maxX=Math.Max(0,extent-cardWidth);
            int maxY=Math.Max(0,(int)Math.Floor(area.Height+.5)-cardHeight);
            int center=(maxX+1)/2;
            var grip=drag.Grip;
            Func<double,double,Point> at=(x,y)=>new Point((area.X+x)*ratio+grip.X,(area.Y+y)*ratio+grip.Y);
            var mid=at(center+4,(maxY+1)/2-3);
            UpdatePreviewDrag(mid,ModifierKeys.Shift);
            AssertDrag(drag.X==center && drag.Y==(maxY+1)/2 &&
                drag.HorizontalGuide.Visibility==Visibility.Visible && drag.VerticalGuide.Visibility==Visibility.Visible,
                "center both axes during drag");
            UpdatePreviewDrag(mid,ModifierKeys.Shift|ModifierKeys.Alt);
            AssertDrag(drag.X==center+4 && drag.Y==(maxY+1)/2-3 && drag.VerticalGuide.Visibility!=Visibility.Visible &&
                drag.HorizontalGuide.Visibility!=Visibility.Visible,"Alt releases both axes at the same pointer");
            int pad=prefs.Paddings.First();
            UpdatePreviewDrag(at(maxX-pad-5,126),ModifierKeys.Shift);
            AssertDrag(drag.X==maxX-pad && drag.Y==126 && drag.VerticalGuide.Visibility==Visibility.Visible &&
                drag.HorizontalGuide.Visibility!=Visibility.Visible,"independent far-side padding guide");
            foreach(int x in new[]{0,maxX})foreach(int y in new[]{0,maxY}){
                UpdatePreviewDrag(at(x==0?2:maxX-2,y==0?2:maxY-2),ModifierKeys.Shift);
                AssertDrag(drag.X==x&&drag.Y==y&&drag.Surface=="desktop","four desktop corners");
            }
            var guide=drag.HorizontalGuide;
            UpdatePreviewDrag(new Point(-2,-2),ModifierKeys.Shift);
            AssertDrag(guide.Visibility!=Visibility.Visible,"guides hidden outside preview");
            AssertDrag(File.ReadAllText(path)==saved&&history.Count==historyBefore,"guide feedback stays transient");
            // The top padding measures from the top bar's bottom edge when one is there (BarEdgeGuides.cs).
            var insets=BarInsetsFor(prefs.Reference,area,id);
            int top=(Double.IsNaN(insets.Top)?0:LogicalDip(insets.Top))+pad;
            var final=at(center-3,top+4);
            FinishPreviewDrag(final,ModifierKeys.Shift);
            AssertDrag(Format.N(Choice,"x",-1)==center && Format.N(Choice,"y",-1)==top &&
                bounds[id]==DesktopPreviewRect(area,center,top,cardWidth,cardHeight) && !canvas.Children.Contains(guide) &&
                history.Count==historyBefore+1,"snapped release saves the preview once and clears guides");
            Undo();
            AssertDrag(File.ReadAllText(path)==saved,"undo restores the reference and both coordinates");
            var axis=FindAxisSnap(22,320,80,prefs,false);
            AssertDrag(axis.Position==16 && FindAxisSnap(22.01,320,80,prefs,false).Position==22,"inclusive six DIP threshold");
            AssertDrag(FindAxisSnap(0,320,412,prefs,false).Position==0,"oversized widget");
            var custom=new DragSnapSettings{Edges=false,Centers=false,Paddings=new[]{9,21,48}};
            AssertDrag(FindAxisSnap(15,320,80,custom,false).Position==9 &&
                FindAxisSnap(220,320,80,custom,false).Position==219 &&
                Double.IsNaN(FindAxisSnap(2,320,80,custom,false).Guide) &&
                Double.IsNaN(FindAxisSnap(120,320,80,custom,false).Guide),"custom padding only and stable tie order");
            AssertDrag(PlacedPixels(681,120,1001/1.25,1.25)==851,"fractional DPI right edge");
            var sibling=new Rect(311,208,102,58);
            var siblings=new[]{sibling};
            Func<double,AxisSnap> beside=raw=>FindAxisSnap(raw,900,80,prefs,false,siblings,true,11);
            AssertDrag(beside(304).Position==300 && beside(380).Position==380,"sibling start alignment and unsnapped space");
            AssertDrag(beside(310).Position==311 && beside(405).Position==402 && beside(406).Position==410,"sibling center and touching edges, monitor first on ties");
            AssertDrag(beside(419).Position==418 && beside(203).Position==204,"configured sibling gaps on either side");
            AssertDrag(FindAxisSnap(419,900,80,prefs,true,siblings,true,11).Position==419 &&
                FindAxisSnap(207,700,80,prefs,false,siblings,false,5).Position==203,"Alt bypass and vertical alignment");
            TestPinnedGuideReference(start);
        }
        void TestPinnedGuideReference(Point start)
        {
            string monitor=displaySizes[MonitorIndex].Item1;
            PreviewDisplayAreas previous;
            bool known=displayAreas.TryGetValue(monitor,out previous);
            try{
                AssertDrag(StartPreviewDrag(start),"start reference comparison");
                drag.Siblings=null;
                var reference=new System.Drawing.Rectangle(-1600,-100,1200,800);
                var available=new System.Drawing.Rectangle(-1570,-76,1150,720);
                displayAreas[monitor]=new PreviewDisplayAreas(reference,available,available,96,96);
                drag.Source="pinned";drag.Desktop["surface"]="pinned";
                Func<int,int,Point> grab=(x,y)=>new Point(x*ratio+drag.Grip.X,y*ratio+drag.Grip.Y);
                var point=grab(32,27);
                drag.Settings.Reference="work";
                UpdatePreviewDrag(point,ModifierKeys.Shift);
                var work=PlacementArea("work");
                AssertDrag(drag.X==0 && drag.Y==0 && drag.Surface=="pinned" &&
                    drag.Proposed.Location==new Point(work.Left*ratio,work.Top*ratio),"work corner respects reserved screen space");
                drag.Settings.Reference="screen";
                UpdatePreviewDrag(grab(2,3),ModifierKeys.Shift);
                AssertDrag(drag.X==0 && drag.Y==0 && drag.Surface=="pinned" && drag.Proposed.Location==new Point(0,0),
                    "full monitor corner beyond reserved space");
                drag.Desktop["positionReference"]="work";
                drag.Settings.Enabled=false;
                UpdatePreviewDrag(point,ModifierKeys.Shift);
                AssertDrag(drag.Reference=="work" && drag.X==2 && drag.Y==3 &&
                    drag.HorizontalGuide.Visibility!=Visibility.Visible,"disabled magnets retain the widget reference");
            }finally{
                CancelPreviewDrag();
                if(known)displayAreas[monitor]=previous;else displayAreas.Remove(monitor);
            }
        }
        void TestDynamicSize()
        {
            var tasks=Format.Each(layout).First(w=>Format.S(w,"type")=="tasks");
            string original=File.ReadAllText(path);
            int before=history.Count;
            string id=Format.S(tasks,"id");
            Choose(id);
            Func<string,ComboBox> mode=axis=>Side.Children.OfType<Grid>().SelectMany(g=>g.Children.OfType<ComboBox>())
                .First(c=>System.Windows.Automation.AutomationProperties.GetName(c)==axis+" sizing");
            Action<string,string> edit=(name,value)=>{
                var box=Side.Children.OfType<Grid>().SelectMany(g=>g.Children.OfType<TextBox>())
                    .First(b=>System.Windows.Automation.AutomationProperties.GetName(b)==name);
                box.Text=value;
                box.RaiseEvent(new KeyboardFocusChangedEventArgs(Keyboard.PrimaryDevice,0,box,null){RoutedEvent=Keyboard.LostKeyboardFocusEvent});
                window.Dispatcher.Invoke(System.Windows.Threading.DispatcherPriority.Background,(Action)delegate{});
            };
            AssertDrag(mode("Width").SelectedIndex==2 && mode("Height").SelectedIndex==1,"the default Running apps strip fills the dock length and fits its height");
            mode("Width").SelectedIndex=2;
            edit("Width (%)","40");
            mode("Height").SelectedIndex=0;
            var saved=Format.Each(Format.Parse(File.ReadAllText(path))).First(w=>Format.S(w,"id")==id);
            AssertDrag(Format.S(saved,"barWidthMode")=="percent" && Format.N(saved,"barWidthPercent",0)==40 &&
                Format.S(saved,"barHeightMode")=="fixed" && Format.N(saved,"width",0)==360,"mixed sizes persist without replacing manual dimensions");
            string current=File.ReadAllText(path);
            edit("Width (%)","101");
            AssertDrag(current==File.ReadAllText(path),"invalid percent leaves the saved profile intact");
            mode("Width").SelectedIndex=0;edit("Width (DIP)","384");mode("Width").SelectedIndex=2;
            AssertDrag(Format.N(Choice,"width",0)==384 && Format.N(Choice,"barWidthPercent",0)==40,"percent and fixed values survive switching modes");
            while(history.Count>before)Undo();
            AssertDrag(File.ReadAllText(path)==original,"undo restores both sizing controls and dimensions");

            var savedBarProps=new[]{"dockEdgeGap","dockThickness","dockBackdrop","dockRadius","topBarEdgeGap","topBarThickness","topBarRadius"}
                .Where(k=>layout.ContainsKey(k)).ToDictionary(k=>k,k=>layout[k]);
            foreach(string k in savedBarProps.Keys)layout.Remove(k);
            try{
            var item=new System.Collections.Generic.Dictionary<string,object>(Choice);
            item["height"]=40;item.Remove("taskIconSize");item.Remove("taskButtonMaxWidth");
            item.Remove("barWidthMode");item.Remove("barHeightMode");
            Func<string,double,double,Rect> rect=(edge,w,h)=>BarPlacements(new[]{item},edge,w,h,1.0).Single().Value;
            AssertDrag(rect("bottom",1200,800).Size==new Size(360,40),"legacy widget still uses fixed DIP sizes");
            item["barWidthMode"]="percent";item["barWidthPercent"]=20;item["barHeightMode"]="content";
            AssertDrag(rect("bottom",1200,800).Size==new Size(240,72) && rect("bottom",600,800).Size==new Size(120,108),
                "percent width and wrapping content height on two display sizes");
            item["barHeightMode"]="percent";item["barHeightPercent"]=50;item["barWidthPercent"]=30;
            AssertDrag(rect("left",1200,800).Size==new Size(360,400),"percentages use physical axes on a sidebar");
            var area=rect("left",600,800);
            var grid=new BarPreviewSizing.TaskGrid(3,area.Width,area.Height,true);
            AssertDrag(grid.Columns==1 && grid.Rows==3 && grid.CellHeight==36 && grid.Top==146,
                "tall percentage tiles center multiple rows of native-sized buttons");
            grid=new BarPreviewSizing.TaskGrid(3,area.Width,area.Height,false);
            AssertDrag(grid.Rows==1 && grid.CellHeight==400 && grid.Top==0,"fixed task height retains a single row");
            item["barWidthPercent"]=100;item["barHeightPercent"]=100;
            foreach(string attached in new[]{"flush","melt"}){
                var wide=BarPlacements(new[]{item},"bottom",1200,800,1,attached).Single().Value;
                var tall=BarPlacements(new[]{item},"left",1200,800,1,attached,44).Single().Value;
                AssertDrag(wide.Left==0 && wide.Right==1200 && tall.Top==44 && tall.Bottom==800,
                    "full lengths touch the attached surface ends and honor the top bar");
            }
            AssertDrag(rect("bottom",1200,800).Width==1188,"floating full length retains end margins");
            item["barWidthMode"]="content";item["barHeightMode"]="content";
            var joined=BarPlacements(new[]{item},"bottom",1200,800,1,"melt").Single().Value;
            AssertDrag(joined.Width==3*BarPreviewSizing.AppWidth+18 && joined.Height==36,"content body retains space for Melt shoulders");
            }finally{
                foreach(var pair in savedBarProps)layout[pair.Key]=pair.Value;
            }
            var invalid=Format.Parse(original);
            var bad=Format.Each(invalid).First(w=>Format.S(w,"type")=="tasks");
            foreach(object value in new object[]{0,101,2.5,"30",null}){
                bad["barWidthPercent"]=value;bool refused=false;
                try{Format.Parse(Format.JsonText(invalid));}catch(FormatException){refused=true;}
                AssertDrag(refused,"reject invalid stored percentages");
            }
        }
        void TestScreenEdges()
        {
            var originalLayout=layout;
            var keptHistory=history.ToArray();
            try{
                layout=Format.Parse(Format.JsonText(layout));
                foreach(string k in new[]{"dockBackdrop","topBarBackdrop","dockThickness","topBarThickness","dockEdgeGap","topBarEdgeGap","dockRadius","topBarRadius","dockOpacity","topBarOpacity","dockMaterialOpacity","topBarMaterialOpacity","dockBlur","topBarBlur"})layout.Remove(k);
                foreach(var w in Format.Each(layout))if(Format.S(w,"surface")=="dock"){w["barWidthMode"]="content";w["barHeightMode"]="content";}
                var tasksItem=Format.Each(layout).FirstOrDefault(w=>Format.S(w,"surface")=="dock" && Format.S(w,"type")=="tasks");
                if(tasksItem!=null)Format.FillBarLength(tasksItem,layout);
                Save();Refresh();
                string original=File.ReadAllText(path);
                int before=history.Count;
                var legacy=Format.Parse(Format.JsonText(layout));
                legacy.Remove("dockEdge");legacy.Remove("dockEdgeStyle");legacy.Remove("topBarEdgeStyle");
                legacy=Format.Parse(Format.JsonText(legacy));
                AssertDrag(Format.Edge(legacy,"dock")=="bottom" && Format.EdgeStyle(legacy,"top")=="floating","missing edge options retain the floating layout");
                Get<System.Windows.Controls.Primitives.ButtonBase>("ThemeTab").RaiseEvent(new RoutedEventArgs(System.Windows.Controls.Button.ClickEvent));
                // Appearance settings now live on pages; search the whole sidebar.
                Action<string> press=label=>MergedElements(Side).OfType<Button>().First(b=>System.Windows.Automation.AutomationProperties.GetName(b)==label)
                    .RaiseEvent(new RoutedEventArgs(System.Windows.Controls.Button.ClickEvent));
                press("Top bar shape, Melt");press("Custom dock shape, Flush");
                MergedElements(Side).OfType<ComboBox>().First(c=>System.Windows.Automation.AutomationProperties.GetName(c)=="Dock position").SelectedIndex=2;
                var saved=Format.Parse(File.ReadAllText(path));
                AssertDrag(Format.Edge(saved,"dock")=="right" && Format.EdgeStyle(saved,"dock")=="flush" &&
                    Format.EdgeStyle(saved,"top")=="melt","appearance controls persist independent shapes and position");
                var canvas=Get<Canvas>("PreviewCanvas");
                var rightArea=BarCanvasArea("right","flush");
                var dock=Format.Each(layout).First(w=>Format.S(w,"surface")=="dock" && Format.S(w,"group")=="left");
                var at=bounds[Format.S(dock,"id")];
                AssertDrag(Math.Abs(at.Right-rightArea.Right)<.001 && at.Top>rightArea.Top,"right dock uses the edge below the top bar");
                var item=Format.Each(layout).First(w=>Format.S(w,"surface")=="desktop" && Format.S(w,"type")=="clock");
                string id=Format.S(item,"id");
                var rect=bounds[id];
                var from=new Point(rect.Left+rect.Width/2,rect.Top+rect.Height/2);
                var middle=Format.Each(layout).First(w=>Format.S(w,"surface")=="dock" && Format.S(w,"group")=="center");
                var mid=bounds[Format.S(middle,"id")];
                var end=new Point(mid.Left+mid.Width*.18,mid.Top+mid.Height*.3);
                AssertDrag(StartPreviewDrag(from),"select desktop on side dock layout");
                UpdatePreviewDrag(end);
                AssertDrag(drag.Surface=="dock" && drag.Group=="center" && Math.Abs(drag.Proposed.Right-rightArea.Right)<.001 &&
                    drag.Target.Width<drag.Target.Height,"live sidebar insertion and vertical group target");
                var proposed=drag.Proposed;
                FinishPreviewDrag(end);
                AssertDrag(bounds[id]==proposed && Format.S(Choice,"group")=="center","commit matches the side dock preview");
                Undo();Undo();Undo();Undo();
                AssertDrag(before==history.Count && File.ReadAllText(path)==original,"undo restores shape, position, and drag");
                foreach(string edge in new[]{"top","bottom","left","right"}){
                    bool vertical=Format.Vertical(edge);
                    Func<double,double,Point> point=(u,v)=>edge=="top"?new Point(u,v):edge=="bottom"?new Point(u,40-v):
                        edge=="left"?new Point(v,u):new Point(40-v,u);
                    var melt=EdgeShape.Contour(edge,"melt",vertical?40:140,vertical?140:40,20,0,true);
                    var flush=EdgeShape.Contour(edge,"flush",vertical?40:140,vertical?140:40,20,0);
                    AssertDrag(melt.FillContains(point(8,1))&&!melt.FillContains(point(5,8))&&flush.FillContains(point(5,8))&&
                        melt.FillContains(point(70,39)),"curved melt shoulder, flush side, and free edge on "+edge);
                }
            }finally{
                layout=originalLayout;history.Clear();history.AddRange(keptHistory);Save();Refresh();
            }
        }
        void TestContinuousDock()
        {
            var original=layout;
            try{
                layout=Format.Parse(Format.JsonText(layout));
                foreach(string k in new[]{"topBarMaterialOpacity","dockMaterialOpacity","topBarRadius","dockRadius"})layout.Remove(k);
                var widgets=Format.Widgets(layout);widgets.Clear();
                layout["dockBackdrop"]="continuous";layout["dockEdgeStyle"]="melt";
                layout["topBarBackdrop"]="continuous";layout["topBarOpacity"]=53;layout["dockOpacity"]=76;
                var top=Format.Widget("launcher","top","left",140,36);widgets.Add(top);
                var tasks=Format.Widget("tasks","dock","left",140,36);
                tasks["barWidthMode"]="content";tasks["barHeightMode"]="content";
                var thick=Format.Widget("spacer","dock","right",180,96);
                widgets.Add(tasks);widgets.Add(thick);
                var canvas=Get<Canvas>("PreviewCanvas");
                foreach(string edge in new[]{"bottom","left","right"}){
                    layout["dockEdge"]=edge;Paint();
                    var dockFace=barFaces["dock"].Bounds;var dockBacking=barFaces["dock"].Art;
                    var topFace=barFaces["top"];
                    AssertDrag(!topFace.Bounds.IsEmpty && !dockFace.IntersectsWith(topFace.Bounds) &&
                        Math.Abs(topFace.Art.BackingOpacity-.53)<.001 && Math.Abs(dockBacking.BackingOpacity-.76)<.001 &&
                        !Format.SupportsTheme(layout,top,"backdropBlur") && !Format.SupportsTheme(layout,tasks,"backgroundOpacity"),
                        "top and dock render independent shared backgrounds");
                    bool side=Format.Vertical(edge);
                    var a=bounds[Format.S(tasks,"id")];var b=bounds[Format.S(thick,"id")];
                    double discrepancy=side?(a.Left+a.Right)-(b.Left+b.Right):(a.Top+a.Bottom)-(b.Top+b.Bottom);
                    AssertDrag(Math.Abs(discrepancy)<.001,"continuous dock centers unequal depths on "+edge);
                    double bw=dockFace.Width/ratio,bh=dockFace.Height/ratio;
                    var cap=EdgeShape.Contour(edge,"melt",bw,bh,Format.N(Format.EffectiveTheme(layout,null),"radius",22),0);
                    double first=side?(a.Top-dockFace.Top)/ratio:(a.Left-dockFace.Left)/ratio;
                    double last=side?(b.Bottom-dockFace.Top)/ratio:(b.Right-dockFace.Left)/ratio;
                    Func<double,Point> rim=u=>side?new Point(edge=="left"?bw-4:4,u):new Point(u,4);
                    AssertDrag(cap.FillContains(rim(first+.51))&&cap.FillContains(rim(last-.51)),
                        "continuous Melt buttons clear both curved ends on "+edge);
                    if(!side)AssertDrag(Math.Abs(a.Width/ratio-BarPreviewSizing.AppWidth*3)<.01,"shared Melt backing reserves no per-item shoulders");
                    var point=side?new Point(dockFace.X+dockFace.Width*(edge=="left"?.85:.15),dockFace.Y+dockFace.Height*.5):
                        new Point(dockFace.X+dockFace.Width*.5,dockFace.Y+dockFace.Height*.15);
                    AssertDrag(!a.Contains(point)&&!b.Contains(point),"deep empty backing hit point");
                    var incoming=CreatePlacement(Format.Widget("clock","desktop","left",250,120));
                    CreateGhost(incoming);
                    var placed=CalculatePlacement(incoming,point,canvas,true);
                    AssertDrag(incoming.Surface=="dock"&&incoming.Group=="center"&&!placed.IsEmpty &&
                        (side?Math.Abs(incoming.Target.Width-dockBacking.Width):Math.Abs(incoming.Target.Height-dockBacking.Height))<.001,
                        "empty backing accepts full-depth drop on "+edge);
                    RestorePeers(incoming);canvas.Children.Remove(incoming.Ghost);canvas.Children.Remove(incoming.Target);
                }
            }finally{layout=original;Paint();}
        }
        void TestBarSpacing()
        {
            var original=layout;
            layout=new System.Collections.Generic.Dictionary<string,object>{{"version",1},{"name","spacing-test"},{"theme",Format.Skin("Midnight")},{"widgets",new System.Collections.ArrayList()}};
            try{
                var first=Format.Widget("activeWindow","top","left",192,32);
                var second=Format.Widget("launcher","top","left",96,36);
                var middle=Format.Widget("date","top","center",132,32);
                var last=Format.Widget("clock","top","right",100,32);
                var items=new[]{first,second,middle,last};
                foreach(double zoom in new[]{.25,.5,1.0,1.5}){
                    var slots=BarPlacements(items,"top",1000*zoom,700*zoom,zoom).ToDictionary(s=>s.Key,s=>s.Value);
                    // 32 DIP items are centred across the 36 DIP bar set by the launcher: 2 DIP each side.
                    AssertDrag(slots[first]==new Rect(6*zoom,8*zoom,192*zoom,32*zoom)&&slots[second].Top==6*zoom&&
                        slots[second].Left-slots[first].Right==2*zoom&&slots[last].Right==994*zoom&&
                        slots[middle].Left==(1000-132)/2*zoom,"bar spacing at monitor preview scale");
                    var packed=BarPlacements(items,"dock",320*zoom,200*zoom,zoom).ToDictionary(s=>s.Key,s=>s.Value);
                    AssertDrag(packed[first].Left==6*zoom&&Math.Abs(packed[last].Right-314*zoom)<.001&&
                        packed[first].Width<192*zoom&&packed[first].Bottom==192*zoom&&
                        packed[second].Right<=packed[middle].Left&&packed[middle].Right<=packed[last].Left,
                        "packed dock rests inside its margins at monitor preview scale");
                }
            }finally{layout=original;}
        }
        static void AssertDrag(bool result,string message)
        {
            if(!result)throw new Exception("Preview drag test failed: "+message);
        }
    }
}
