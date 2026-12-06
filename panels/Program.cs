using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.IO;
using System.Linq;
using System.Runtime.InteropServices;
using System.Security.Cryptography;
using System.Text;
using System.Threading;
using System.Web.Script.Serialization;
using System.Windows;
using Forms=System.Windows.Forms;
using Json=System.Collections.Generic.Dictionary<string,object>;
namespace DesktopStudio.Panels
{
    internal static class Program
    {
        static string Arg(string[] a,string key){int i=Array.IndexOf(a,key);return i>=0 && i+1<a.Length?a[i+1]:null;}
        internal static string Key(string profile){using(var hash=SHA256.Create())return BitConverter.ToString(hash.ComputeHash(Encoding.UTF8.GetBytes(profile.ToUpperInvariant()))).Replace("-","");}
        [DllImport("user32.dll",CharSet=CharSet.Unicode)]static extern IntPtr FindWindow(string cls,string title);
        [DllImport("user32.dll")]static extern bool SetForegroundWindow(IntPtr w);
        [DllImport("user32.dll")]static extern bool PostMessage(IntPtr w,int msg,IntPtr wp,IntPtr lp);
        [DllImport("user32.dll")]static extern uint GetWindowThreadProcessId(IntPtr w,out uint process);
        [DllImport("user32.dll")]static extern bool AllowSetForegroundWindow(uint process);
        [STAThread]static int Main(string[] args)
        {
            bool selfTest=args.Contains("--self-test");
            if(!selfTest)CrashLog.Install(Arg(args,"--panel")??(args.Contains("--island")?"island":args.Contains("--wallpaper")?"wallpaper":
                                          args.Contains("--brightness-worker")?"brightness worker":"panels"));
            try{
                if(selfTest){PanelTests.Run(Arg(args,"--render"));return 0;}
                if(args.Contains("--brightness-worker"))return BrightnessWorker.Run(Arg(args,"--window"),Arg(args,"--parent"),Arg(args,"--stop-event"));
                if(args.Contains("--island"))return IslandHost.Run(Arg(args,"--profile"),Arg(args,"--parent"),Arg(args,"--stop-event"),
                    IslandAnchor.From(Arg(args,"--anchor"),Arg(args,"--anchor-fill"),Arg(args,"--anchor-opacity"),Arg(args,"--anchor-blur")));
                if(args.Contains("--wallpaper"))return WallpaperHost.Run(Arg(args,"--profile"),Arg(args,"--parent"),Arg(args,"--stop-event"));
                // Clicking a tray icon in a bar opens that app; with no matching button, show the list.
                if(args.Contains("--tray-invoke") && TrayPanel.Invoke(Arg(args,"--exe"),Arg(args,"--tip")))return 0;
                var name=Arg(args,"--panel");if(name!="tray" && name!="control" && !PanelPreferences.Names.Contains(name))return 2;
                int previousId;
                if(Int32.TryParse(Arg(args,"--after-panel-pid"),out previousId)){
                    try{using(var self=Process.GetCurrentProcess())using(var previous=Process.GetProcessById(previousId)){
                        if(previousId==self.Id || !String.Equals(self.MainModule.FileName,previous.MainModule.FileName,StringComparison.OrdinalIgnoreCase))return 2;
                        if(!previous.WaitForExit(5000))return 1;
                    }}catch(ArgumentException){}catch(InvalidOperationException){}
                }
                var path=Path.GetFullPath(Arg(args,"--profile")??Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData),"DesktopStudio","layout.json"));
                var id=Key(path)+"."+name;string title="Desktop Studio · "+id;bool first;
                bool preload=args.Contains("--preload"),restart=false;
                var point=Forms.Cursor.Position;int x,y;if(!Int32.TryParse(Arg(args,"--x"),out x))x=point.X;if(!Int32.TryParse(Arg(args,"--y"),out y))y=point.Y;
                using(var mutex=new Mutex(true,@"Local\DesktopStudio.Panel."+id,out first)){
                    if(!first){
                        if(preload)return 0;
                        var other=FindWindow(null,title);
                        // A ready (resident) panel opens immediately where it was asked for. A repeated
                        // Windows-key or Start press closes it again, like Windows Start.
                        if(other!=IntPtr.Zero){
                            uint owner;GetWindowThreadProcessId(other,out owner);AllowSetForegroundWindow(owner);
                            PostMessage(other,args.Contains("--toggle")?PanelWindow.ToggleAtMessage:PanelWindow.ShowAtMessage,new IntPtr(x),new IntPtr(y));
                        }
                        return 0;
                    }
                    var layout=ProfileFile.Load(path);PanelPreferences.Validate(layout);
                    // Windows Text size scales the panel's text.
                    TextScale.Install(TextScale.Read());
                    var app=new Application{ShutdownMode=ShutdownMode.OnExplicitShutdown};var panel=new PanelWindow(name,path,layout,title,x,y);
                    // After an unexpected error the panel hides; the next press shows it again.
                    CrashLog.Recover=delegate{if(panel.IsVisible)panel.Close();};
                    // Start and the tray overflow stay built in the background so they open instantly.
                    panel.Resident=(name=="start" || name=="tray" || name=="control") && panel.Flag("keepReady",true);
                    int icon;if(Int32.TryParse(Arg(args,"--icon"),out icon))TrayPanel.IconSize=Math.Max(12,Math.Min(48,icon));
                    panel.Closed+=delegate{app.Shutdown();};
                    if(args.Contains("--activate"))panel.Loaded+=delegate{panel.ClaimForeground();};
                    if(name=="tray")TrayPanel.Build(panel);
                    else if(name=="control")ControlCenter.Build(panel);
                    else if(name=="start")StartPanel.Build(panel);
                    else if(name=="notifications")NotificationPanel.Build(panel);
                    else IndicatorPanel.Build(panel,name=="brightness");
                    int parentId;Process parent=null;
                    try{
                        if(Int32.TryParse(Arg(args,"--parent"),out parentId)){
                            try{parent=Process.GetProcessById(parentId);}catch(ArgumentException){return 0;}
                            parent.Exited+=delegate{panel.Dispatcher.BeginInvoke((Action)panel.Exit);};parent.EnableRaisingEvents=true;if(parent.HasExited)return 0;
                        }
                        // Preloading builds the window and its content hidden, ready for the first press.
                        if(preload)new System.Windows.Interop.WindowInteropHelper(panel).EnsureHandle();else panel.Show();
                        app.Run();
                        restart=panel.RestartRequested;
                    }finally{if(parent!=null)parent.Dispose();}
                }
                // The profile changed while the panel was resident: start a fresh hidden copy with the new styling.
                if(restart){
                    var again=args.Where(a=>a!="--activate" && a!="--toggle" && a!="--preload").Select(a=>a.IndexOf(' ')>=0?"\""+a+"\"":a);
                    Process.Start(new ProcessStartInfo(Process.GetCurrentProcess().MainModule.FileName,String.Join(" ",again)+" --preload"){UseShellExecute=false});
                }
                return 0;
            }catch(Exception e){
                if(selfTest){Console.Error.WriteLine(e);return 1;}
                CrashLog.Write("Stopped",e);
                // Only a panel the user asked for says so; background starts (preload, helpers) just log.
                if(!args.Contains("--preload")&&!args.Contains("--island")&&!args.Contains("--wallpaper")&&!args.Contains("--brightness-worker"))
                    MessageBox.Show(e.GetBaseException().Message+"\n\nDetails: "+CrashLog.LogPath,"Desktop Studio");
                return 1;
            }
        }
    }
}
