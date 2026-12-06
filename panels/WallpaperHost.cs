using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.IO;
using System.Linq;
using System.Runtime.InteropServices;
using System.Text;
using System.Threading;
using System.Web.Script.Serialization;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Interop;
using System.Windows.Media;
using System.Windows.Threading;
using Microsoft.Win32;
using Forms=System.Windows.Forms;
using Json=System.Collections.Generic.Dictionary<string,object>;

namespace DesktopStudio.Panels
{
    // Plays a looping, muted video behind the desktop icons on every display. Each display pauses
    // while the foreground window covers it, so a hidden wallpaper decodes nothing.
    internal static class WallpaperHost
    {
        internal const int Unplayable=3;
        internal static readonly string[] Fits={"fill","fit","stretch","center"};
        internal static Stretch StretchFor(string fit)
        {
            return fit=="fit"?Stretch.Uniform:fit=="stretch"?Stretch.Fill:fit=="center"?Stretch.None:Stretch.UniformToFill;
        }

        [DllImport("user32.dll",CharSet=CharSet.Unicode)]static extern IntPtr FindWindow(string cls,string name);
        [DllImport("user32.dll",CharSet=CharSet.Unicode)]static extern IntPtr FindWindowEx(IntPtr parent,IntPtr after,string cls,string name);
        [DllImport("user32.dll")]static extern IntPtr SendMessageTimeout(IntPtr w,int msg,IntPtr wp,IntPtr lp,int flags,int timeout,out IntPtr result);
        [DllImport("user32.dll")]static extern bool GetWindowRect(IntPtr w,out NativeRect r);
        [DllImport("user32.dll")]static extern IntPtr GetForegroundWindow();
        [DllImport("user32.dll")]static extern bool IsWindowVisible(IntPtr w);
        [DllImport("user32.dll")]static extern bool IsWindow(IntPtr w);
        [DllImport("user32.dll")]static extern bool IsIconic(IntPtr w);
        [DllImport("user32.dll",CharSet=CharSet.Unicode)]static extern int GetClassName(IntPtr w,StringBuilder name,int size);
        [DllImport("user32.dll")]static extern IntPtr GetAncestor(IntPtr w,int flags);
        [DllImport("dwmapi.dll")]static extern int DwmGetWindowAttribute(IntPtr w,int attribute,out int value,int size);
        delegate void WinEventProc(IntPtr hook,uint e,IntPtr w,int obj,int child,uint thread,uint time);
        [DllImport("user32.dll")]static extern IntPtr SetWinEventHook(uint min,uint max,IntPtr module,WinEventProc proc,uint pid,uint thread,uint flags);
        [DllImport("user32.dll")]static extern bool UnhookWinEvent(IntPtr hook);
        [StructLayout(LayoutKind.Sequential)]internal struct NativeRect{public int left,top,right,bottom;}

        static string ClassOf(IntPtr w){var s=new StringBuilder(96);GetClassName(w,s,96);return s.ToString();}

