using System;
using System.Diagnostics;
using System.IO;
using System.Threading;
using System.Web.Script.Serialization;
using System.Windows;
using System.Windows.Threading;
using Json=System.Collections.Generic.Dictionary<string,object>;

namespace DesktopStudio.Panels
{
    internal static class IslandHost
    {
        static string AccessEvent(string path){return @"Local\DesktopStudio.Island.Access."+Program.Key(Path.GetFullPath(path));}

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
                var app=new Application();
                var surface=new IslandWindow(model,anchor);
                surface.Title="Desktop Studio Dynamic Island";
                IslandSources listeners=null;
                int code=0;
                bool finished=false;
                Action<int> close=reason=>{
                    if(surface.Dispatcher.HasShutdownStarted)return;
                    surface.Dispatcher.BeginInvoke(DispatcherPriority.Send,(Action)delegate{
                        if(finished)return;finished=true;code=reason;surface.Close();
                    });
                };
                EventHandler onExit=delegate{close(0);};
                parent.Exited+=onExit;
                RegisteredWaitHandle stopWatch=null,accessWatch=null;
                try{
                    parent.EnableRaisingEvents=true;
                    stopWatch=ThreadPool.RegisterWaitForSingleObject(stop,(o,t)=>close(0),null,Timeout.Infinite,true);
                    if(notifications)accessWatch=ThreadPool.RegisterWaitForSingleObject(access,(o,t)=>close(23),null,Timeout.Infinite,true);
                    surface.Loaded+=delegate{
                        if(listeners!=null||finished)return;
                        if(stop.WaitOne(0)||parent.HasExited){close(0);return;}
                        listeners=new IslandSources(surface.Dispatcher,IslandPreferences.Flag(model,"volume"),
                            IslandPreferences.Flag(model,"brightness"),notifications,surface.PresentLevel,surface.PresentNotification);
                    };
                    if(stop.WaitOne(0)||parent.HasExited)return 0;
                    app.Run(surface);
                    return code;
                }finally{
                    finished=true;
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
