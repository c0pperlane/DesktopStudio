using System;
using System.Collections.Generic;
using System.Linq;
using System.Runtime.InteropServices;
using System.Windows;
using System.Windows.Interop;
using System.Windows.Media;
using Json=System.Collections.Generic.Dictionary<string,object>;
using Forms=System.Windows.Forms;
using Rectangle=System.Drawing.Rectangle;

namespace DesktopStudio
{
    // Dragging a library tile or a placed widget out of the editor shows it under the pointer.
    // Releasing it over a display's top bar or dock adds it to that bar where it was dropped;
    // anywhere else places it on the desktop under the pointer, on whichever display it is.
    internal sealed partial class Editor
    {
        [StructLayout(LayoutKind.Sequential)]struct DropRect{public int Left,Top,Right,Bottom;}
        [DllImport("user32.dll")]static extern bool GetWindowRect(IntPtr hwnd,out DropRect rect);

        sealed class OutsideDrag
        {
            internal Json Model, Exclude;
            internal Point Grip;          // where the pointer holds the widget, as a fraction of its size
            internal bool FromPreview;
            internal List<DropScreen> Screens;
            internal List<DropTile> Tiles;
            internal DropGhost Ghost;
            internal string Shown;
        }
        OutsideDrag outside;
        LibraryDragHooks libraryHooks;
        LibraryDragHooks LibraryHooks {
            get {
                if(libraryHooks==null)libraryHooks=new LibraryDragHooks{
                    Start=type=>BeginOutsideDrag(NewWidget(type),null,new Point(.5,.5),false),
                    Track=TrackOutsideDrag,
                    End=EndOutsideDrag};
                return libraryHooks;
            }
        }

        bool OutsideEditor(System.Drawing.Point screen)
        {
            var host=live!=null && live.Window!=null?live.Window:window;
            var hwnd=new WindowInteropHelper(host).Handle;DropRect r;
            if(hwnd==IntPtr.Zero || !GetWindowRect(hwnd,out r))return false;
            return screen.X<r.Left || screen.X>=r.Right || screen.Y<r.Top || screen.Y>=r.Bottom;
        }
        List<DropScreen> DropScreens()
        {
            var list=new List<DropScreen>();
            for(int i=0;i<monitors.Length && i<displaySizes.Count;i++)
                list.Add(new DropScreen{Bounds=monitors[i].Bounds,Work=MonitorWorkArea.BeforeStudio(monitors[i]),Scale=Math.Max(.5,displaySizes[i].Item4)});
            return list;
        }
        // Positions in the preview stand in for item windows when the runtime is not showing the bar.
        Rectangle? PreviewPixels(Json item,int screen)
        {
            Rect r;
            if(screen!=MonitorIndex || screen>=monitors.Length || ratio<=0 || !bounds.TryGetValue(Format.S(item,"id"),out r))return null;
            var b=monitors[screen].Bounds;double scale=displaySizes[screen].Item4;
            return new Rectangle(b.Left+(int)Math.Round(r.X/ratio*scale),b.Top+(int)Math.Round(r.Y/ratio*scale),
                Math.Max(1,(int)Math.Round(r.Width/ratio*scale)),Math.Max(1,(int)Math.Round(r.Height/ratio*scale)));
        }
        DropSpot ResolveDrop(System.Drawing.Point cursor,Json exclude)
        {
            var screens=outside!=null?outside.Screens:DropScreens();
            List<DropTile> tiles;
            if(outside!=null)tiles=outside.Tiles;
            else {
                tiles=test?new List<DropTile>():DropTargets.RuntimeTiles();
                DropTargets.MapTiles(layout,tiles,screens,DisplayOf);
            }
            return DropTargets.Resolve(layout,screens,DisplayOf,tiles,cursor,exclude,PreviewPixels);
        }

