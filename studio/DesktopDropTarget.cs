using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.Linq;
using System.Runtime.InteropServices;
using System.Text;
using Rectangle=System.Drawing.Rectangle;
using ScreenPoint=System.Drawing.Point;
using Json=System.Collections.Generic.Dictionary<string,object>;

namespace DesktopStudio
{
    // A display as the drop resolver sees it: physical pixels and the display's scale (1.5 = 144 DPI).
    internal sealed class DropScreen
    {
        internal Rectangle Bounds, Work;
        internal double Scale=1;
    }
    // One of the runtime's bar windows (an item, or a continuous bar's shared background).
    internal sealed class DropTile
    {
        internal string Surface;
        internal Rectangle Pixels;
        internal bool Backing;
        internal Json Item;
    }
    // Where a widget released outside the editor will land.
    internal sealed class DropSpot
    {
        internal string Surface="desktop";
        internal int Screen;
        internal Rectangle Band=Rectangle.Empty;
        internal string Group;
        internal Json Before, Hovered;
        internal bool Bar {get{return Format.IsBar(Surface);}}
        internal string Name {get{return Surface=="top"?"Top bar":Surface=="dock"?"Dock":"Desktop";}}
    }

    internal static class DropTargets
    {
        // As in the preview: a bar accepts a drop within 48 DIP of its screen edge, or across its items.
        internal const int MinimumBandDip=48;
        static readonly string[] Groups={"left","center","right"};

        internal static int ScreenAt(IList<DropScreen> screens,ScreenPoint p)
        {
            int best=0;long nearest=long.MaxValue;
            for(int i=0;i<screens.Count;i++){
                var b=screens[i].Bounds;
                if(b.Contains(p))return i;
                long dx=p.X<b.Left?b.Left-p.X:p.X>=b.Right?p.X-b.Right+1:0;
                long dy=p.Y<b.Top?b.Top-p.Y:p.Y>=b.Bottom?p.Y-b.Bottom+1:0;
                if(dx*dx+dy*dy<nearest){nearest=dx*dx+dy*dy;best=i;}
            }
            return best;
        }
        static ScreenPoint Center(Rectangle r){return new ScreenPoint(r.Left+r.Width/2,r.Top+r.Height/2);}

        // Bar items on one display and surface, in the order the bar lays them out.
        internal static List<Json> BarItems(Json layout,string surface,int screen,Func<Json,int> displayOf,Json exclude)
        {
            var items=Format.Each(layout).Where(w=>w!=exclude && Format.S(w,"surface")==surface &&
                Format.B(w,"enabled",true) && displayOf(w)==screen).ToList();
            var ordered=new List<Json>();
            foreach(string g in Groups)ordered.AddRange(items.Where(w=>Format.S(w,"group","center")==g));
            ordered.AddRange(items.Where(w=>Array.IndexOf(Groups,Format.S(w,"group","center"))<0));
            return ordered;
        }

        // The runtime's item windows carry no id. Along one bar they appear in layout order,
        // so when the counts agree each window is matched to its item.
        internal static void MapTiles(Json layout,IList<DropTile> tiles,IList<DropScreen> screens,Func<Json,int> displayOf)
        {
            for(int s=0;s<screens.Count;s++)foreach(string surface in new[]{"top","dock"}){
                bool vertical=surface=="dock" && Format.Vertical(Format.Edge(layout,"dock"));
                var own=tiles.Where(t=>!t.Backing && t.Surface==surface && ScreenAt(screens,Center(t.Pixels))==s)
                    .OrderBy(t=>vertical?t.Pixels.Top:t.Pixels.Left).ToList();
                var items=BarItems(layout,surface,s,displayOf,null);
                if(own.Count!=items.Count)continue;
                for(int i=0;i<own.Count;i++)own[i].Item=items[i];
            }
        }

        // How deep, in DIP from the screen edge, a bar takes drops when no runtime window says otherwise.
        internal static double BandDepth(Json layout,string surface,IEnumerable<Json> items)
        {
            bool vertical=surface=="dock" && Format.Vertical(Format.Edge(layout,"dock"));
            double gap=BarSpacing.Gap(layout,surface,Format.EdgeStyle(layout,surface));
            double cross=Format.N(layout,BarThickness.Key(surface),0);
            foreach(var w in items)cross=Math.Max(cross,Format.N(w,vertical?"width":"height",36));
            return Math.Max(MinimumBandDip,cross+2*gap+4);
        }

