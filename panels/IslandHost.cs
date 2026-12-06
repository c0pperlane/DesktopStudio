using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.IO;
using System.Linq;
using System.Threading;
using System.Web.Script.Serialization;
using System.Windows;
using System.Windows.Threading;
using Microsoft.Win32;
using Json=System.Collections.Generic.Dictionary<string,object>;

namespace DesktopStudio.Panels
{
    internal static class IslandHost
    {
        static string AccessEvent(string path){return @"Local\DesktopStudio.Island.Access."+Program.Key(Path.GetFullPath(path));}

        static string CommandMonitorArg()
        {
            var args=Environment.GetCommandLineArgs();
            for(int i=1;i+1<args.Length;i++)
                if(args[i]=="--monitor")return args[i+1];
            return null;
        }

        // A freshly registered external-location identity takes effect on the next process launch.
        internal static void RefreshAccess(string path)
        {
            try{using(var signal=EventWaitHandle.OpenExisting(AccessEvent(path)))signal.Set();}
            catch(WaitHandleCannotBeOpenedException){}
            catch(UnauthorizedAccessException){}
        }

        internal static int Run(string path,string parentArg,string stopEvent,IslandAnchor anchor=null)
        {
            int pid;
            if(String.IsNullOrWhiteSpace(path)||String.IsNullOrWhiteSpace(stopEvent)||!Int32.TryParse(parentArg,out pid))return 2;
            path=Path.GetFullPath(path);
            using(var stop=EventWaitHandle.OpenExisting(stopEvent))
            using(var parent=Process.GetProcessById(pid))
            using(var access=new EventWaitHandle(false,EventResetMode.AutoReset,AccessEvent(path))){
                if(stop.WaitOne(0)||parent.HasExited)return 0;
                var model=new JavaScriptSerializer().Deserialize<Json>(File.ReadAllText(path));
                IslandPreferences.Validate(model);
                if(!IslandPreferences.Enabled(model))return 0;
                bool notifications=IslandPreferences.Flag(model,"notifications");
                object rawIsland,rawMonitor;
                var island=model.TryGetValue("dynamicIsland",out rawIsland)?rawIsland as Json:null;
                string monitorSpec=CommandMonitorArg()??(island!=null && island.TryGetValue("monitor",out rawMonitor)?Convert.ToString(rawMonitor):null);
                if(String.IsNullOrWhiteSpace(monitorSpec))monitorSpec="primary";
                bool allMonitors=String.Equals(monitorSpec,"all",StringComparison.OrdinalIgnoreCase);

                var app=new Application{ShutdownMode=ShutdownMode.OnExplicitShutdown};
                var windows=new Dictionary<string,IslandWindow>(StringComparer.OrdinalIgnoreCase);
                IslandSources listeners=null;
                int code=0;
                bool finished=false;
                Action<int> close=reason=>{
                    if(app.Dispatcher.HasShutdownStarted)return;
                    app.Dispatcher.BeginInvoke(DispatcherPriority.Send,(Action)delegate{
                        if(finished)return;finished=true;code=reason;
                        foreach(var w in windows.Values.ToArray())try{w.Close();}catch(Exception){}
                        windows.Clear();
                        app.Shutdown();
                    });
                };
                string anchorDevice=anchor!=null?IslandWindow.MonitorDeviceAt((anchor.Left+anchor.Right)/2,(anchor.Top+anchor.Bottom)/2):null;
                Action reconcile=()=>{
                    if(finished)return;
                    var connected=IslandWindow.ConnectedMonitors();
                    var active=new HashSet<string>(connected.Select(m=>m.Device),StringComparer.OrdinalIgnoreCase);
                    foreach(var key in windows.Keys.ToArray()){
                        if(!active.Contains(key)){
                            var w=windows[key];windows.Remove(key);
                            try{w.Close();}catch(Exception){}
                        }
                    }
                    foreach(var mon in connected){
                        if(String.IsNullOrEmpty(mon.Device) || windows.ContainsKey(mon.Device))continue;
                        var bar=(anchor!=null && String.Equals(mon.Device,anchorDevice,StringComparison.OrdinalIgnoreCase))?anchor:null;
                        var w=new IslandWindow(model,bar,mon.Device){Title="Desktop Studio Dynamic Island"};
                        windows[mon.Device]=w;
                        w.Show();
                    }
                };
                EventHandler displayChanged=delegate{
                    if(!finished && !app.Dispatcher.HasShutdownStarted)
                        app.Dispatcher.BeginInvoke(DispatcherPriority.Loaded,(Action)reconcile);
                };
                EventHandler onExit=delegate{close(0);};
                parent.Exited+=onExit;
                RegisteredWaitHandle stopWatch=null,accessWatch=null;
                try{
                    parent.EnableRaisingEvents=true;
                    stopWatch=ThreadPool.RegisterWaitForSingleObject(stop,(o,t)=>close(0),null,Timeout.Infinite,true);
                    if(notifications)accessWatch=ThreadPool.RegisterWaitForSingleObject(access,(o,t)=>close(23),null,Timeout.Infinite,true);
                    if(allMonitors){
                        SystemEvents.DisplaySettingsChanged+=displayChanged;
                        reconcile();
                    }else{
                        var surface=new IslandWindow(model,anchor,monitorSpec){Title="Desktop Studio Dynamic Island"};
                        surface.Closed+=delegate{if(!finished){finished=true;app.Shutdown();}};
                        windows[""]=surface;
                        surface.Show();
                    }
                    app.Dispatcher.BeginInvoke(DispatcherPriority.Loaded,(Action)delegate{
                        if(listeners!=null || finished)return;
                        if(stop.WaitOne(0)||parent.HasExited){close(0);return;}
                        listeners=new IslandSources(app.Dispatcher,IslandPreferences.Flag(model,"volume"),
                            IslandPreferences.Flag(model,"brightness"),notifications,
                            (b,p,m)=>{foreach(var w in windows.Values.ToArray())w.PresentLevel(b,p,m);},
                            (a,t,b)=>{foreach(var w in windows.Values.ToArray())w.PresentNotification(a,t,b);});
                    });
                    if(stop.WaitOne(0)||parent.HasExited)return 0;
                    app.Run();
                    return code;
                }finally{
                    finished=true;
                    if(allMonitors)SystemEvents.DisplaySettingsChanged-=displayChanged;
                    parent.Exited-=onExit;
                    if(stopWatch!=null)stopWatch.Unregister(null);
                    if(accessWatch!=null)accessWatch.Unregister(null);
                    if(listeners!=null)listeners.Dispose();
                }
            }
        }
    }
}

namespace DesktopStudio.Panels
{
    // The runtime describes the top bar surface the island grows out of: its screen rectangle,
    // fill color, effective opacity and blur.
    internal sealed class IslandAnchor
    {
        internal int Left,Top,Right,Bottom,Opacity;
        internal string Fill;
        internal bool Blur;
        internal static IslandAnchor From(string rect,string fill,string opacity,string blur)
        {
            if(String.IsNullOrEmpty(rect) || String.IsNullOrEmpty(fill))return null;
            var parts=rect.Split(',');int l,t,r,b,o;
            if(parts.Length!=4 || !Int32.TryParse(parts[0],out l) || !Int32.TryParse(parts[1],out t) ||
               !Int32.TryParse(parts[2],out r) || !Int32.TryParse(parts[3],out b) || r<=l || b<=t)return null;
            if(!System.Text.RegularExpressions.Regex.IsMatch(fill,"^[0-9A-Fa-f]{6}$"))return null;
            if(!Int32.TryParse(opacity,out o))o=100;
            return new IslandAnchor{Left=l,Top=t,Right=r,Bottom=b,Fill="#"+fill,Opacity=Math.Max(0,Math.Min(100,o)),Blur=blur=="1"};
        }
    }
}