        void BeginOutsideDrag(Json model,Json exclude,Point grip,bool fromPreview)
        {
            EndOutsideDrag();
            var screens=DropScreens();
            var tiles=test?new List<DropTile>():DropTargets.RuntimeTiles();
            DropTargets.MapTiles(layout,tiles,screens,DisplayOf);
            outside=new OutsideDrag{Model=model,Exclude=exclude,FromPreview=fromPreview,Screens=screens,Tiles=tiles,
                Grip=new Point(Math.Max(0,Math.Min(1,grip.X)),Math.Max(0,Math.Min(1,grip.Y)))};
        }
        // Follows the pointer. Returns true while it is outside the editor window.
        bool TrackOutsideDrag()
        {
            var o=outside;
            if(o==null || test)return false;
            var cursor=Forms.Cursor.Position;
            if(!OutsideEditor(cursor)){HideOutsideGhost();return false;}
            try{ShowOutsideGhost(o,ResolveDrop(cursor,o.Exclude),cursor);}
            catch(Exception e){HideOutsideGhost();Note("Could not show the dragged widget. "+e.GetBaseException().Message);}
            return true;
        }
        void HideOutsideGhost()
        {
            if(outside!=null && outside.Ghost!=null && outside.Ghost.IsVisible)outside.Ghost.Hide();
        }
        void EndOutsideDrag()
        {
            var o=outside;outside=null;
            if(o!=null && o.Ghost!=null)o.Ghost.Close();
        }

        // The widget as it would look where it lands: a bar item for a bar, a card on the desktop.
        Tuple<Json,Size> GhostLook(Json model,DropSpot spot,DropScreen screen)
        {
            var copy=new Json(model);
            Format.MoveToSurface(copy,spot.Bar?spot.Surface:"desktop");
            if(spot.Bar){
                BarThickness.Apply(copy,layout);
                return Tuple.Create(copy,new Size(Math.Max(16,Format.N(copy,"width",160)),Math.Max(16,Format.N(copy,"height",36))));
            }
            double scale=screen==null?1:screen.Scale;
            var work=screen==null?new Size(1920,1080):new Size(screen.Work.Width/scale,screen.Work.Height/scale);
            var size=DesktopCardSizing.Measure(copy,Format.EffectiveTheme(layout,model),work,scale);
            return Tuple.Create(copy,new Size(Math.Max(16,size.Width),Math.Max(16,size.Height)));
        }
        void ShowOutsideGhost(OutsideDrag o,DropSpot spot,System.Drawing.Point cursor)
        {
            if(o.Screens.Count==0)return;
            var screen=o.Screens[spot.Screen];
            double scale=screen.Scale;
            string key=spot.Surface+"|"+spot.Screen;
            if(o.Ghost==null)o.Ghost=new DropGhost();
            var theme=Format.EffectiveTheme(layout,o.Model);
            string edge=Format.Edge(layout,spot.Surface);
            if(o.Shown!=key){
                var look=GhostLook(o.Model,spot,screen);
                var art=new WidgetArt(look.Item1,theme,spot.Bar,look.Item2.Width,look.Item2.Height,DateTime.Now,scale);
                if(spot.Bar){art.SetBarMaterial(layout,spot.Surface);art.SetAttachment(edge,"floating");}
                var accent=SystemParameters.HighContrast?SystemColors.HighlightBrush:Brush(Format.S(theme,"accent"));
                string name=spot.Name+(o.Screens.Count>1?" · Display "+(spot.Screen+1):"");
                o.Ghost.SetArt(art,look.Item2.Width,look.Item2.Height,name,accent,spot.Bar && edge=="bottom");
                o.Ghost.SetSnapped(spot.Bar);
                o.Shown=key;
            }
            double w=o.Ghost.ArtWidth*scale,h=o.Ghost.ArtHeight*scale;
            int left=(int)Math.Round(cursor.X-o.Grip.X*w),top=(int)Math.Round(cursor.Y-o.Grip.Y*h);
            if(spot.Bar){
                // Snap across the bar so the widget sits where the bar holds its items.
                var b=screen.Work;
                int gap=(int)Math.Round(BarSpacing.Gap(layout,spot.Surface,Format.EdgeStyle(layout,spot.Surface))*scale);
                if(edge=="top")top=b.Top+gap;
                else if(edge=="bottom")top=b.Bottom-gap-(int)Math.Round(h);
                else if(edge=="left")left=b.Left+gap;
                else left=b.Right-gap-(int)Math.Round(w);
            }
            o.Ghost.Place(left,top,scale);
            if(!o.Ghost.IsVisible)o.Ghost.Show();
        }