        // Where a wallpaper window goes: above the static wallpaper and below the desktop icons.
        internal struct Layer{internal IntPtr Parent,After;internal bool Layered;}
        internal static Layer WallpaperLayer()
        {
            IntPtr progman=FindWindow("Progman",null),ignored;
            if(progman==IntPtr.Zero)return new Layer();
            // Ask Explorer for the wallpaper worker, as live wallpaper apps do.
            SendMessageTimeout(progman,0x052C,new IntPtr(0xD),new IntPtr(1),0,1000,out ignored);
            // Windows 11 24H2 and later keep the icon view and the WorkerW as children of Progman.
            // A layered child of Progman goes between them: below the icons, above the WorkerW.
            var icons=FindWindowEx(progman,IntPtr.Zero,"SHELLDLL_DefView",null);
            if(icons!=IntPtr.Zero && FindWindowEx(progman,IntPtr.Zero,"WorkerW",null)!=IntPtr.Zero)
                return new Layer{Parent=progman,After=icons,Layered=true};
            // Earlier builds: inside the top-level WorkerW behind the one that hosts the icon view.
            IntPtr w=IntPtr.Zero;
            while((w=FindWindowEx(IntPtr.Zero,w,null,null))!=IntPtr.Zero){
                if(FindWindowEx(w,IntPtr.Zero,"SHELLDLL_DefView",null)==IntPtr.Zero)continue;
                return new Layer{Parent=FindWindowEx(IntPtr.Zero,w,"WorkerW",null)};
            }
            return new Layer();
        }
        delegate bool EnumWindowsProc(IntPtr w,IntPtr l);
        [DllImport("user32.dll")]static extern bool EnumWindows(EnumWindowsProc proc,IntPtr l);
        [DllImport("user32.dll")]static extern uint GetWindowThreadProcessId(IntPtr w,out uint pid);
        [DllImport("user32.dll")]static extern bool GetLayeredWindowAttributes(IntPtr w,out uint key,out byte alpha,out uint flags);
        [DllImport("user32.dll")]static extern bool SetLayeredWindowAttributes(IntPtr w,uint key,byte alpha,uint flags);
        [DllImport("user32.dll",EntryPoint="GetWindowLongPtrW")]static extern IntPtr GetWindowLongPtr(IntPtr w,int index);
        [DllImport("user32.dll",EntryPoint="SetWindowLongPtrW")]static extern IntPtr SetWindowLongPtr(IntPtr w,int index,IntPtr value);
        [DllImport("user32.dll")]static extern bool SetWindowPos(IntPtr w,IntPtr after,int x,int y,int cx,int cy,uint flags);

        // A visible, uncloaked application window that fills at least 90% of the display.
        internal static bool Covers(NativeRect window,Rect display)
        {
            double left=Math.Max(window.left,display.Left),top=Math.Max(window.top,display.Top);
            double right=Math.Min(window.right,display.Right),bottom=Math.Min(window.bottom,display.Bottom);
            if(right<=left || bottom<=top)return false;
            return (right-left)*(bottom-top)>=.9*display.Width*display.Height;
        }
        static List<NativeRect> OccludingWindows(uint selfPid)
        {
            var list=new List<NativeRect>();
            EnumWindows((w,l)=>{
                if(w==IntPtr.Zero || !IsWindowVisible(w) || IsIconic(w))return true;
                uint wpid;GetWindowThreadProcessId(w,out wpid);
                if(wpid==selfPid)return true;
                var cls=ClassOf(w);
                if(cls=="Progman" || cls=="WorkerW" || cls=="Shell_TrayWnd" || cls=="Shell_SecondaryTrayWnd" ||
                   cls=="DesktopStudio.Runtime.Tile.1" || cls=="DesktopStudio.Runtime.Edge.1")return true;
                long ex=GetWindowLongPtr(w,-20).ToInt64();
                if((ex & 0x00000020L)!=0 || (ex & 0x00200000L)!=0)return true; // transparent or no-redirection overlay
                if((ex & 0x00080000L)!=0){ // layered: require globally opaque alpha=255
                    uint key,flags;byte alpha;
                    if(!GetLayeredWindowAttributes(w,out key,out alpha,out flags) || (flags & 2)==0 || alpha<255)return true;
                }
                int cloaked;
                if(DwmGetWindowAttribute(w,14,out cloaked,4)==0 && cloaked!=0)return true;
                NativeRect r;
                if(GetWindowRect(w,out r) && r.right>r.left && r.bottom>r.top)list.Add(r);
                return true;
            },IntPtr.Zero);
            return list;
        }

        sealed class Surface
        {
            internal string DeviceName;internal Rect Bounds;internal HwndSource Source;internal MediaElement Player;internal bool Paused,Removing;
        }

