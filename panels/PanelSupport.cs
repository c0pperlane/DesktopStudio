using System;
using System.Collections.Generic;
using System.Globalization;
using System.IO;
using System.Linq;
using System.Runtime.InteropServices;
using System.Text;
using System.Threading;
using System.Web.Script.Serialization;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Documents;
using System.Windows.Media;
using System.Windows.Threading;
using Microsoft.Win32;
using Json=System.Collections.Generic.Dictionary<string,object>;

namespace DesktopStudio.Panels
{
    // Reading the profile while Studio or the runtime replaces it. File.Replace/MoveFileEx need the
    // reader to allow delete sharing; a write in flight is retried briefly.
    internal static class ProfileFile
    {
        internal static string ReadShared(string path)
        {
            for(int attempt=0;;attempt++){
                try{
                    using(var stream=new FileStream(path,FileMode.Open,FileAccess.Read,FileShare.ReadWrite|FileShare.Delete))
                    using(var reader=new StreamReader(stream,new UTF8Encoding(false),true))
                        return reader.ReadToEnd();
                }catch(FileNotFoundException){if(attempt>=4)throw;}
                catch(IOException){if(attempt>=4)throw;}
                catch(UnauthorizedAccessException){if(attempt>=4)throw;}
                Thread.Sleep(30+attempt*15);
            }
        }
        internal static Json Load(string path){return new JavaScriptSerializer().Deserialize<Json>(ReadShared(path));}
        // The parts of the profile a panel is built from: its own settings, the theme, motion and highlights.
        // A resident panel restarts only when these change, not on every layout write.
        internal static string PanelSignature(Json layout,string name)
        {
            var parts=new Json();
            object value;
            foreach(var key in new[]{"theme","animations","highlightOpacity","gpuMode"})
                if(layout.TryGetValue(key,out value))parts[key]=value;
            parts["panel"]=PanelPreferences.Get(layout,name);
            return Canonical(parts);
        }
        // Key order must not matter: Studio may rewrite the same settings in another order.
        static string Canonical(object value)
        {
            var map=value as IDictionary<string,object>;
            if(map!=null)return "{"+String.Join(",",map.Keys.OrderBy(k=>k,StringComparer.Ordinal).Select(k=>Quote(k)+":"+Canonical(map[k])))+"}";
            if(value is string)return Quote((string)value);
            var list=value as System.Collections.IEnumerable;
            if(list!=null)return "["+String.Join(",",list.Cast<object>().Select(Canonical))+"]";
            if(value==null)return "null";
            if(value is bool)return (bool)value?"true":"false";
            return Convert.ToString(value,CultureInfo.InvariantCulture);
        }
        static string Quote(string s){return "\""+s.Replace("\\","\\\\").Replace("\"","\\\"")+"\"";}
    }