        // Adds a widget to a bar at the drop position (as a drop on the preview's bar does).
        void InsertIntoBar(Json target,Json item,DropSpot spot)
        {
            Format.MoveToSurface(item,spot.Surface);
            BarThickness.Apply(item,target);
            item.Remove("positionReference");
            SetDisplay(item,spot.Screen);
            item["group"]=spot.Group??"center";
            var list=Format.Widgets(target);
            list.Remove(item);
            if(spot.Before!=null && spot.Before!=item && list.Contains(spot.Before))list.Insert(list.IndexOf(spot.Before),item);
            else list.Add(item);
        }
        string DropPlace(DropSpot spot)
        {
            string place=spot.Surface=="top"?"the top bar":spot.Surface=="dock"?"the dock":"the desktop";
            if(spot.Bar)place+=" ("+(spot.Group??"center")+")";
            if(monitors.Length>1)place+=" on display "+(spot.Screen+1);
            return place;
        }

        // Positions a desktop widget so the point `grip` (DIP from its top-left corner) is under
        // the physical screen point. Coordinates are DIP from the display's work area, as in the runtime.
        void PlaceOnDesktop(Json w,System.Drawing.Point screen,Point grip)
        {
            var target=Forms.Screen.FromPoint(screen);
            int index=displaySizes.FindIndex(s=>String.Equals(s.Item1,target.DeviceName,StringComparison.OrdinalIgnoreCase));
            if(index<0){
                LoadMonitors();
                RegisterDisplays();
                index=Math.Max(0,displaySizes.FindIndex(s=>String.Equals(s.Item1,target.DeviceName,StringComparison.OrdinalIgnoreCase)));
            }
            if(Format.IsBar(Format.S(w,"surface")))Format.MoveToSurface(w,"desktop");else w["surface"]="desktop";
            SetDisplay(w,index);
            w.Remove("positionReference");
            var work=MonitorWorkArea.BeforeStudio(target);
            var at=DropTargets.DesktopDip(screen,work,displaySizes[index].Item4,grip);
            w["x"]=at.X;w["y"]=at.Y;
        }
        Point DesktopGrip(Json model,Point fraction)
        {
            DropScreen screen=null;
            var screens=outside!=null?outside.Screens:DropScreens();
            if(screens.Count>0)screen=screens[DropTargets.ScreenAt(screens,Forms.Cursor.Position)];
            var size=GhostLook(model,new DropSpot(),screen).Item2;
            return new Point(fraction.X*size.Width,fraction.Y*size.Height);
        }
        // Called when a library tile's drag ends without a drop target inside the editor.
        void AddOnDesktop(string type)
        {
            var screen=Forms.Cursor.Position;
            if(!OutsideEditor(screen))return;
            var w=NewWidget(type);
            var spot=ResolveDrop(screen,null);
            string label=Format.Label(type);
            selected=Format.S(w,"id");mode="layout";
            if(spot.Bar){
                Change(delegate{Format.Widgets(layout).Add(w);InsertIntoBar(layout,w,spot);},"Added "+label+" to "+DropPlace(spot)+".");
                return;
            }
            if(Format.S(w,"surface")!="desktop"){
                var barSpot=new DropSpot{Surface=Format.S(w,"surface"),Screen=spot.Screen,Group=Format.S(w,"group","center")};
                Change(delegate{SetDisplay(w,spot.Screen);Format.Widgets(layout).Add(w);},"Added "+label+" to "+DropPlace(barSpot)+".");
                return;
            }
            var grip=DesktopGrip(w,new Point(.5,.5));
            Change(delegate{Format.Widgets(layout).Add(w);PlaceOnDesktop(w,screen,grip);},
                   "Added "+label+" to "+DropPlace(spot)+".");
        }
        // A placed widget released outside the editor moves to the bar or desktop under the pointer.
        bool DropPreviewDragOnDesktop(PreviewDrag d)
        {
            if(d==null || d.Resize || !d.Moving)return false;
            var screen=Forms.Cursor.Position;
            if(!OutsideEditor(screen))return false;
            var item=d.Item;
            var fraction=PreviewGripFraction(d);
            var spot=ResolveDrop(screen,item);
            var grip=spot.Bar?new Point():DesktopGrip(item,fraction);
            CancelPreviewDrag();
            if(spot.Bar)Change(()=>InsertIntoBar(layout,item,spot),"Moved widget to "+DropPlace(spot)+".");
            else Change(()=>PlaceOnDesktop(item,screen,grip),"Moved widget to "+DropPlace(spot)+".");
            return true;
        }
        static Point PreviewGripFraction(PreviewDrag d)
        {
            if(d.Original.IsEmpty || d.Original.Width<=0 || d.Original.Height<=0)return new Point(.5,.5);
            return new Point(Math.Max(0,Math.Min(1,d.Grip.X/d.Original.Width)),Math.Max(0,Math.Min(1,d.Grip.Y/d.Original.Height)));
        }
        // Keeps the ghost in step with a preview drag that has left the monitor preview.
        void TrackPreviewDragOutside(PreviewDrag d,bool outsideCanvas)
        {
            if(d==null || d.Resize || !d.Moving)return;
            if(!outsideCanvas){HideOutsideGhost();return;}
            if(outside==null || !outside.FromPreview)BeginOutsideDrag(d.Item,d.Item,PreviewGripFraction(d),true);
            TrackOutsideDrag();
        }