        internal static int Run(string profile,string parentArg,string stopEvent)
        {
            int pid;
            if(String.IsNullOrWhiteSpace(profile)||String.IsNullOrWhiteSpace(stopEvent)||!Int32.TryParse(parentArg,out pid))return 2;
            var model=new JavaScriptSerializer().Deserialize<Json>(File.ReadAllText(Path.GetFullPath(profile)));
            var paper=PanelPreferences.Child(model,"wallpaper");
            string path=PanelWindow.Str(paper,"path","");
            if(PanelWindow.Str(paper,"kind","")!="video" || !File.Exists(path))return Unplayable;
            string fit=PanelWindow.Str(paper,"fit","fill");
            object raw;bool pauseCovered=!paper.TryGetValue("pauseCovered",out raw) || !(raw is bool) || (bool)raw;
            using(var stop=EventWaitHandle.OpenExisting(stopEvent))
            using(var parent=Process.GetProcessById(pid)){
                if(stop.WaitOne(0)||parent.HasExited)return 0;
                var target=WallpaperLayer();
                var layer=target.Parent;
                if(layer==IntPtr.Zero)return 4;
                NativeRect origin;GetWindowRect(layer,out origin);
                uint selfPid=(uint)Process.GetCurrentProcess().Id;
                var app=new Application{ShutdownMode=ShutdownMode.OnExplicitShutdown};
                var surfaces=new List<Surface>();
                int code=0;bool finished=false;
                Action<int> finish=reason=>app.Dispatcher.BeginInvoke(DispatcherPriority.Send,(Action)delegate{
                    if(finished)return;finished=true;code=reason;
                    foreach(var s in surfaces){s.Removing=true;try{s.Player.Close();s.Source.Dispose();}catch(Exception){}}
                    app.Shutdown();
                });
                var cover=new DispatcherTimer(DispatcherPriority.Background,app.Dispatcher){Interval=TimeSpan.FromMilliseconds(250)};
                cover.Tick+=delegate{
                    cover.Stop();
                    var occluders=pauseCovered?OccludingWindows(selfPid):null;
                    foreach(var s in surfaces){
                        bool hidden=pauseCovered && occluders.Any(r=>Covers(r,s.Bounds));
                        if(hidden && !s.Paused){s.Player.Pause();s.Paused=true;}
                        else if(!hidden && s.Paused){s.Player.Play();s.Paused=false;}
                    }
                };
                WinEventProc changed=delegate(IntPtr hook,uint e,IntPtr w,int obj,int child,uint thread,uint time){
                    if(obj!=0)return;
                    if((e==0x800B || e==0x8002 || e==0x8003) && GetAncestor(w,2)!=w)return;
                    cover.Stop();cover.Start();
                };
                Func<Forms.Screen,NativeRect,Surface> createSurface=(screen,org)=>{
                    var b=screen.Bounds;
                    var p=new HwndSourceParameters("Desktop Studio wallpaper"){
                        ParentWindow=layer,WindowStyle=0x40000000|0x10000000|0x04000000,
                        ExtendedWindowStyle=target.Layered?0x00080000:0,
                        PositionX=b.X-org.left,PositionY=b.Y-org.top,Width=b.Width,Height=b.Height};
                    var source=new HwndSource(p);
                    if(target.Layered){
                        // Explorer composes only layered children between the icon view and the WorkerW.
                        // WPF child sources do not accept the layered style (Windows returns error 87 on
                        // this build), so stop instead of decoding video nobody can see. A native
                        // renderer is needed for this placement.
                        SetWindowLongPtr(source.Handle,-20,new IntPtr(GetWindowLongPtr(source.Handle,-20).ToInt64()|0x00080000));
                        if((GetWindowLongPtr(source.Handle,-20).ToInt64()&0x00080000)==0 || !SetLayeredWindowAttributes(source.Handle,0,255,2)){
                            source.Dispose();return null;
                        }
                        // SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE: directly beneath the icon view.
                        SetWindowPos(source.Handle,target.After,0,0,0,0,0x0013);
                    }
                    var player=new MediaElement{LoadedBehavior=MediaState.Manual,UnloadedBehavior=MediaState.Manual,
                        IsMuted=true,Volume=0,Stretch=StretchFor(fit),ScrubbingEnabled=false};
                    player.MediaEnded+=delegate{player.Position=TimeSpan.Zero;player.Play();};
                    player.MediaFailed+=delegate{finish(Unplayable);};
                    var root=new Grid{Background=Brushes.Black};root.Children.Add(player);
                    source.RootVisual=root;
                    var surface=new Surface{DeviceName=screen.DeviceName,Bounds=new Rect(b.X,b.Y,b.Width,b.Height),Source=source,Player=player};
                    source.Disposed+=delegate{if(!finished && !surface.Removing)finish(0);};
                    player.Source=new Uri(path);player.Play();
                    return surface;
                };
                Action reconcile=()=>{
                    if(finished)return;
                    if(!IsWindow(layer)){finish(0);return;}
                    GetWindowRect(layer,out origin);
                    var screens=Forms.Screen.AllScreens;
                    var byDevice=new Dictionary<string,Forms.Screen>(StringComparer.OrdinalIgnoreCase);
                    foreach(var scr in screens)byDevice[scr.DeviceName]=scr;
                    for(int i=surfaces.Count-1;i>=0;i--){
                        var s=surfaces[i];
                        Forms.Screen scr;
                        if(!byDevice.TryGetValue(s.DeviceName,out scr)){
                            s.Removing=true;
                            surfaces.RemoveAt(i);
                            try{s.Player.Close();s.Source.Dispose();}catch(Exception){}
                        }else{
                            var b=scr.Bounds;
                            s.Bounds=new Rect(b.X,b.Y,b.Width,b.Height);
                            SetWindowPos(s.Source.Handle,target.Layered?target.After:IntPtr.Zero,b.X-origin.left,b.Y-origin.top,b.Width,b.Height,
                                target.Layered?0x0010u:0x0014u);
                            byDevice.Remove(s.DeviceName);
                        }
                    }
                    foreach(var scr in screens){
                        if(!byDevice.ContainsKey(scr.DeviceName))continue;
                        var added=createSurface(scr,origin);
                        if(added==null){finish(Unplayable);return;}
                        surfaces.Add(added);
                    }
                    cover.Stop();cover.Start();
                };
                EventHandler displayChanged=delegate{
                    if(!finished && !app.Dispatcher.HasShutdownStarted)
                        app.Dispatcher.BeginInvoke(DispatcherPriority.Loaded,(Action)reconcile);
                };
                var hooks=new List<IntPtr>();
                var watch=new DispatcherTimer(DispatcherPriority.Background,app.Dispatcher){Interval=TimeSpan.FromSeconds(5)};
                // Explorer recreates its windows after a restart. Exit so the runtime attaches again.
                watch.Tick+=delegate{if(!IsWindow(layer))finish(0);};
                RegisteredWaitHandle stopWatch=null;
                try{
                    foreach(var screen in Forms.Screen.AllScreens){
                        var created=createSurface(screen,origin);
                        if(created==null)return Unplayable;
                        surfaces.Add(created);
                    }
                    SystemEvents.DisplaySettingsChanged+=displayChanged;
                    if(pauseCovered)
                        foreach(var range in new[]{new uint[]{0x3,0x3},new uint[]{0x16,0x17},new uint[]{0x8002,0x8003},new uint[]{0x800B,0x800B}})
                            hooks.Add(SetWinEventHook(range[0],range[1],IntPtr.Zero,changed,0,0,2));
                    parent.Exited+=delegate{finish(0);};parent.EnableRaisingEvents=true;
                    stopWatch=ThreadPool.RegisterWaitForSingleObject(stop,(o,t)=>finish(0),null,Timeout.Infinite,true);
                    if(stop.WaitOne(0)||parent.HasExited)return 0;
                    watch.Start();cover.Start();
                    app.Run();
                    return code;
                }finally{
                    finished=true;
                    SystemEvents.DisplaySettingsChanged-=displayChanged;
                    foreach(var h in hooks)if(h!=IntPtr.Zero)UnhookWinEvent(h);
                    GC.KeepAlive(changed);
                    if(stopWatch!=null)stopWatch.Unregister(null);
                    watch.Stop();cover.Stop();
                }
            }
        }

        internal static void Test()
        {
            var display=new Rect(0,0,2560,1600);
            if(!Covers(new NativeRect{left=0,top=0,right=2560,bottom=1552},display) ||
               Covers(new NativeRect{left=0,top=0,right=1280,bottom=1600},display) ||
               Covers(new NativeRect{left=2560,top=0,right=5120,bottom=1600},display))
                throw new InvalidOperationException("Wallpaper cover detection failed.");
            if(StretchFor("fill")!=Stretch.UniformToFill || StretchFor("fit")!=Stretch.Uniform ||
               StretchFor("stretch")!=Stretch.Fill || StretchFor("center")!=Stretch.None || StretchFor("unknown")!=Stretch.UniformToFill)
                throw new InvalidOperationException("Wallpaper fit mapping failed.");
        }
    }
}
