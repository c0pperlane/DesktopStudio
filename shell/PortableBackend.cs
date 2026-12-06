using System;
using System.Collections;
using System.Collections.Generic;
using System.Diagnostics;
using System.IO;
using System.Linq;
using System.Net;
using System.Security.Cryptography;
using System.Threading;

namespace DesktopStudio.Shell
{
    // Fetch upstream binaries directly when this optional feature is enabled.
    // Only this package and these pinned shell styling modules are managed here.
    static class PortableBackend
    {
        internal const string Version="2.0.0-alpha.8";
        internal const string Mod="windows-11-taskbar-styler";
        internal const string ModVersion="1.11.2";
        internal const string StartMod="windows-11-start-menu-styler", NotificationMod="windows-11-notification-center-styler";
        internal static readonly Dictionary<string,string> Versions=new Dictionary<string,string>{
            {Mod,ModVersion},{StartMod,"1.8"},{NotificationMod,"1.8"}
        };
        const string Asset="https://github.com/ramensoftware/windhawk/releases/download/2.0.0-alpha.8/windhawk_setup.exe";
        const string Digest="7327471e2d93a8c58481321cce546632adb146cf125d17d7144d0e7d2a064967";
        public static string Root {get{return Path.Combine(Data.Root,"shell-backend");}}
        public static string Cli {get{return Path.Combine(Root,"windhawk-cli.exe");}}
        static string Owner {get{return Path.Combine(Root,"desktopstudio.owner");}}
        public static bool Owned {get{return File.Exists(Owner) && File.ReadAllText(Owner).Trim()==Version;}}
        static void OtherInstallation()
        {
            string own=Path.Combine(Root,"windhawk.exe");
            foreach(var p in Process.GetProcessesByName("windhawk"))
            using(p)
            {
                string executable;
                try{executable=p.MainModule.FileName;}
                catch(InvalidOperationException){continue;}
                catch(System.ComponentModel.Win32Exception){throw new InvalidOperationException("Another Windhawk installation is active. Close it before using Studio's portable backend.");}
                if(!String.Equals(executable,own,StringComparison.OrdinalIgnoreCase))
                    throw new InvalidOperationException("A different Windhawk installation is active. Close it before using Studio's portable backend.");
            }
        }
        public static bool Ready()
        {
            return File.Exists(Cli) && Owned && FileVersionInfo.GetVersionInfo(Cli).ProductVersion==Version;
        }
        static void CheckPortable()
        {
            if(!Ready())throw new InvalidOperationException("The pinned portable Windhawk backend is unavailable.");
            string cfg=Path.Combine(Root,"windhawk.ini");
            if(!File.Exists(cfg) || !File.ReadLines(cfg).Any(l=>String.Equals(l.Trim(),"Portable=1",StringComparison.OrdinalIgnoreCase)))
                throw new InvalidOperationException("The backend did not confirm portable mode.");
        }
        static bool CheckModules(Styler backend,out bool enabled,out bool anyEnabled)
        {
            var data=backend.Call("mod list",null);
            object raw;if(!data.TryGetValue("mods",out raw) || !(raw is IEnumerable))throw new InvalidDataException("Invalid Windhawk module list.");
            bool found=false;enabled=false;anyEnabled=false;
            foreach(var item in (IEnumerable)raw)
            {
                var row=item as Dictionary<string,object>;
                string version,id=Data.Text(row,"id");
                if(row==null || !Versions.TryGetValue(id,out version) || Data.Text(row,"version")!=version)
                    throw new InvalidOperationException("The portable backend contains another module or version. Studio left it unchanged.");
                bool running=Object.Equals(row["enabled"],true);anyEnabled|=running;
                if(id==backend.Mod){found=true;enabled=running;}
            }
            return found;
        }
        static void GetInstaller(string target)
        {
            // .NET Framework 4 apps without a target-framework opt-in default to TLS 1.0/1.1, which GitHub
            // refuses ("Could not create SSL/TLS secure channel"). Allow TLS 1.2 and 1.3 explicitly.
            ServicePointManager.SecurityProtocol|=SecurityProtocolType.Tls12|(SecurityProtocolType)12288;
            var request=(HttpWebRequest)WebRequest.Create(Asset);request.Timeout=20000;request.ReadWriteTimeout=20000;
            request.UserAgent="DesktopStudio/1.0 portable backend";
            using(var response=request.GetResponse())
            using(var input=response.GetResponseStream())
            using(var output=new FileStream(target,FileMode.CreateNew,FileAccess.Write,FileShare.None))
            {
                var buf=new byte[65536];int n;long count=0;
                while((n=input.Read(buf,0,buf.Length))>0)
                {count+=n;if(count>20*1024*1024)throw new InvalidDataException("Unexpected installer size.");output.Write(buf,0,n);}
            }
            using(var sha=SHA256.Create())using(var file=File.OpenRead(target))
            {
                string hash=BitConverter.ToString(sha.ComputeHash(file)).Replace("-","").ToLowerInvariant();
                if(hash!=Digest)throw new InvalidDataException("The downloaded release failed its SHA-256 check.");
            }
        }
        public static string Prepare(){return Prepare(Mod);}
        public static string Prepare(string module)
        {
            OtherInstallation();
            return Journal.WithLock<string>(journal=>{
                Directory.CreateDirectory(Root);
                if(!Owned)
                {
                    if(Directory.EnumerateFileSystemEntries(Root).Any())
                        throw new InvalidOperationException("The private backend directory already contains files. Studio requires its own directory.");
                    Data.Atomic(Owner,Version);
                }
                if(!Ready())
                {
                    string temp=Path.Combine(Path.GetTempPath(),"DesktopStudio-Windhawk-"+Guid.NewGuid().ToString("N")+".exe");
                    try
                    {
                        GetInstaller(temp);
                        // NSIS requires /D= as the final raw argument, including any spaces in the path.
                        using(var p=Process.Start(new ProcessStartInfo(temp,"/PORTABLE /S /D="+Root){UseShellExecute=false,CreateNoWindow=true}))
                        {
                            if(!p.WaitForExit(180000))throw new TimeoutException("Portable extraction is still running. Wait for setup to finish.");
                            if(p.ExitCode!=0)throw new InvalidOperationException("Portable extraction exited with "+p.ExitCode+".");
                        }
                    }
                    finally {try{if(File.Exists(temp))File.Delete(temp);}catch(IOException){}catch(UnauthorizedAccessException){}}
                }
                CheckPortable();
                var backend=new Styler(Cli,module);bool enabled,anyEnabled;
                if(!CheckModules(backend,out enabled,out anyEnabled))backend.Call("mod install "+module+" "+Versions[module]+" --disabled",null,150000);
                if(!CheckModules(backend,out enabled,out anyEnabled))throw new InvalidOperationException("The pinned "+module+" module is unavailable.");
                if(!anyEnabled)Stop();
                return "The selected styling module is ready.";
            });
        }
        public static bool Enabled(Styler backend)
        {
            CheckPortable();OtherInstallation();bool enabled,anyEnabled;
            if(!CheckModules(backend,out enabled,out anyEnabled))throw new InvalidOperationException("Set up the "+backend.Mod+" module before applying a style.");
            return enabled;
        }
        public static void SetEnabled(Styler backend,bool enabled)
        {
            bool old=Enabled(backend);
            if(old!=enabled)backend.Call("mod "+(enabled?"enable ":"disable ")+backend.Mod,null);
            if(enabled)
            {
                // -tray-only is the documented portable background mode. Windhawk's own
                // recovery controls stay available in the notification area.
                string exe=Path.Combine(Root,"windhawk.exe");
                using(var p=Process.Start(new ProcessStartInfo(exe,"-tray-only"){WorkingDirectory=Root,UseShellExecute=false})){}
            }
            if(Enabled(backend)!=enabled)throw new InvalidOperationException("Windhawk did not confirm the requested module state.");
            if(!enabled){
                bool active,any;
                CheckModules(backend,out active,out any);
                if(!any)Stop();
            }
        }
        public static void Remove()
        {
            if(!Directory.Exists(Root))return;
            Journal.WithLock<int>(j=>{
                string root=Path.GetFullPath(Root).TrimEnd(Path.DirectorySeparatorChar);
                string expected=Path.Combine(Path.GetFullPath(Data.Root),"shell-backend");
                if(!String.Equals(root,expected,StringComparison.OrdinalIgnoreCase) || !Owned)
                    throw new InvalidOperationException("The backend directory is outside Desktop Studio ownership.");
                if(j.originalStyle!=null || j.modules.Any(m=>String.Equals(m.Value.cli,Cli,StringComparison.OrdinalIgnoreCase)))throw new InvalidOperationException("Restore the Windows surface styles before removing the backend.");
                if(Ready())
                {
                    CheckPortable();OtherInstallation();bool enabled,anyEnabled;
                    CheckModules(new Styler(Cli),out enabled,out anyEnabled);
                    if(anyEnabled)throw new InvalidOperationException("A portable styling module is still enabled.");
                    Stop();
                }
                var pending=new Stack<DirectoryInfo>();pending.Push(new DirectoryInfo(root));
                while(pending.Count>0)
                {
                    var directory=pending.Pop();
                    if((directory.Attributes & FileAttributes.ReparsePoint)!=0)
                        throw new InvalidOperationException("The portable backend contains a linked directory and was preserved.");
                    foreach(var item in directory.EnumerateFileSystemInfos())
                    {
                        if((item.Attributes & FileAttributes.ReparsePoint)!=0)
                            throw new InvalidOperationException("The portable backend contains linked files and was preserved.");
                        var child=item as DirectoryInfo;if(child!=null)pending.Push(child);
                    }
                }
                Directory.Delete(root,true);
                return 0;
            });
        }
        public static void Stop()
        {
            if(!Ready())return;
            OtherInstallation();
            foreach(var p in Process.GetProcessesByName("windhawk"))
            using(p)
            {
                try
                {
                    string exe=Path.Combine(Root,"windhawk.exe");
                    if(!String.Equals(p.MainModule.FileName,exe,StringComparison.OrdinalIgnoreCase))continue;
                    using(var stop=Process.Start(new ProcessStartInfo(exe,"-exit -wait"){WorkingDirectory=Root,UseShellExecute=false,CreateNoWindow=true}))
                    {if(!stop.WaitForExit(10000) || stop.ExitCode!=0)throw new InvalidOperationException("The portable backend is still running.");}
                    return;
                }catch(InvalidOperationException){if(!p.HasExited)throw;}
            }
        }
    }
}