        internal void TestDesktopDrop()
        {
            TestDropTargets();
            if(displaySizes.Count==0)return;
            var screen=Forms.Screen.PrimaryScreen;
            var w=Format.Widget("clock","dock","right",200,80);
            int index=displaySizes.FindIndex(s=>String.Equals(s.Item1,screen.DeviceName,StringComparison.OrdinalIgnoreCase));
            if(index<0)return;
            double scale=displaySizes[index].Item4;
            var at=new System.Drawing.Point(screen.WorkingArea.Left+(int)Math.Round(300*scale),screen.WorkingArea.Top+(int)Math.Round(200*scale));
            PlaceOnDesktop(w,at,new Point(100,40));
            if(Format.S(w,"surface")!="desktop" || Format.N(w,"x",-1)!=200 || Format.N(w,"y",-1)!=160 || Format.N(w,"monitor",-1)!=index)
                throw new Exception("A widget dropped outside the editor must land on the desktop under the pointer.");
            if(Format.N(w,"width",0)==200)throw new Exception("A bar widget moved to the desktop must take its desktop size.");
            // Inserting into a bar uses the same model edit as a drop on the preview's bar.
            var model=Format.Preset(Format.Presets[0]);
            var peers=Format.Each(model).Where(x=>Format.S(x,"surface")=="top").ToList();
            var item=Format.Widget("cpu","desktop","left",208,88);
            Format.Widgets(model).Add(item);
            if(peers.Count>0){
                var spot=new DropSpot{Surface="top",Screen=0,Group=Format.S(peers[0],"group","center"),Before=peers[0]};
                InsertIntoBar(model,item,spot);
                var list=Format.Each(model).ToList();
                if(Format.S(item,"surface")!="top" || list.IndexOf(item)!=list.IndexOf(peers[0])-1 || Format.S(item,"group")!=spot.Group ||
                    Format.N(item,"height",0)!=Format.N(model,"topBarThickness",36) || Format.N(item,"monitor",-1)!=0)
                    throw new Exception("A widget dropped on a bar must join that bar before the item to its right.");
            }
            var desk=new DropSpot();
            var look=GhostLook(Format.Widget("clock","top","left",108,36),desk,new DropScreen{Bounds=new Rectangle(0,0,1920,1080),Work=new Rectangle(0,0,1920,1032),Scale=1});
            if(Format.S(look.Item1,"surface")!="desktop" || look.Item2.Height<=36)
                throw new Exception("The drag ghost must show a bar widget at its desktop size over the desktop.");
            var bar=GhostLook(Format.Widget("cpu","desktop","left",208,88),new DropSpot{Surface="dock",Group="right"},null);
            if(Format.S(bar.Item1,"surface")!="dock" || bar.Item2.Height>60)
                throw new Exception("The drag ghost must show a desktop widget at bar size over a bar.");
        }
        // Drop-target resolution without windows: synthetic displays and runtime bar windows.
        static void TestDropTargets()
        {
            Action<bool,string> check=(ok,what)=>{if(!ok)throw new Exception("Drop target: "+what);};
            var layout=Format.Preset(Format.Presets[0]);
            Format.Widgets(layout).Clear();
            layout["dockEdge"]="bottom";
            layout.Remove("topBarThickness");layout.Remove("dockThickness");
            var a=Format.Widget("clock","top","left",100,36);var b=Format.Widget("date","top","left",100,36);
            var c=Format.Widget("volume","dock","right",80,36);
            foreach(var w in new[]{a,b,c}){w["monitor"]=0;Format.Widgets(layout).Add(w);}
            var screens=new List<DropScreen>{
                new DropScreen{Bounds=new Rectangle(0,0,1920,1080),Work=new Rectangle(0,0,1920,1032),Scale=1},
                new DropScreen{Bounds=new Rectangle(1920,-200,2560,1440),Work=new Rectangle(1920,-200,2560,1440),Scale=1.5}};
            Func<Json,int> on=w=>Format.N(w,"monitor",0);
            Func<int,int,DropSpot> at=(x,y)=>DropTargets.Resolve(layout,screens,on,new DropTile[0],new System.Drawing.Point(x,y),null,null);
            var s=at(960,10);check(s.Surface=="top" && s.Screen==0 && s.Group=="center","top bar centre");
            s=at(100,1070);check(s.Surface=="dock" && s.Group=="left","dock left third");
            s=at(960,540);check(s.Surface=="desktop" && s.Screen==0,"desktop on the primary display");
            s=at(1920+2400,-200+30);check(s.Surface=="top" && s.Screen==1 && s.Group=="right","top bar on a 150% display");
            // 48 DIP at 150% is 72 pixels: below that is the desktop.
            s=at(1920+100,-200+80);check(s.Surface=="desktop" && s.Screen==1,"band depth scales with the display");
            s=at(5000,300);check(s.Screen==1,"a point beyond every display uses the nearest");
            // Real bar windows: matched to items in layout order, then used for hit testing and order.
            var tiles=new List<DropTile>{
                new DropTile{Surface="top",Pixels=new Rectangle(10,6,100,36)},
                new DropTile{Surface="top",Pixels=new Rectangle(120,6,100,36)},
                new DropTile{Surface="dock",Pixels=new Rectangle(1500,960,300,114)}};
            DropTargets.MapTiles(layout,tiles,screens,on);
            check(tiles[0].Item==a && tiles[1].Item==b && tiles[2].Item==c,"runtime windows map to their items");
            Func<int,int,Json,DropSpot> real=(x,y,ex)=>DropTargets.Resolve(layout,screens,on,tiles,new System.Drawing.Point(x,y),ex,null);
            s=real(115,20,null);check(s.Surface=="top" && s.Group=="left" && s.Before==b,"insert between two items");
            s=real(60,20,null);check(s.Hovered==a && s.Before==b,"over an item: its group, after its midpoint");
            s=real(30,20,null);check(s.Before==a,"before the first item");
            s=real(400,20,null);check(s.Before==null && s.Group=="left","end of the group");
            s=real(150,20,b);check(s.Before==null && s.Hovered==null,"the dragged item is not its own neighbour");
            // A tall dock window widens the band past 48 DIP.
            s=real(300,970,null);check(s.Surface=="dock" && s.Group=="left","the bar's real windows extend its band");
            check(at(300,970).Surface=="desktop","without the window the same point is desktop");
            // A side dock takes drops along its edge, grouped by thirds of the display height.
            layout["dockEdge"]="right";
            s=at(1910,500);check(s.Surface=="dock" && s.Group=="center","side dock");
            s=at(1910,100);check(s.Surface=="dock" && s.Group=="left","side dock top third");
            layout["dockEdge"]="bottom";
            // Desktop coordinates: DIP from the work area, less the grip.
            var p=DropTargets.DesktopDip(new System.Drawing.Point(1920+300,-200+150),screens[1].Work,1.5,new Point(10,20));
            check(p.X==190 && p.Y==80,"desktop coordinates on a 150% display");
            p=DropTargets.DesktopDip(new System.Drawing.Point(5,5),screens[0].Work,1,new Point(50,50));
            check(p.X==0 && p.Y==0,"desktop coordinates stay on the display");
        }
    }
}
