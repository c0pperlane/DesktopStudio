using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.Globalization;
using System.IO;
using System.Linq;
using System.Runtime.InteropServices;
using System.Text;
using System.Threading;
using System.Web.Script.Serialization;

namespace DesktopStudio.Shell
{
    static class Data
    {
        public static readonly JavaScriptSerializer Json = new JavaScriptSerializer { MaxJsonLength=4*1024*1024 };
        public static readonly string Root = Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData),"DesktopStudio");
        public static void Atomic(string path,string value)
        {
            Directory.CreateDirectory(Path.GetDirectoryName(path));
            string tmp=path+"."+Guid.NewGuid().ToString("N")+".tmp";
            File.WriteAllText(tmp,value,new UTF8Encoding(false));
            try{ if(File.Exists(path))File.Replace(tmp,path,null);else File.Move(tmp,path); }
            finally{if(File.Exists(tmp))File.Delete(tmp);}
        }
        public static Dictionary<string,object> Read(string path)
        {
            using(var f=new FileStream(path,FileMode.Open,FileAccess.Read,FileShare.ReadWrite|FileShare.Delete))
            using(var r=new StreamReader(f)) return Json.Deserialize<Dictionary<string,object>>(r.ReadToEnd());
        }
        public static string Text(Dictionary<string,object> d,string key)
        {object result;return d!=null && d.TryGetValue(key,out result) && result!=null ? Convert.ToString(result,CultureInfo.InvariantCulture) : "";}
    }

    static class WindowsBar
    {
        [StructLayout(LayoutKind.Sequential)]
        struct Appbar {public uint size;public IntPtr hwnd;public uint callback,edge;public int left,top,right,bottom;public IntPtr flags;}
        [DllImport("shell32.dll")]static extern UIntPtr SHAppBarMessage(uint message,ref Appbar data);
        [DllImport("user32.dll",CharSet=CharSet.Unicode)]static extern IntPtr FindWindow(string name,string title);
        static Appbar Init()
        {
            var a=new Appbar{size=(uint)Marshal.SizeOf(typeof(Appbar)),hwnd=FindWindow("Shell_TrayWnd",null)};
            if(a.hwnd==IntPtr.Zero)throw new InvalidOperationException("Explorer's taskbar is unavailable in this session.");
            return a;
        }
        static long Flags(){var a=Init();return (long)SHAppBarMessage(4,ref a).ToUInt64();}
        public static bool AutoHide {get{return (Flags()&1)!=0;}}
        public static void Set(bool hidden)
        {
            var a=Init();long flags=Flags();a.flags=new IntPtr(hidden ? flags|1 : flags&~1L);
            SHAppBarMessage(10,ref a);
            if(AutoHide!=hidden)throw new InvalidOperationException("Windows did not accept the auto-hide change.");
        }
    }

    class Styler
    {
        internal readonly string Mod;
        public static string FindCli()
        {
            string app=AppDomain.CurrentDomain.BaseDirectory,installed=Environment.GetFolderPath(Environment.SpecialFolder.ProgramFiles);
            if(PortableBackend.Ready())return PortableBackend.Cli;
            return new[]{Path.Combine(app,"shell-backend","windhawk-cli.exe"),Path.Combine(installed,"Windhawk","windhawk-cli.exe")}.FirstOrDefault(File.Exists);
        }
        internal readonly string cli;
        public Styler(string cli,string module=PortableBackend.Mod){
            if(cli==null)throw new InvalidOperationException("The Windhawk settings backend is unavailable.");
            if(!PortableBackend.Versions.ContainsKey(module))throw new ArgumentException("Unknown shell styling module.");
            this.cli=cli;Mod=module;
        }
        public bool Private {get{return String.Equals(cli,PortableBackend.Cli,StringComparison.OrdinalIgnoreCase);}}
        internal Dictionary<string,object> Call(string args,string input,int timeout=18000)
        {
            var start=new ProcessStartInfo(cli,"--app-root \""+Path.GetDirectoryName(cli)+"\" --json "+args){
                WorkingDirectory=Path.GetDirectoryName(cli),UseShellExecute=false,CreateNoWindow=true,
                RedirectStandardOutput=true,RedirectStandardError=true,RedirectStandardInput=true,
                StandardOutputEncoding=Encoding.UTF8,StandardErrorEncoding=Encoding.UTF8
            };
            using(var p=Process.Start(start))
            {
                var output=p.StandardOutput.ReadToEndAsync();var errors=p.StandardError.ReadToEndAsync();
                if(input!=null){var bytes=new UTF8Encoding(false).GetBytes(input);p.StandardInput.BaseStream.Write(bytes,0,bytes.Length);}
                p.StandardInput.Close();
                if(!p.WaitForExit(timeout)){p.Kill();throw new TimeoutException("Windhawk's settings interface timed out.");}
                var result=Data.Json.Deserialize<Dictionary<string,object>>(output.GetAwaiter().GetResult());
                if(result==null || p.ExitCode!=0 || !Object.Equals(result["success"],true))
                {
                    var detail=result!=null && result.ContainsKey("error") ? result["error"] as Dictionary<string,object> : null;
                    string message=Data.Text(detail,"message");if(message.Length==0)message=errors.GetAwaiter().GetResult().Trim();
                    throw new InvalidOperationException("Windhawk settings unavailable. "+message);
                }
                return (Dictionary<string,object>)result["data"];
            }
        }
        public Dictionary<string,object> Read()
        {
            var data=Call("mod settings get "+Mod,null);
            if(Data.Text(data,"id")!=Mod || !data.ContainsKey("settings"))throw new InvalidDataException("Unexpected settings response.");
            return (Dictionary<string,object>)data["settings"];
        }
        public bool Enabled(){
            if(Private)return PortableBackend.Enabled(this);
            var raw=Call("mod list",null);
            var rows=raw.ContainsKey("mods")?raw["mods"] as System.Collections.IEnumerable:null;
            if(rows!=null)foreach(var value in rows){
                var row=value as Dictionary<string,object>;
                if(Data.Text(row,"id")==Mod && row.ContainsKey("enabled"))return Object.Equals(row["enabled"],true);
            }
            throw new InvalidOperationException("Install "+Mod+" in your Windhawk installation.");
        }
        public void Enable(bool enable){
            if(Private){PortableBackend.SetEnabled(this,enable);return;}
            if(Enabled()!=enable)Call("mod "+(enable?"enable ":"disable ")+Mod,null);
            if(Enabled()!=enable)throw new InvalidOperationException("Windhawk did not confirm the module state.");
        }
        public void Write(Dictionary<string,object> settings,bool dryRun)
        {Call("mod settings write "+Mod+" -"+(dryRun ? " --dry-run":""),Data.Json.Serialize(settings));}
    }

    static class Presets
    {
        internal sealed class Appearance
        {
            internal readonly string fill,border,alpha;
            internal readonly int radius,gap,stroke;
            internal Appearance(string fill,string border,int radius,int gap,string alpha="FF",int stroke=1)
            {this.fill=fill;this.border=border;this.radius=radius;this.gap=gap;this.alpha=alpha;this.stroke=stroke;}
        }
        public static readonly string[] Names={"Midnight","Orbit","Inkline","Smoke","Floating Islands","Flat Charcoal","Minimal Windows"};
        static readonly Dictionary<string,Appearance> appearances=new Dictionary<string,Appearance>{
            {"Midnight",new Appearance("#161616","#454545",22,6)},
            {"Orbit",new Appearance("#28242A","#4B444D",30,6)},
            {"Inkline",new Appearance("#0F0F0F","#777773",14,4,"FF",2)},
            {"Smoke",new Appearance("#1A1918","#57534F",24,7,"CE")},
            {"Floating Islands",new Appearance("#202020","#404040",4,0)},
            {"Flat Charcoal",new Appearance("#202020","#404040",0,0)},
            {"Minimal Windows",new Appearance("#202020","#404040",0,0)}
        };
        public static Appearance Defaults(string style)
        {Appearance a;if(!appearances.TryGetValue(style,out a))throw new ArgumentException("Unknown taskbar preset.");return a;}
        public static Dictionary<string,object> Get(string style)
        {var a=Defaults(style);return Get(style,a.fill,a.border,a.radius,a.gap,true);}
        public static Dictionary<string,object> Get(string style,string fill,string edge,int radius,int gap,bool through,bool attachBottom=false)
        {
            if(!System.Text.RegularExpressions.Regex.IsMatch(fill??"",@"^#[0-9A-Fa-f]{6}$") || !System.Text.RegularExpressions.Regex.IsMatch(edge??"",@"^#[0-9A-Fa-f]{6}$") || radius<0 || radius>64 || gap<0 || gap>12)throw new ArgumentException("Invalid taskbar appearance.");
            var a=Defaults(style);
            if(style=="Minimal Windows")return new Dictionary<string,object>{{"theme",""},{"clickThroughTaskbar",0}};
            if(style=="Flat Charcoal")return new Dictionary<string,object>{
                {"theme",""},{"clickThroughTaskbar",0},
                {"controlStyles[0].target","Taskbar.TaskbarFrame > Grid#RootGrid > Taskbar.TaskbarBackground > Grid > Rectangle#BackgroundFill"},
                {"controlStyles[0].styles[0]","Fill=#FF"+fill.Substring(1)},
                {"controlStyles[1].target","Rectangle#BackgroundStroke"},
                {"controlStyles[1].styles[0]","Fill=#FF"+edge.Substring(1)}
            };
            string corners=radius.ToString(CultureInfo.InvariantCulture),stroke=a.stroke.ToString(CultureInfo.InvariantCulture);
            if(attachBottom){corners=corners+","+corners+",0,0";stroke=stroke+","+stroke+","+stroke+",0";}
            return new Dictionary<string,object>{
                {"theme","DockLike"},{"clickThroughTaskbar",through?1:0},
                {"styleConstants[0]","DockBackground=<SolidColorBrush Color=\"#"+a.alpha+fill.Substring(1)+"\" />"},
                {"styleConstants[1]","DockTopGap="+gap.ToString(CultureInfo.InvariantCulture)},
                {"styleConstants[2]","DockBottomGap="+(attachBottom?"0":gap.ToString(CultureInfo.InvariantCulture))},
                {"controlStyles[0].target","Taskbar.TaskbarFrame > Grid#RootGrid > Taskbar.TaskbarBackground > Grid"},
                {"controlStyles[0].styles[0]","CornerRadius="+corners},
                {"controlStyles[0].styles[1]","BorderThickness="+stroke},
                {"controlStyles[0].styles[2]","BorderBrush=#FF"+edge.Substring(1)},
                {"controlStyles[1].target","StackPanel#SystemTrayFrameGrid, Grid#SystemTrayFrameGrid"},
                {"controlStyles[1].styles[0]","CornerRadius="+corners},
                {"controlStyles[1].styles[1]","BorderThickness="+stroke},
                {"controlStyles[1].styles[2]","BorderBrush=#FF"+edge.Substring(1)}
            };
        }
        public static Dictionary<string,object> Combine(Dictionary<string,object> previous,Dictionary<string,object> preset)
        {
            var result=new Dictionary<string,object>(previous);
            foreach(string key in previous.Keys)
                if(key.StartsWith("controlStyles[") || key.StartsWith("styleConstants[") || key=="clickThroughTaskbar")result.Remove(key);
            foreach(var item in preset)result[item.Key]=item.Value;
            return result;
        }
        public static Dictionary<string,object> Export(Dictionary<string,object> appearance)
        {
            // Required scalar defaults from the pinned Taskbar Styler 1.11.2 schema.
            var defaults=new Dictionary<string,object>{{"theme",""},{"clickThroughTaskbar",0},{"xamlDiagnosticsHandling","alert"},{"themeResourceVariables[0]",""}};
            return Combine(defaults,appearance);
        }
        public static bool Same(Dictionary<string,object> left,Dictionary<string,object> right)
        {
            if(left.Count!=right.Count)return false;
            foreach(var item in left)
            {
                object value;if(!right.TryGetValue(item.Key,out value))return false;
                if(Object.Equals(item.Value,value))continue;
                // Portable Windhawk stores this declared boolean in an INI and reads
                // it back as the string "0" or "1". Its registry backend returns a number.
                if(item.Key=="clickThroughTaskbar"){
                    string flag=Data.Text(left,item.Key);
                    if((flag=="0" || flag=="1") && flag==Data.Text(right,item.Key))continue;
                }
                return false;
            }
            return true;
        }
    }

    sealed partial class Journal
    {
        public bool? originalEnabled{get;set;} public bool savedPrivate{get;set;} public bool? originalHide{get;set;} public bool? appliedHide{get;set;}
        public Dictionary<string,object> originalStyle{get;set;}public Dictionary<string,object> appliedStyle{get;set;}
        static string PathName {get{return Path.Combine(Data.Root,"shell-recovery.json");}}
        public static Journal Read()
        {return File.Exists(PathName) ? Data.Json.Deserialize<Journal>(File.ReadAllText(PathName)) : new Journal();}
        public void Save()
        {
            if(originalHide.HasValue || originalStyle!=null || modules.Count>0)Data.Atomic(PathName,Data.Json.Serialize(this));
            else if(File.Exists(PathName))File.Delete(PathName);
        }
        public static T WithLock<T>(Func<Journal,T> work)
        {
            Directory.CreateDirectory(Data.Root);
            using(var handle=new FileStream(Path.Combine(Data.Root,"shell-recovery.lock"),FileMode.OpenOrCreate,FileAccess.ReadWrite,FileShare.None))
                return work(Read());
        }
        public static void SetHide(bool hide)
        {
            WithLock<int>(j=>{
                bool old=WindowsBar.AutoHide;if(old==hide)return 0;
                if(!j.originalHide.HasValue)j.originalHide=old;
                j.appliedHide=hide;j.Save();WindowsBar.Set(hide);return 0;
            });
        }
        public static void SetStyle(Dictionary<string,object> preset)
        {
            WithLock<int>(j=>{j.ChangeModule("taskbar",preset);return 0;});
        }
        public static string Restore()
        {
            if(!File.Exists(PathName))return "There are no saved Windows surface changes to restore.";
            return WithLock<string>(j=>{
                if(j.originalHide.HasValue)
                {
                    if(j.appliedHide==WindowsBar.AutoHide)WindowsBar.Set(j.originalHide.Value);
                    j.originalHide=j.appliedHide=null; j.Save();
                }
                j.MigrateTaskbar();
                foreach(var id in j.modules.Keys.ToArray())j.RestoreModule(id);
                return "Previous Windows surface settings restored.";
            });
        }
    }
}