        // The strip along a display edge that counts as the bar, grown to cover the bar's real windows.
        internal static Rectangle Band(string edge,DropScreen screen,double depthDip,IEnumerable<DropTile> tiles)
        {
            var b=screen.Bounds;
            int depth=Math.Max(1,(int)Math.Round(depthDip*screen.Scale,MidpointRounding.AwayFromZero));
            int reach=(int)Math.Round(6*screen.Scale);
            foreach(var t in tiles){
                var r=t.Pixels;
                int d=edge=="top"?r.Bottom-b.Top:edge=="bottom"?b.Bottom-r.Top:edge=="left"?r.Right-b.Left:b.Right-r.Left;
                depth=Math.Max(depth,Math.Min(edge=="top"||edge=="bottom"?b.Height/2:b.Width/2,d+reach));
            }
            return edge=="top"?new Rectangle(b.Left,b.Top,b.Width,depth):
                edge=="bottom"?new Rectangle(b.Left,b.Bottom-depth,b.Width,depth):
                edge=="left"?new Rectangle(b.Left,b.Top,depth,b.Height):new Rectangle(b.Right-depth,b.Top,depth,b.Height);
        }

        // knownRect supplies item positions (physical pixels) the runtime windows could not, such as the preview's.
        internal static DropSpot Resolve(Json layout,IList<DropScreen> screens,Func<Json,int> displayOf,IList<DropTile> tiles,
            ScreenPoint cursor,Json exclude,Func<Json,int,Rectangle?> knownRect)
        {
            var spot=new DropSpot();
            if(screens==null || screens.Count==0)return spot;
            int index=ScreenAt(screens,cursor);
            var screen=screens[index];
            spot.Screen=index;
            tiles=tiles??new DropTile[0];
            var mine=tiles.Where(t=>Format.IsBar(t.Surface) && ScreenAt(screens,Center(t.Pixels))==index).ToList();
            // Over a bar window: the item under the pointer wins over a shared background.
            var hit=mine.Where(t=>t.Pixels.Contains(cursor)).OrderBy(t=>t.Backing?1:0).FirstOrDefault();
            string surface=hit!=null?hit.Surface:null;
            var bands=new Dictionary<string,Rectangle>();
            foreach(string s in new[]{"top","dock"}){
                var items=BarItems(layout,s,index,displayOf,exclude);
                bands[s]=Band(Format.Edge(layout,s),screen,BandDepth(layout,s,items),mine.Where(t=>t.Surface==s));
            }
            if(surface==null)foreach(string s in new[]{"top","dock"})if(bands[s].Contains(cursor)){surface=s;break;}
            if(surface==null)return spot;
            spot.Surface=surface;spot.Band=bands[surface];
            if(hit!=null && hit.Item!=null && hit.Item!=exclude)spot.Hovered=hit.Item;
            string edge=Format.Edge(layout,surface);
            bool vertical=Format.Vertical(edge);
            var b=screen.Bounds;
            double start=vertical?b.Top:b.Left,length=vertical?b.Height:b.Width,position=vertical?cursor.Y:cursor.X;
            double third=length/3;
            spot.Group=spot.Hovered!=null?Format.S(spot.Hovered,"group","center"):
                position<start+third?"left":position>start+2*third?"right":"center";
            foreach(var peer in BarItems(layout,surface,index,displayOf,exclude)){
                if(Format.S(peer,"group","center")!=spot.Group)continue;
                Rectangle? at=null;
                var tile=mine.FirstOrDefault(t=>t.Item==peer);
                if(tile!=null)at=tile.Pixels;else if(knownRect!=null)at=knownRect(peer,index);
                if(!at.HasValue)continue;
                double middle=vertical?at.Value.Top+at.Value.Height/2.0:at.Value.Left+at.Value.Width/2.0;
                if(position<middle){spot.Before=peer;break;}
            }
            return spot;
        }