    // Unhandled errors are written to %LOCALAPPDATA%\DesktopStudio\logs\panels.log (rotated at 512 KB)
    // instead of ending a resident panel with a raw dialog. Repeated UI errors end the process quietly;
    // the runtime starts a fresh one on the next press, so nothing restarts in a loop.
    internal static class CrashLog
    {
        internal static string LogPath=Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData),"DesktopStudio","logs","panels.log");
        internal const long RotateAt=512*1024;
        internal static Action Recover;
        static readonly List<int> recent=new List<int>();
        static string context="";
        static readonly object gate=new object();
        internal static void Install(string what)
        {
            context=what??"";
            AppDomain.CurrentDomain.UnhandledException+=(s,e)=>Write("Unhandled ("+(e.IsTerminating?"fatal":"non-fatal")+")",e.ExceptionObject as Exception);
            System.Threading.Tasks.TaskScheduler.UnobservedTaskException+=(s,e)=>{Write("Unobserved task",e.Exception);e.SetObserved();};
            Dispatcher.CurrentDispatcher.UnhandledException+=(s,e)=>{
                Write("UI thread",e.Exception);
                e.Handled=true;
                if(TooMany(Environment.TickCount)){
                    Write("Too many errors in a minute; this panel process exits and starts fresh on the next press.",null);
                    try{Dispatcher.CurrentDispatcher.BeginInvokeShutdown(DispatcherPriority.Normal);}catch(Exception){}
                    return;
                }
                var recover=Recover;
                if(recover!=null)try{recover();}catch(Exception){}
            };
        }
        // More than four UI errors within 60 seconds.
        internal static bool TooMany(int now)
        {
            lock(gate){
                recent.Add(now);
                recent.RemoveAll(t=>unchecked(now-t)>60000);
                return recent.Count>4;
            }
        }
        internal static void Write(string what,Exception error){Write(LogPath,what,error);}
        internal static void Write(string path,string what,Exception error)
        {
            try{
                lock(gate){
                    Directory.CreateDirectory(Path.GetDirectoryName(path));
                    var info=new FileInfo(path);
                    if(info.Exists && info.Length>RotateAt){
                        string old=path+".1";
                        if(File.Exists(old))File.Delete(old);
                        File.Move(path,old);
                    }
                    string version="";
                    try{
                        string file=Path.Combine(AppDomain.CurrentDomain.BaseDirectory,"version.txt");
                        if(File.Exists(file))version=" v"+File.ReadAllText(file).Trim();
                    }catch(Exception){}
                    var text=new StringBuilder();
                    text.Append(DateTime.Now.ToString("yyyy-MM-dd HH:mm:ss",CultureInfo.InvariantCulture)).Append(" [pid ")
                        .Append(System.Diagnostics.Process.GetCurrentProcess().Id).Append(version).Append("] ").Append(context).Append(": ").Append(what).AppendLine();
                    if(error!=null)text.AppendLine(error.ToString());
                    File.AppendAllText(path,text.ToString(),new UTF8Encoding(false));
                }
            }catch(Exception){}
        }
    }

    // Windows "Text size" (Settings > Accessibility > Text size) scales the panels' text. Every
    // explicitly sized text element is multiplied once when it first loads; inherited sizes follow
    // their parent. Icon glyphs keep their size so tiles keep their shape.
    internal static class TextScale
    {
        static readonly DependencyProperty ScaledProperty=DependencyProperty.RegisterAttached("TextScaled",typeof(bool),typeof(TextScale),new PropertyMetadata(false));
        static double factor=1;
        static bool installed;
        internal static double Factor{get{return factor;}}
        internal static double Read()
        {
            try{
                object value=Registry.GetValue(@"HKEY_CURRENT_USER\Software\Microsoft\Accessibility","TextScaleFactor",100);
                return Clamp(value is int?(int)value:100);
            }catch(Exception){return 1;}
        }
        internal static double Clamp(int percent){return Math.Max(100,Math.Min(225,percent))/100.0;}
        internal static void Install(double scale)
        {
            factor=scale;
            if(installed || scale<=1.001)return;
            installed=true;
            EventManager.RegisterClassHandler(typeof(TextBlock),FrameworkElement.LoadedEvent,new RoutedEventHandler(Loaded));
            EventManager.RegisterClassHandler(typeof(Control),FrameworkElement.LoadedEvent,new RoutedEventHandler(Loaded));
        }
        static void Loaded(object sender,RoutedEventArgs e){var d=sender as DependencyObject;if(d!=null)Apply(d,factor);}
        internal static bool IsIconFont(FontFamily family)
        {
            if(family==null)return false;
            string source=family.Source??"";
            return source.IndexOf("Fluent Icons",StringComparison.OrdinalIgnoreCase)>=0 || source.IndexOf("MDL2",StringComparison.OrdinalIgnoreCase)>=0;
        }
        internal static void Apply(DependencyObject element,double scale)
        {
            if(scale<=1.001 || (bool)element.GetValue(ScaledProperty))return;
            element.SetValue(ScaledProperty,true);
            var source=DependencyPropertyHelper.GetValueSource(element,TextElement.FontSizeProperty);
            if(source.BaseValueSource!=BaseValueSource.Local)return;
            if(IsIconFont((FontFamily)element.GetValue(TextElement.FontFamilyProperty)))return;
            element.SetValue(TextElement.FontSizeProperty,(double)element.GetValue(TextElement.FontSizeProperty)*scale);
        }
    }

    // The Windows settings a panel's look is built from. A resident panel rebuilds when they change.
    internal static class SystemLook
    {
        internal static string Signature()
        {
            return (SystemParameters.HighContrast?"hc":"normal")+"|"+(SystemParameters.ClientAreaAnimation?"motion":"still")+"|"+
                   TextScale.Read().ToString(CultureInfo.InvariantCulture);
        }
        static bool? transparency;
        // Windows Settings > Personalization > Colors > Transparency effects.
        internal static bool TransparencyEffects
        {
            get{
                if(!transparency.HasValue){
                    try{
                        object value=Registry.GetValue(@"HKEY_CURRENT_USER\Software\Microsoft\Windows\CurrentVersion\Themes\Personalize","EnableTransparency",1);
                        transparency=!(value is int) || (int)value!=0;
                    }catch(Exception){transparency=true;}
                }
                return transparency.Value;
            }
        }
        internal static void Forget(){transparency=null;}
        // With transparency effects off (or high contrast), panels are drawn opaque and without blur.
        internal static Json Material(Json material,bool transparencyEffects,bool highContrast)
        {
            if(transparencyEffects && !highContrast)return material;
            var opaque=new Json(material);
            opaque["backgroundOpacity"]=100;opaque["backdropBlur"]=false;
            return opaque;
        }
    }

    // Light dismiss: any mouse press outside the panel's own windows closes it, as Windows' flyouts do,
    // even when the click lands on a surface that does not take activation (the desktop, a bar). A
    // low-level mouse hook only observes presses; it runs on its own thread so a busy panel never
    // delays the mouse, and is installed only while the panel is shown.
    internal sealed class OutsideClick:IDisposable
    {
        readonly Action<int,int> pressed;
        Thread thread;
        uint threadId;
        HookProc proc;
        internal OutsideClick(Action<int,int> onPress){pressed=onPress;}
        internal bool Running{get{return thread!=null;}}
        internal void Start()
        {
            if(thread!=null)return;
            var ready=new ManualResetEvent(false);
            thread=new Thread(delegate(){
                threadId=GetCurrentThreadId();
                proc=Hook;
                IntPtr hook=SetWindowsHookEx(14,proc,GetModuleHandle(null),0); // WH_MOUSE_LL
                NativeMessage message;
                PeekMessage(out message,IntPtr.Zero,0,0,0); // create the queue before Stop can post to it
                ready.Set();
                try{while(hook!=IntPtr.Zero && GetMessage(out message,IntPtr.Zero,0,0)>0){}}
                finally{if(hook!=IntPtr.Zero)UnhookWindowsHookEx(hook);}
            });
            thread.IsBackground=true;thread.Name="Panel light dismiss";thread.Start();
            ready.WaitOne(1000);
        }
        internal void Stop()
        {
            if(thread==null)return;
            PostThreadMessage(threadId,0x0012,IntPtr.Zero,IntPtr.Zero); // WM_QUIT
            thread=null;
        }
        public void Dispose(){Stop();}
        IntPtr Hook(int code,IntPtr wp,IntPtr lp)
        {
            if(code>=0){
                int m=wp.ToInt32();
                if(m==0x0201 || m==0x0204 || m==0x0207 || m==0x020B){ // left, right, middle, x button down
                    var info=(LowLevelMouse)Marshal.PtrToStructure(lp,typeof(LowLevelMouse));
                    try{pressed(info.x,info.y);}catch(Exception){}
                }
            }
            return CallNextHookEx(IntPtr.Zero,code,wp,lp);
        }
        // True when the top-level window under the point belongs to this process (the panel, its
        // context menus, tooltips, a dragged icon, the blur host behind it).
        internal static bool OwnWindowAt(int x,int y)
        {
            var w=WindowFromPoint(new NativePoint{x=x,y=y});
            if(w==IntPtr.Zero)return false;
            var root=GetAncestor(w,2);if(root==IntPtr.Zero)root=w;
            uint pid;GetWindowThreadProcessId(root,out pid);
            return pid==(uint)System.Diagnostics.Process.GetCurrentProcess().Id;
        }
        // The press that closed a panel also reaches its launcher, which then asks to toggle it.
        // That toggle must not reopen the panel the user just dismissed by pressing the button.
        internal static bool SameLaunch(int dismissedAt,int dismissX,int dismissY,int now,int anchorX,int anchorY,double scale)
        {
            if(dismissedAt==0 || unchecked(now-dismissedAt)>700 || unchecked(now-dismissedAt)<0)return false;
            double reach=140*Math.Max(1,scale);
            return Math.Abs(dismissX-anchorX)<=reach && Math.Abs(dismissY-anchorY)<=reach;
        }
        delegate IntPtr HookProc(int code,IntPtr wp,IntPtr lp);
        [StructLayout(LayoutKind.Sequential)]struct LowLevelMouse{public int x,y;public uint data,flags,time;public IntPtr extra;}
        [StructLayout(LayoutKind.Sequential)]struct NativePoint{public int x,y;}
        [StructLayout(LayoutKind.Sequential)]struct NativeMessage{public IntPtr hwnd;public uint message;public IntPtr wp,lp;public uint time;public int x,y;}
        [DllImport("user32.dll",SetLastError=true)]static extern IntPtr SetWindowsHookEx(int id,HookProc proc,IntPtr module,uint thread);
        [DllImport("user32.dll")]static extern bool UnhookWindowsHookEx(IntPtr hook);
        [DllImport("user32.dll")]static extern IntPtr CallNextHookEx(IntPtr hook,int code,IntPtr wp,IntPtr lp);
        [DllImport("kernel32.dll",CharSet=CharSet.Unicode)]static extern IntPtr GetModuleHandle(string name);
        [DllImport("kernel32.dll")]static extern uint GetCurrentThreadId();
        [DllImport("user32.dll")]static extern int GetMessage(out NativeMessage m,IntPtr w,uint min,uint max);
        [DllImport("user32.dll")]static extern bool PeekMessage(out NativeMessage m,IntPtr w,uint min,uint max,uint remove);
        [DllImport("user32.dll")]static extern bool PostThreadMessage(uint thread,int msg,IntPtr wp,IntPtr lp);
        [DllImport("user32.dll")]static extern IntPtr WindowFromPoint(NativePoint p);
        [DllImport("user32.dll")]static extern IntPtr GetAncestor(IntPtr w,uint flags);
        [DllImport("user32.dll")]static extern uint GetWindowThreadProcessId(IntPtr w,out uint process);
    }

    internal static class PanelSupportTests
    {
        static void Check(bool value,string failure){if(!value)throw new InvalidOperationException(failure);}
        internal static void Run(string dir)
        {
            // Profile reads allow a concurrent replace (FILE_SHARE_DELETE) and survive a held writer.
            string profile=Path.Combine(dir,"layout.json");
            File.WriteAllText(profile,"{\"theme\":{\"panel\":\"#202020\",\"radius\":15},\"shellPanels\":{\"start\":{\"host\":\"studio\",\"width\":500}},\"widgets\":[1]}");
            using(var held=new FileStream(profile,FileMode.Open,FileAccess.Read,FileShare.ReadWrite|FileShare.Delete)){
                Check(ProfileFile.ReadShared(profile).Contains("#202020"),"Profiles must be readable while another reader holds them.");
            }
            using(new FileStream(profile,FileMode.Open,FileAccess.Read,FileShare.ReadWrite|FileShare.Delete)){
                string next=profile+".next";File.WriteAllText(next,"{\"theme\":{\"radius\":15,\"panel\":\"#202020\"},\"shellPanels\":{\"start\":{\"width\":500,\"host\":\"studio\"}},\"widgets\":[2,3]}");
                File.Replace(next,profile,null);
            }
            // Only panel-relevant changes restart a resident panel; key order is irrelevant.
            var a=new JavaScriptSerializer().Deserialize<Json>("{\"theme\":{\"panel\":\"#202020\",\"radius\":15},\"shellPanels\":{\"start\":{\"host\":\"studio\",\"width\":500}},\"widgets\":[1]}");
            var b=ProfileFile.Load(profile);
            Check(ProfileFile.PanelSignature(a,"start")==ProfileFile.PanelSignature(b,"start"),"A widget edit must not restart the Start menu.");
            ((Json)((Json)b["shellPanels"])["start"])["width"]=520;
            Check(ProfileFile.PanelSignature(a,"start")!=ProfileFile.PanelSignature(b,"start"),"A Start menu edit must restart it.");
            Check(ProfileFile.PanelSignature(a,"control")==ProfileFile.PanelSignature(b,"control"),"A Start menu edit must not restart the control center.");
            b["animations"]=false;
            Check(ProfileFile.PanelSignature(a,"control")!=ProfileFile.PanelSignature(b,"control"),"Turning animations off must restyle every panel.");
            // Crash log: appends, rotates past 512 KB, never throws.
            string log=Path.Combine(dir,"logs","panels.log");
            CrashLog.Write(log,"test",new InvalidOperationException("boom"));
            Check(File.ReadAllText(log).Contains("boom"),"Errors must be written to the panel log.");
            File.AppendAllText(log,new string('x',(int)CrashLog.RotateAt+10));
            CrashLog.Write(log,"after rotation",null);
            Check(File.Exists(log+".1") && new FileInfo(log).Length<4096,"The panel log must rotate.");
            CrashLog.Write(Path.Combine(dir,"missing-folder","x.log").Replace("missing-folder","bad|name"),"ignored",null); // an invalid path must not throw
            int t=100000;
            Check(!CrashLog.TooMany(t) && !CrashLog.TooMany(t+1) && !CrashLog.TooMany(t+2) && !CrashLog.TooMany(t+3) && CrashLog.TooMany(t+4),"Five UI errors in a minute end the process.");
            Check(!CrashLog.TooMany(t+200000),"Old errors must not count towards a crash loop.");
            // Text size.
            Check(TextScale.Clamp(50)==1 && TextScale.Clamp(150)==1.5 && TextScale.Clamp(400)==2.25,"Text size must stay within Windows' 100-225%.");
            var text=new TextBlock{FontSize=12};var icon=new TextBlock{FontSize=16,FontFamily=new FontFamily("Segoe Fluent Icons, Segoe MDL2 Assets")};
            var inherit=new TextBlock();
            TextScale.Apply(text,1.5);TextScale.Apply(text,1.5);TextScale.Apply(icon,1.5);TextScale.Apply(inherit,1.5);
            Check(Math.Abs(text.FontSize-18)<.01 && Math.Abs(icon.FontSize-16)<.01 && inherit.ReadLocalValue(TextBlock.FontSizeProperty)==DependencyProperty.UnsetValue,
                "Text size scales explicit text once and leaves icons and inherited sizes alone.");
            // Transparency effects off: opaque, no blur.
            var material=new Json{{"backgroundOpacity",50},{"backdropBlur",true}};
            var opaque=SystemLook.Material(material,false,false);
            Check((int)opaque["backgroundOpacity"]==100 && !(bool)opaque["backdropBlur"] && (int)material["backgroundOpacity"]==50,"Transparency effects off must make panels opaque.");
            Check(SystemLook.Material(material,true,false)==material && (int)SystemLook.Material(material,true,true)["backgroundOpacity"]==100,"High contrast panels are opaque.");
            Check(SystemLook.Signature().Split('|').Length==3,"System look signature.");
            // Light dismiss: the launcher's own toggle right after a dismissing press does not reopen.
            Check(OutsideClick.SameLaunch(1000,500,1530,1300,505,1540,1),"The launcher press that dismissed a panel must not reopen it.");
            Check(!OutsideClick.SameLaunch(1000,500,1530,2000,505,1540,1),"A later press on the launcher opens the panel again.");
            Check(!OutsideClick.SameLaunch(1000,100,100,1200,2500,1540,1),"Another launcher opens the panel.");
            Check(!OutsideClick.SameLaunch(0,0,0,100,0,0,1),"No dismissal yet.");
            using(var watch=new OutsideClick((x,y)=>{})){watch.Start();Check(watch.Running,"The light-dismiss watcher must start.");watch.Stop();Check(!watch.Running,"And stop.");}
            Console.WriteLine("PASS   profile sharing/signature, crash log, text size, transparency, light dismiss");
        }
    }
}