        // Desktop widget coordinates are whole DIPs from the display's work area, as in the runtime.
        internal static ScreenPoint DesktopDip(ScreenPoint cursor,Rectangle work,double scale,System.Windows.Point grip)
        {
            scale=Math.Max(.5,scale);
            return new ScreenPoint((int)Math.Max(0,Math.Round((cursor.X-work.Left)/scale-grip.X)),
                                   (int)Math.Max(0,Math.Round((cursor.Y-work.Top)/scale-grip.Y)));
        }

        // ---- The runtime's real bar windows ----
        const string TileClass="DesktopStudio.Runtime.Tile.1";
        delegate bool EnumProc(IntPtr hwnd,IntPtr data);
        [StructLayout(LayoutKind.Sequential)]struct NativeRect{public int Left,Top,Right,Bottom;}
        [DllImport("user32.dll")]static extern bool EnumWindows(EnumProc proc,IntPtr data);
        [DllImport("user32.dll")]static extern bool EnumChildWindows(IntPtr parent,EnumProc proc,IntPtr data);
        [DllImport("user32.dll",CharSet=CharSet.Unicode)]static extern int GetClassName(IntPtr hwnd,StringBuilder name,int count);
        [DllImport("user32.dll",CharSet=CharSet.Unicode)]static extern int GetWindowText(IntPtr hwnd,StringBuilder text,int count);
        [DllImport("user32.dll",CharSet=CharSet.Unicode)]static extern IntPtr GetProp(IntPtr hwnd,string name);
        [DllImport("user32.dll")]static extern bool IsWindowVisible(IntPtr hwnd);
        [DllImport("user32.dll")]static extern bool GetWindowRect(IntPtr hwnd,out NativeRect rect);
        [DllImport("user32.dll")]static extern uint GetWindowThreadProcessId(IntPtr hwnd,out uint pid);

        static string ClassOf(IntPtr hwnd){var sb=new StringBuilder(64);GetClassName(hwnd,sb,sb.Capacity);return sb.ToString();}
        static string TitleOf(IntPtr hwnd){var sb=new StringBuilder(128);GetWindowText(hwnd,sb,sb.Capacity);return sb.ToString();}
        static Rectangle RectOf(IntPtr hwnd)
        {
            NativeRect r;
            return GetWindowRect(hwnd,out r)?Rectangle.FromLTRB(r.Left,r.Top,r.Right,r.Bottom):Rectangle.Empty;
        }
        static bool FromRuntime(IntPtr hwnd,Dictionary<uint,bool> seen)
        {
            uint pid;GetWindowThreadProcessId(hwnd,out pid);
            bool ok;
            if(seen.TryGetValue(pid,out ok))return ok;
            try{using(var p=Process.GetProcessById((int)pid))ok=String.Equals(p.ProcessName,"Runtime",StringComparison.OrdinalIgnoreCase);}
            catch(ArgumentException){ok=false;}catch(InvalidOperationException){ok=false;}
            seen[pid]=ok;return ok;
        }
        // Visible top-level bar windows of the running Runtime.exe, plus the items inside a continuous bar.
        internal static List<DropTile> RuntimeTiles()
        {
            var found=new List<DropTile>();
            var seen=new Dictionary<uint,bool>();
            try{
                EnumWindows((hwnd,data)=>{
                    if(!IsWindowVisible(hwnd) || ClassOf(hwnd)!=TileClass || !FromRuntime(hwnd,seen))return true;
                    long kind=GetProp(hwnd,"DesktopStudio.Surface").ToInt64();
                    if(kind!=1 && kind!=2)return true;
                    string surface=kind==1?"top":"dock",title=TitleOf(hwnd);
                    var rect=RectOf(hwnd);
                    if(rect.Width<=0 || rect.Height<=0)return true;
                    bool backing=title.EndsWith("bar background",StringComparison.Ordinal) || title.EndsWith("taskbar background",StringComparison.Ordinal);
                    found.Add(new DropTile{Surface=surface,Pixels=rect,Backing=backing});
                    if(backing)EnumChildWindows(hwnd,(child,d)=>{
                        if(IsWindowVisible(child) && ClassOf(child)==TileClass){
                            var r=RectOf(child);
                            if(r.Width>0 && r.Height>0)found.Add(new DropTile{Surface=surface,Pixels=r});
                        }
                        return true;
                    },IntPtr.Zero);
                    return true;
                },IntPtr.Zero);
            }catch(EntryPointNotFoundException){}catch(DllNotFoundException){}
            return found;
        }
    }
}
