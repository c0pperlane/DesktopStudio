using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.Globalization;
using System.IO;
using System.IO.Compression;
using System.Linq;
using System.Reflection;
using System.Runtime.InteropServices;
using System.Security.Cryptography.X509Certificates;
using System.Text;
using System.Threading;
using System.Windows.Forms;
using Microsoft.Win32;
using Microsoft.Win32.SafeHandles;

static class Setup
{
    // End-to-end tests redirect every file and registry location into a scratch area, and record
    // process launches, notices and tool runs in <TestRoot>\actions.txt instead of performing them.
    static readonly string TestRoot=Environment.GetEnvironmentVariable("DESKTOPSTUDIO_SETUP_TEST_ROOT");
    // Each test root gets its own registry area, so parallel self-tests never share state.
    static readonly string RegistryRoot=TestRoot==null?"":TestRegistryRoot(TestRoot);
    static readonly string Product=TestRoot!=null?Path.Combine(TestRoot,"Programs","DesktopStudio"):Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData),"Programs","DesktopStudio");
    static readonly string Apps=TestRoot!=null?Path.Combine(TestRoot,"Start Menu","Desktop Studio"):Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.StartMenu),"Programs","Desktop Studio");
    static readonly string Source=Assembly.GetExecutingAssembly().Location;
    static readonly string RegistryPath=RegistryRoot+@"Software\Microsoft\Windows\CurrentVersion\Uninstall\DesktopStudio";
    const string Marker=".desktop-studio-install";
    static readonly StringComparer Paths=StringComparer.OrdinalIgnoreCase;
    static readonly string[] Shortcuts={"Desktop Studio.lnk","Restore Windows taskbar.lnk"};
    static readonly string[] RegistryValues={"DisplayName","DisplayVersion","Publisher","InstallLocation","DisplayIcon","UninstallString"};
    // Sign-in startup. Task Manager lists Run entries under Startup apps and records its own enable
    // or disable choice under StartupApproved, which an update leaves alone.
    static readonly string RunPath=RegistryRoot+@"Software\Microsoft\Windows\CurrentVersion\Run";
    static readonly string ApprovedPath=RegistryRoot+@"Software\Microsoft\Windows\CurrentVersion\Explorer\StartupApproved\Run";
    const string RunName="Desktop Studio";
    // Sign-in startup is a shortcut in the user's Startup folder: Task Manager (26H2) did not list
    // the Run entry under Startup apps, but always lists Startup folder shortcuts. Its enable or
    // disable choice is kept under StartupApproved\StartupFolder by the shortcut's file name.
    static readonly string StartupFolder=TestRoot!=null?Path.Combine(TestRoot,"Startup"):Environment.GetFolderPath(Environment.SpecialFolder.Startup);
    const string StartupLink="Desktop Studio.lnk";
    static readonly string FolderApprovedPath=RegistryRoot+@"Software\Microsoft\Windows\CurrentVersion\Explorer\StartupApproved\StartupFolder";
    static readonly string SettingsPath=RegistryRoot+@"Software\DesktopStudio";
    // Every value Setup keeps under SettingsPath; uninstall removes them all.
    static readonly string[] SettingNames={"UpdateSource","LastUpdateCheck","LastUpdateFailure","SkippedVersion"};
    static readonly string TempRoot=TestRoot!=null?Path.Combine(TestRoot,"Temp"):Path.GetTempPath();
    // One generation of the previous installation, kept for rollback.
    static readonly string PreviousFolder=Product+".previous";
    static readonly string LogFile=Path.Combine(TestRoot!=null?Path.Combine(TestRoot,"logs"):
        Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData),"DesktopStudio","logs"),"setup.log");
    static readonly string UpdaterMutex=@"Local\DesktopStudio.Updater"+(TestRoot==null?"":"."+RegistryRoot.Replace('\\','_'));
    // Periodic checks run every 6 h from the runtime; the throttle is shorter so a tick is never skipped.
    static readonly TimeSpan CheckInterval=TimeSpan.FromHours(5.5);
    static readonly TimeSpan FailureBackoff=TimeSpan.FromMinutes(15);
    static readonly TimeSpan IdleNeeded=TimeSpan.FromMinutes(10);
    static readonly TimeSpan IdleWaitLimit=TimeSpan.FromHours(5);
    const int HealthSeconds=60;
    const long LogLimit=512*1024;
    const int LogGenerations=3;
    // The installer that was run, before any temporary maintenance copy. Updates are checked there.
    static string Origin=Source;
    internal static string TestRegistryRoot(string root)
    {
        using(var sha=System.Security.Cryptography.SHA256.Create()){
            byte[] h=sha.ComputeHash(Encoding.UTF8.GetBytes(Path.GetFullPath(root).TrimEnd('\\').ToLowerInvariant()));
            return @"Software\DesktopStudioSetupTest\"+BitConverter.ToString(h,0,8).Replace("-","")+@"\";
        }
    }
    internal static string StartupCommand(string product){return "\""+Path.Combine(product,"Runtime.exe")+"\" --startup";}
    static Version ParseVersion(string text){Version v;return Version.TryParse((text??"").Trim(),out v)?v:null;}
    static Version PayloadVersion()
    {
        using(var data=Assembly.GetExecutingAssembly().GetManifestResourceStream("payload"))
        using(var zip=new ZipArchive(data,ZipArchiveMode.Read)){
            var entry=zip.GetEntry("version.txt");
            if(entry==null)return null;
            using(var reader=new StreamReader(entry.Open()))return ParseVersion(reader.ReadToEnd());
        }
    }
    static Version InstalledVersion()
    {
        string file=Own(Product,"version.txt");
        try{return File.Exists(file)?ParseVersion(File.ReadAllText(file)):null;}catch(IOException){return null;}
    }
    internal static bool Newer(Version candidate,Version installed){return candidate!=null && (installed==null || candidate>installed);}

    // ---------------------------------------------------------------- logging
    static readonly object LogGate=new object();
    static void Log(string message){try{WriteLog(LogFile,message,LogLimit);}catch(Exception){}}
    internal static void WriteLog(string file,string message,long limit)
    {
        lock(LogGate){
            Directory.CreateDirectory(Path.GetDirectoryName(file));
            try{var info=new FileInfo(file);if(info.Exists&&info.Length>limit)RotateLog(file);}catch(IOException){}catch(UnauthorizedAccessException){}
            int pid;using(var me=Process.GetCurrentProcess())pid=me.Id;
            string line=DateTime.Now.ToString("yyyy-MM-dd HH:mm:ss.fff",CultureInfo.InvariantCulture)+" ["+pid+"] "+
                (message??"").Replace("\r\n","\n").Replace("\n",Environment.NewLine+"    ")+Environment.NewLine;
            byte[] bytes=new UTF8Encoding(false).GetBytes(line);
            for(int attempt=0;;attempt++){
                try{using(var s=new FileStream(file,FileMode.Append,FileAccess.Write,FileShare.ReadWrite|FileShare.Delete))s.Write(bytes,0,bytes.Length);return;}
                catch(IOException){if(attempt>=4)throw;Thread.Sleep(50);}
            }
        }
    }
    static void RotateLog(string file)
    {
        string oldest=file+"."+(LogGenerations-1);
        if(File.Exists(oldest))File.Delete(oldest);
        for(int i=LogGenerations-2;i>=1;i--){string s=file+"."+i;if(File.Exists(s))File.Move(s,file+"."+(i+1));}
        File.Move(file,file+".1");
    }
    static void Record(string line)
    {
        if(TestRoot==null)return;
        lock(LogGate)File.AppendAllText(Path.Combine(TestRoot,"actions.txt"),line+Environment.NewLine);
    }
    static bool Fixture(string name){return TestRoot!=null&&File.Exists(Path.Combine(TestRoot,name));}
    // An OK/Cancel question; in a TestRoot it is recorded and answered OK unless the "decline" fixture exists.
    static bool Confirm(string text)
    {
        if(TestRoot!=null){Record("confirm|"+text.Replace("\n"," "));return !Fixture("decline");}
        return MessageBox.Show(text,"Desktop Studio Setup",MessageBoxButtons.OKCancel,MessageBoxIcon.Information)==DialogResult.OK;
    }
    // --rollback asks first; --rollback --after-crash is started by the runtime's recovery helper when an
    // installed build that never stayed up two minutes crashed three times in ten minutes.
    internal static string RollbackPrompt(string kept,Version current,bool afterCrash)
    {
        if(!afterCrash)return "Go back to Desktop Studio "+kept+"? Its windows will close and start again.";
        return "Desktop Studio "+(current==null?"":current+" ")+"closed unexpectedly several times in a row, so its bars were not started again; Windows' taskbar is back.\n\n"+
               "Go back to Desktop Studio "+kept+", the version installed before the last update?";
    }

    // ---------------------------------------------------------------- files
    static FileAttributes? Attributes(string path)
    {
        try{return File.GetAttributes(path);}
        catch(FileNotFoundException){return null;}catch(DirectoryNotFoundException){return null;}
    }
    static void NoLink(string path)
    {
        var a=Attributes(path);if(a.HasValue&&(a.Value&FileAttributes.ReparsePoint)!=0)
            throw new IOException("This installer cannot change a linked path. Move it aside and retry: "+path);
    }
    static string Own(string root,string relative)
    {
        root=Path.GetFullPath(root);NoLink(root);
        string[] parts=(relative??"").Replace('/','\\').Split('\\');
        if(Path.IsPathRooted(relative)||parts.Any(p=>p.Length==0||p=="."||p==".."||p.IndexOfAny(Path.GetInvalidFileNameChars())>=0||p.EndsWith(".")||p.EndsWith(" ")))
            throw new InvalidDataException("Invalid package path: "+relative);
        string full=root;
        foreach(var part in parts){full=Path.Combine(full,part);NoLink(full);}
        return full;
    }
    static string[] Names(string root,IEnumerable<string> input)
    {
        var set=new HashSet<string>(Paths);
        foreach(var entry in input){
            string n=entry.Replace('/','\\');
            if(Paths.Equals(n,Marker)||!set.Add(n))throw new InvalidDataException("Invalid or repeated package entry: "+n);
            Own(root,n);
        }
        return set.OrderBy(x=>x,Paths).ToArray();
    }
    static string[] Extract(string root)
    {
        NoLink(root);Directory.CreateDirectory(root);
        using(var data=Assembly.GetExecutingAssembly().GetManifestResourceStream("payload"))
        using(var zip=new ZipArchive(data,ZipArchiveMode.Read)){
            var entries=zip.Entries.Where(e=>!String.IsNullOrEmpty(e.Name)).ToArray();
            string[] names=Names(root,entries.Select(e=>e.FullName));
            foreach(var e in entries){
                string path=Own(root,e.FullName);Directory.CreateDirectory(Path.GetDirectoryName(path));e.ExtractToFile(path,false);
            }
            return names;
        }
    }
    static void DeleteEmptyOwnedDirs(string root,IEnumerable<string> files)
    {
        NoLink(root);if(!Directory.Exists(root))return;
        var ancestors=new HashSet<string>(Paths);
        foreach(string name in files){
            string dir=Path.GetDirectoryName(Own(root,name));
            while(!Paths.Equals(dir,root)){ancestors.Add(dir);dir=Path.GetDirectoryName(dir);}
        }
        foreach(string dir in ancestors.OrderByDescending(x=>x.Length).Concat(new[]{root})){
            NoLink(dir);if(Directory.Exists(dir)&&!Directory.EnumerateFileSystemEntries(dir).Any())Directory.Delete(dir);
        }
    }
    // Only for private, unique directories created by this setup run, never for the installed product.
    static void DeletePrivate(string root)
    {
        NoLink(root);if(!Directory.Exists(root))return;
        foreach(string child in Directory.EnumerateFileSystemEntries(root)){
            NoLink(child);
            if(Directory.Exists(child))DeletePrivate(child);
            else{File.SetAttributes(child,FileAttributes.Normal);File.Delete(child);}
        }
        Directory.Delete(root);
    }
    // The kept previous version is deleted only when it carries Setup's ownership record.
    static void DeletePrevious(string folder)
    {
        NoLink(folder);if(!Directory.Exists(folder))return;
        if(!File.Exists(Path.Combine(folder,Marker))&&Directory.EnumerateFileSystemEntries(folder).Any())
            throw new IOException("Kept "+folder+": it is not a Desktop Studio backup.");
        DeletePrivate(folder);
    }
    static void ReplacePrevious(string backup,string target)
    {
        DeletePrevious(target);
        Directory.Move(backup,target);
    }
    static void WriteMarker(string root,string[] list)
    {
        if(list==null){File.Delete(Own(root,Marker));return;}
        string marker=Own(root,Marker),temp=Own(root,".marker-"+Guid.NewGuid().ToString("N"));
        try{File.WriteAllLines(temp,list);if(File.Exists(marker))File.Replace(temp,marker,null);else File.Move(temp,marker);}
        finally{if(File.Exists(temp))File.Delete(temp);}
    }
    static void WaitForFiles(string root,string[] names)
    {
        foreach(string n in names.Concat(new[]{Marker})){
            string file=Own(root,n);if(!File.Exists(file))continue;
            try{using(var f=new FileStream(file,FileMode.Open,FileAccess.Read,FileShare.None)){}}
            catch(IOException e){throw new IOException("Close the app using "+file+" and retry. The installed files have been kept.",e);}
        }
    }
    // On error the original marker and backed-up application files remain available until rollback fully succeeds.
    // After a successful update the backup becomes keepAs (one generation) when given, for rollback.
    static void Change(string root,string stage,string[] incoming,Action quiesce,Action register,Action restoreRegistration,Action beforeMovingFiles=null,Action<string> beforeCommit=null,string keepAs=null)
    {
        root=Path.GetFullPath(root);NoLink(root);
        bool uninstall=incoming==null;
        string marker=Own(root,Marker);
        if(!File.Exists(marker) && uninstall)return;
        string[] old=File.Exists(marker)?Names(root,File.ReadAllLines(marker)):null;
        string[] next=uninstall?new string[0]:Names(root,incoming);
        var owned=new HashSet<string>(old??new string[0],Paths);
        foreach(string n in next){
            string dest=Own(root,n);
            if(Directory.Exists(dest)||File.Exists(dest)&&!owned.Contains(n))throw new IOException("The new version would overwrite a user file: "+dest);
            if(!File.Exists(Own(stage,n)))throw new FileNotFoundException("A staged file is missing: "+n);
        }
        if(old!=null){quiesce();WaitForFiles(root,old);}
        if(beforeMovingFiles!=null)beforeMovingFiles();
        string backup=root+".previous-"+Guid.NewGuid().ToString("N");
        var moved=new List<string>();var placed=new List<string>();bool regAttempt=false,markerTouched=false,keepBackup=false,committed=false;
        Directory.CreateDirectory(backup);
        try{
            if(old!=null)File.Copy(marker,Own(backup,Marker));
            Directory.CreateDirectory(root);
            foreach(string n in owned){
                string installed=Own(root,n);if(!File.Exists(installed))continue;
                string copy=Own(backup,n);Directory.CreateDirectory(Path.GetDirectoryName(copy));
                File.Move(installed,copy);moved.Add(n);
            }
            foreach(string n in next){
                string dest=Own(root,n);Directory.CreateDirectory(Path.GetDirectoryName(dest));
                File.Move(Own(stage,n),dest);placed.Add(n);
            }
            WriteMarker(root,uninstall?null:next);markerTouched=true;
            regAttempt=true;register();
            if(beforeCommit!=null)beforeCommit(backup);
            committed=true;
        }catch(Exception failure){
            var errors=new List<string>();
            if(regAttempt)try{restoreRegistration();}catch(Exception e){errors.Add(e.Message);}
            foreach(string n in placed.AsEnumerable().Reverse())try{File.Delete(Own(root,n));}catch(Exception e){errors.Add(e.Message);}
            foreach(string n in moved)try{
                string dest=Own(root,n);Directory.CreateDirectory(Path.GetDirectoryName(dest));File.Copy(Own(backup,n),dest,false);
            }catch(Exception e){errors.Add(e.Message);}
            if(markerTouched)try{if(old!=null)File.Copy(Own(backup,Marker),marker,true);else File.Delete(marker);}catch(Exception e){errors.Add(e.Message);}
            if(errors.Count==0)try{DeleteEmptyOwnedDirs(root,next.Except(owned,Paths));}catch(IOException){}
            if(errors.Count>0){
                keepBackup=true;
                throw new IOException("Setup could not finish recovery. The previous files and ownership record are in "+backup+". "+String.Join(" ",errors),failure);
            }
            throw;
        }finally{
            if(!keepBackup){
                bool kept=false;
                if(committed&&keepAs!=null&&old!=null&&moved.Count>0){
                    try{ReplacePrevious(backup,keepAs);kept=true;}catch(Exception e){Log("Could not keep the previous version: "+e.Message);}
                }
                if(!kept)try{DeletePrivate(backup);}catch(IOException){}catch(UnauthorizedAccessException){}
            }
        }
        try{DeleteEmptyOwnedDirs(root,owned.Except(next,Paths));}catch(IOException){}
    }

    // ---------------------------------------------------------------- processes
    delegate bool WindowVisitor(IntPtr hwnd,IntPtr context);
    [DllImport("user32.dll")] static extern bool EnumWindows(WindowVisitor visitor,IntPtr context);
    [DllImport("user32.dll")] static extern uint GetWindowThreadProcessId(IntPtr hwnd,out uint processId);
    [DllImport("user32.dll",CharSet=CharSet.Unicode)] static extern int GetWindowText(IntPtr hwnd,StringBuilder text,int capacity);
    [DllImport("user32.dll",CharSet=CharSet.Unicode)] static extern uint RegisterWindowMessage(string name);
    [DllImport("user32.dll")] static extern bool PostMessage(IntPtr hwnd,uint message,IntPtr wParam,IntPtr lParam);
    [DllImport("shell32.dll",CharSet=CharSet.Unicode,SetLastError=true)] static extern IntPtr CommandLineToArgvW(string commandLine,out int count);
    [DllImport("kernel32.dll")] static extern IntPtr LocalFree(IntPtr memory);
    [StructLayout(LayoutKind.Sequential)] struct LastInput{public uint Size;public uint Time;}
    [DllImport("user32.dll")] static extern bool GetLastInputInfo(ref LastInput info);

    static bool CloseOwnedWindow(Process proc,string title,bool prefix,uint message)
    {
        bool sent=false;
        EnumWindows(delegate(IntPtr hwnd,IntPtr unused){
            uint owner;GetWindowThreadProcessId(hwnd,out owner);
            if(owner!=proc.Id)return true;
            var text=new StringBuilder(title.Length+2);
            GetWindowText(hwnd,text,text.Capacity);
            bool matches=prefix?text.ToString().StartsWith(title,StringComparison.OrdinalIgnoreCase):Paths.Equals(text.ToString(),title);
            if(matches)sent=PostMessage(hwnd,message,IntPtr.Zero,IntPtr.Zero);
            return !sent;
        },IntPtr.Zero);
        return sent;
    }
    internal static string[] SplitCommandLine(string commandLine)
    {
        if(String.IsNullOrWhiteSpace(commandLine))return new string[0];
        int count;IntPtr argv=CommandLineToArgvW(commandLine,out count);
        if(argv==IntPtr.Zero)return new string[0];
        try{
            var result=new string[count];
            for(int i=0;i<count;i++)result[i]=Marshal.PtrToStringUni(Marshal.ReadIntPtr(argv,i*IntPtr.Size));
            return result;
        }finally{LocalFree(argv);}
    }
    internal static string QuoteArg(string a)
    {
        if(a.Length>0&&a.IndexOfAny(new[]{' ','\t','"'})<0)return a;
        var sb=new StringBuilder("\"");int slashes=0;
        foreach(char c in a){
            if(c=='\\'){slashes++;continue;}
            if(c=='"'){sb.Append('\\',slashes*2+1);sb.Append('"');slashes=0;continue;}
            sb.Append('\\',slashes);slashes=0;sb.Append(c);
        }
        sb.Append('\\',slashes*2);sb.Append('"');
        return sb.ToString();
    }
    // The arguments to start a stopped process again with, or null for one-shot helpers that must not
    // be restarted (recovery guardians, panels owned by a runtime, theme or inspection commands).
    internal static string RelaunchArgs(string name,string commandLine)
    {
        var rest=SplitCommandLine(commandLine).Skip(1).ToList();
        var keep=new List<string>();
        if(Paths.Equals(name,"Runtime")){
            for(int i=0;i<rest.Count;i++){
                string a=rest[i];
                if(a=="--startup")continue;   // a restart must not start another update check
                if(a=="--safe"){keep.Add(a);continue;}
                if(a=="--profile"&&i+1<rest.Count){keep.Add(a);keep.Add(rest[++i]);continue;}
                return null;
            }
        }else if(Paths.Equals(name,"Panels")){
            if(rest.Count==0||rest.Contains("--parent")||rest.Contains("--self-test"))return null;
            keep=rest;
        }else if(Paths.Equals(name,"Studio")){
            if(rest.Any(a=>a=="--apply-app-themes"||a=="--render"||a=="--self-test"||a=="--report"))return null;
            keep=rest;
        }else if(Paths.Equals(name,"Addons")){
            if(rest.Any(a=>a=="--verify"||a=="--self-test"))return null;
            keep=rest;
        }else return null;
        return String.Join(" ",keep.Select(QuoteArg));
    }
    sealed class Relaunch{public string Name,Args;}
    static readonly List<Relaunch> Stopped=new List<Relaunch>();
    static void AddStopped(Relaunch r)
    {
        lock(Stopped)if(!Stopped.Any(s=>Paths.Equals(s.Name,r.Name)&&s.Args==r.Args))Stopped.Add(r);
    }
    static void RememberStopped(string name,string commandLine)
    {
        string args=commandLine==null?(Paths.Equals(name,"Runtime")?"":null):RelaunchArgs(name,commandLine);
        if(args!=null)AddStopped(new Relaunch{Name=name,Args=args});
    }
    static string CommandLineOf(int pid)
    {
        try{
            using(var searcher=new System.Management.ManagementObjectSearcher("SELECT CommandLine FROM Win32_Process WHERE ProcessId="+pid))
            using(var results=searcher.Get())
                foreach(System.Management.ManagementObject o in results)using(o)return o["CommandLine"] as string;
        }catch(Exception){}
        return null;
    }
    static Process Launch(string exe,string args)
    {
        if(TestRoot!=null){Record("launch|"+Path.GetFileName(exe)+"|"+args);return null;}
        return Process.Start(new ProcessStartInfo(exe,args){UseShellExecute=false,WorkingDirectory=Path.GetDirectoryName(exe)});
    }
    static void RunTool(string exe,string args)
    {
        if(TestRoot!=null){Record("tool|"+Path.GetFileName(exe)+"|"+args);return;}
        using(var p=Process.Start(new ProcessStartInfo(exe,args){UseShellExecute=false,CreateNoWindow=true}))
            if(p!=null&&!p.WaitForExit(60000))Log(Path.GetFileName(exe)+" "+args+" did not finish within a minute.");
    }
    // Starts again what this setup stopped: the runtime first, with its own profile arguments.
    static List<Relaunch> RestartStopped(out Process runtime)
    {
        runtime=null;
        List<Relaunch> list;lock(Stopped){list=Stopped.ToList();Stopped.Clear();}
        var started=new List<Relaunch>();
        var main=list.Where(r=>r.Name=="Runtime").OrderBy(r=>r.Args.Length==0?1:0).FirstOrDefault();
        var order=new List<Relaunch>();if(main!=null)order.Add(main);
        order.AddRange(list.Where(r=>r.Name!="Runtime"));
        foreach(var r in order){
            string exe=Path.Combine(Product,r.Name+".exe");
            try{
                if(!File.Exists(exe)){Log("Cannot restart "+r.Name+": "+exe+" is missing.");continue;}
                var p=Launch(exe,r.Args);
                Log("Restarted "+r.Name+(r.Args.Length>0?" "+r.Args:"")+".");
                started.Add(r);
                if(r==main)runtime=p;else if(p!=null)p.Dispose();
            }catch(Exception e){Log("Could not restart "+r.Name+": "+e.Message);}
        }
        return started;
    }
    static void SimulateRelease()
    {
        string running=Path.Combine(TestRoot,"running.txt");
        if(File.Exists(running))foreach(string line in File.ReadAllLines(running)){
            int bar=line.IndexOf('|');if(bar<0)continue;
            Record("stop|"+line.Substring(0,bar));RememberStopped(line.Substring(0,bar),line.Substring(bar+1));
        }
        // A runtime that did not close: the fixture holds what Runtime.exe --stop returns.
        int code;
        if(Fixture("stop-exit")&&Int32.TryParse(File.ReadAllText(Path.Combine(TestRoot,"stop-exit")).Trim(),out code)){
            Record("tool|Runtime.exe|--stop|"+code);
            if(NeedsTaskbarRestore(code))RestoreTaskbar();
        }
        if(Fixture("block-release"))throw new IOException("Close the installed Studio process and retry. (test fixture)");
    }
    static void ReleaseInstalled(bool uninstall)
    {
        if(TestRoot!=null){SimulateRelease();return;}
        // Stop workers through their owner's normal completion path before checking for outstanding locks.
        // Each stopped app is remembered with its arguments so it is started again on every outcome.
        string runtime=Own(Product,"Runtime.exe");
        var processes=Process.GetProcessesByName("Runtime");
        try{
            var owned=new List<Process>();
            foreach(var proc in processes)try{
                if(Paths.Equals(proc.MainModule.FileName,runtime)){
                    owned.Add(proc);
                    RememberStopped("Runtime",CommandLineOf(proc.Id));
                    CloseOwnedWindow(proc,"Desktop Studio Runtime",false,0x0010);
                }
            }catch(InvalidOperationException){}catch(System.ComponentModel.Win32Exception){}
            // The recovery process exits after its runtime releases Explorer. A runtime that does not close
            // is force-ended with Runtime.exe --stop.
            bool forced=false;
            foreach(var proc in owned){
                if(proc.WaitForExit(20000))continue;
                if(!forced){forced=true;ForceStopRuntime(runtime);}
                if(!proc.WaitForExit(5000))throw new IOException("Close the installed Desktop Studio runtime and retry.");
            }
        }finally{foreach(var proc in processes)proc.Dispose();}
        string shell=Own(Product,"ShellSettings.exe");
        if(uninstall&&File.Exists(shell)){
            using(var proc=Process.Start(new ProcessStartInfo(shell,"--restore"){UseShellExecute=false,CreateNoWindow=true}))
                if(!proc.WaitForExit(20000)||proc.ExitCode!=0)throw new IOException("Could not finish taskbar recovery. Close Desktop Studio and retry.");
        }
        string prefix=Path.GetFullPath(Product).TrimEnd('\\')+"\\";
        // QmlHost (launcher), qt\QmlHostCore and qt\ds-shim run QML shells for the runtime or a Studio preview and exit
        // with their --parent; one that outlives it is ended (killing the launcher ends its core, a job).
        var names=new HashSet<string>(new[]{"Studio","Panels","Addons","ShellSettings","Runtime","Media","LidFold","wasmtime","SafeStart","Setup","QmlHost","QmlHostCore","ds-shim"},Paths);
        uint closeEditorMsg=RegisterWindowMessage("DesktopStudio.CloseEditor.1");
        uint closePanelMsg=RegisterWindowMessage("DesktopStudio.ClosePanel.1");
        using(var self=Process.GetCurrentProcess())
        foreach(var proc in Process.GetProcesses()){
            using(proc){
                if(proc.Id==self.Id)continue;
                try{
                    if(!names.Contains(proc.ProcessName)||!proc.MainModule.FileName.StartsWith(prefix,StringComparison.OrdinalIgnoreCase))continue;
                    RememberStopped(proc.ProcessName,CommandLineOf(proc.Id));
                    bool sent=Paths.Equals(proc.ProcessName,"Studio")&&CloseOwnedWindow(proc,
                        "Desktop Studio Editor | "+proc.MainModule.FileName+" | ",true,closeEditorMsg);
                    if(!sent&&Paths.Equals(proc.ProcessName,"Panels")){
                        sent=closePanelMsg!=0&&CloseOwnedWindow(proc,"Desktop Studio · ",true,closePanelMsg);
                        if(!sent)sent=CloseOwnedWindow(proc,"Desktop Studio · ",true,0x0010);
                    }
                    bool qml=Paths.Equals(proc.ProcessName,"QmlHost")||Paths.Equals(proc.ProcessName,"QmlHostCore")||Paths.Equals(proc.ProcessName,"ds-shim")||Paths.Equals(proc.ProcessName,"LidFold");
                    if(!sent&&!qml&&proc.MainWindowHandle!=IntPtr.Zero)proc.CloseMainWindow();
                    if(qml&&!proc.WaitForExit(4000)){proc.Kill();proc.WaitForExit(4000);}
                    if(!proc.WaitForExit(4000))throw new IOException("Close the installed "+proc.ProcessName+" process and retry.");
                }catch(InvalidOperationException){}catch(System.ComponentModel.Win32Exception){}
            }
        }
        string qmlHostExe=Own(Product,"QmlHost.exe");
        if(uninstall&&File.Exists(qmlHostExe)){
            try{
                using(var proc=Process.Start(new ProcessStartInfo(qmlHostExe,"--restore-native-lock"){UseShellExecute=false,CreateNoWindow=true}))
                    if(proc!=null)proc.WaitForExit(15000);
            }catch(Exception e){Log("QmlHost native lock restore skipped: "+e.Message);}
        }
    }
    // Runtime.exe --stop: 0 = clean, 9 = an Explorer taskbar is still hidden, so restore it.
    internal static bool NeedsTaskbarRestore(int stopExitCode){return stopExitCode==9;}
    static void ForceStopRuntime(string runtime)
    {
        try{
            int code;
            using(var p=Process.Start(new ProcessStartInfo(runtime,"--stop"){UseShellExecute=false,CreateNoWindow=true})){
                if(!p.WaitForExit(30000)){Log("Runtime.exe --stop did not finish within 30 s.");return;}
                code=p.ExitCode;
            }
            Log("The installed runtime did not close; Runtime.exe --stop exited with "+code+".");
            if(NeedsTaskbarRestore(code))RestoreTaskbar();
        }catch(Exception e){Log("Could not force-stop the runtime: "+e.Message);}
    }
    static void RestoreTaskbar()
    {
        if(TestRoot!=null){Record("tool|ShellSettings.exe|--restore");return;}
        string shell=Own(Product,"ShellSettings.exe");
        if(!File.Exists(shell)){Log("A taskbar is still hidden and ShellSettings.exe is missing.");return;}
        using(var p=Process.Start(new ProcessStartInfo(shell,"--restore"){UseShellExecute=false,CreateNoWindow=true})){
            bool done=p.WaitForExit(20000);
            Log("A taskbar was still hidden after --stop; ShellSettings.exe --restore "+(done?"exited with "+p.ExitCode:"did not finish")+".");
        }
    }
    // Runs from the backup copy, once files are moved and registration is undone, so a failed
    // uninstall never loses the optional backend.
    static void RemoveManagedBackend(string backup){
        if(TestRoot!=null){Record("backend|removed");return;}
        string helper=Own(backup,"ShellSettings.exe");if(!File.Exists(helper))return;
        var start=new ProcessStartInfo(helper,"--uninstall-backend"){UseShellExecute=false,CreateNoWindow=true,WorkingDirectory=backup};
        using(var process=Process.Start(start)){
            if(!process.WaitForExit(180000))throw new IOException("Backend removal is still running. Let it finish before retrying uninstall.");
            if(process.ExitCode!=0)throw new IOException("The managed taskbar backend could not finish removal. Desktop Studio has been kept so you can retry.");
        }
    }
    static void RemovePanelIdentityIfOwned(string backup)
    {
        const string script=@"PanelIdentity\Register.ps1";
        if(TestRoot!=null||!File.ReadAllLines(Own(backup,Marker)).Contains(script,Paths))return;
        string helper=Own(backup,script);
        string powershell=Path.Combine(Environment.SystemDirectory,@"WindowsPowerShell\v1.0\powershell.exe");
        if(!File.Exists(helper)||!File.Exists(powershell))return;
        string args="-NoProfile -NonInteractive -ExecutionPolicy RemoteSigned -File \""+helper+"\" -RemoveIfOwned -InstallDirectory \""+Product+"\"";
        try{
            using(var process=Process.Start(new ProcessStartInfo(powershell,args){UseShellExecute=false,CreateNoWindow=true})){
                process.WaitForExit();
                if(process.ExitCode==12)throw new IOException("Windows could not remove this copy's notification panel registration. Close Studio panels and retry.");
            }
        }catch(System.ComponentModel.Win32Exception){}
    }

    // ---------------------------------------------------------------- registration
    static object ReadSetting(string name){using(var key=Registry.CurrentUser.OpenSubKey(SettingsPath))return key==null?null:key.GetValue(name);}
    static void WriteSetting(string name,object value)
    {
        if(value==null){using(var key=Registry.CurrentUser.OpenSubKey(SettingsPath,true))if(key!=null)key.DeleteValue(name,false);}
        else using(var key=Registry.CurrentUser.CreateSubKey(SettingsPath))key.SetValue(name,value);
    }
    static void DropEmptyKey(string path)
    {
        bool empty;using(var key=Registry.CurrentUser.OpenSubKey(path))empty=key!=null&&key.ValueCount==0&&key.SubKeyCount==0;
        if(empty)Registry.CurrentUser.DeleteSubKey(path,false);
    }
    sealed class Registration
    {
        readonly Dictionary<string,byte[]> links=new Dictionary<string,byte[]>(Paths);
        readonly Dictionary<string,Tuple<object,RegistryValueKind>> values=new Dictionary<string,Tuple<object,RegistryValueKind>>();
        readonly Dictionary<string,object> settings=new Dictionary<string,object>();
        readonly bool keyExisted,folderExisted;
        readonly object previousRun;
        static object Read(string path,string name){using(var key=Registry.CurrentUser.OpenSubKey(path))return key==null?null:key.GetValue(name);}
        static void Write(string path,string name,object value)
        {
            if(value==null){using(var key=Registry.CurrentUser.OpenSubKey(path,true))if(key!=null)key.DeleteValue(name,false);}
            else using(var key=Registry.CurrentUser.CreateSubKey(path))key.SetValue(name,value);
        }
        // Task Manager's "enabled" record: a first byte of 2, followed by an unset timestamp.
        internal static byte[] EnabledRecord(){return new byte[]{2,0,0,0,0,0,0,0,0,0,0,0};}
        // Task Manager's "disabled" record (first byte 3).
        internal static byte[] DisabledRecord(){return new byte[]{3,0,0,0,0,0,0,0,0,0,0,0};}
        internal static bool IsDisabled(object record){var b=record as byte[];return b!=null && b.Length>0 && (b[0]&1)!=0;}
        object previousApproved,previousFolderApproved;
        byte[] previousStartupLink;
        public Registration(){
            previousRun=Read(RunPath,RunName);previousApproved=Read(ApprovedPath,RunName);
            foreach(string n in SettingNames)settings[n]=Read(SettingsPath,n);
            previousFolderApproved=Read(FolderApprovedPath,StartupLink);
            string startupFile=Own(StartupFolder,StartupLink);
            if(File.Exists(startupFile))previousStartupLink=File.ReadAllBytes(startupFile);
            NoLink(Apps);folderExisted=Directory.Exists(Apps);
            foreach(string n in Shortcuts){string p=Own(Apps,n);if(File.Exists(p))links[n]=File.ReadAllBytes(p);}
            using(var key=Registry.CurrentUser.OpenSubKey(RegistryPath)){
                keyExisted=key!=null;
                if(key!=null)foreach(string n in RegistryValues)if(key.GetValueNames().Contains(n,Paths))
                    values[n]=Tuple.Create(key.GetValue(n,null,RegistryValueOptions.DoNotExpandEnvironmentNames),key.GetValueKind(n));
            }
        }
        static void Link(string name,string exe,string args){LinkIn(Apps,name,exe,args,null);}
        static void LinkIn(string folder,string name,string exe,string args,string description){
            Type type=Type.GetTypeFromProgID("WScript.Shell");dynamic shell=Activator.CreateInstance(type);
            dynamic link=shell.CreateShortcut(Own(folder,name));link.TargetPath=exe;link.Arguments=args;link.WorkingDirectory=Product;
            if(description!=null)link.Description=description;
            link.IconLocation=Own(Product,"Studio.exe")+",0";
            link.Save();
        }
        static void DropEmptyApps(){NoLink(Apps);if(Directory.Exists(Apps)&&!Directory.EnumerateFileSystemEntries(Apps).Any())Directory.Delete(Apps);}
        public void Apply(bool uninstall,Version version){
            if(Fixture("fail-register"))throw new IOException("Registration failed. (test fixture)");
            if(uninstall){
                if(Directory.Exists(Apps))foreach(string n in Shortcuts)File.Delete(Own(Apps,n));
                using(var key=Registry.CurrentUser.OpenSubKey(RegistryPath,true))if(key!=null)foreach(string n in RegistryValues)key.DeleteValue(n,false);
                Write(RunPath,RunName,null);Write(ApprovedPath,RunName,null);
                File.Delete(Own(StartupFolder,StartupLink));Write(FolderApprovedPath,StartupLink,null);
                foreach(string n in SettingNames)Write(SettingsPath,n,null);
                DropEmptyKey(RegistryPath);DropEmptyKey(SettingsPath);DropEmptyApps();return;
            }
            Directory.CreateDirectory(Apps);
            Link(Shortcuts[0],Own(Product,"Studio.exe"),"");Link(Shortcuts[1],Own(Product,"SafeStart.exe"),"--restore");
            using(var key=Registry.CurrentUser.CreateSubKey(RegistryPath)){
                string[] data={"Desktop Studio",version==null?"0.2.0":version.ToString(),"Desktop Studio",Product,Own(Product,"Studio.exe"),"\""+Own(Product,"Setup.exe")+"\" --uninstall"};
                for(int i=0;i<RegistryValues.Length;i++)key.SetValue(RegistryValues[i],data[i]);
            }
            // Start the widgets at sign-in through a Startup folder shortcut. A disabled choice made in
            // Task Manager is kept, including one made for the older Run entry, which is migrated away.
            // "Off" (in Task Manager or in Studio) is a disabled record, so the shortcut always exists.
            bool disabled=IsDisabled(previousApproved);
            Directory.CreateDirectory(StartupFolder);
            LinkIn(StartupFolder,StartupLink,Own(Product,"Runtime.exe"),"--startup","Desktop Studio widgets and bars");
            if(Read(FolderApprovedPath,StartupLink)==null)Write(FolderApprovedPath,StartupLink,disabled?DisabledRecord():EnabledRecord());
            Write(RunPath,RunName,null);Write(ApprovedPath,RunName,null);
            // Remember where the installer came from, except Setup's own maintenance copy or a downloaded update.
            if(!IsTemporaryCopy(Origin))Write(SettingsPath,"UpdateSource",Origin);
        }
        public void Undo(){
            if(folderExisted||links.Count>0)Directory.CreateDirectory(Apps);
            foreach(string n in Shortcuts){byte[] content;if(links.TryGetValue(n,out content))File.WriteAllBytes(Own(Apps,n),content);else if(Directory.Exists(Apps))File.Delete(Own(Apps,n));}
            if(!folderExisted)DropEmptyApps();
            using(var key=Registry.CurrentUser.CreateSubKey(RegistryPath))foreach(string n in RegistryValues){
                Tuple<object,RegistryValueKind> value;if(values.TryGetValue(n,out value))key.SetValue(n,value.Item1,value.Item2);else key.DeleteValue(n,false);
            }
            if(!keyExisted)DropEmptyKey(RegistryPath);
            Write(RunPath,RunName,previousRun);
            foreach(var s in settings)Write(SettingsPath,s.Key,s.Value);
            Write(ApprovedPath,RunName,previousApproved);
            string startupFile=Own(StartupFolder,StartupLink);
            if(previousStartupLink!=null){Directory.CreateDirectory(StartupFolder);File.WriteAllBytes(startupFile,previousStartupLink);}
            else if(File.Exists(startupFile))File.Delete(startupFile);
            Write(FolderApprovedPath,StartupLink,previousFolderApproved);
        }
    }

    // ---------------------------------------------------------------- temporary copies
    static string UpdateFolder{get{return Path.Combine(TempRoot,"DesktopStudioUpdate");}}
    static string MaintenanceFolder{get{return Path.Combine(TempRoot,"DesktopStudioMaintenance");}}
    static bool Under(string file,string folder)
    {
        return Path.GetFullPath(file).StartsWith(Path.GetFullPath(folder).TrimEnd('\\')+"\\",StringComparison.OrdinalIgnoreCase);
    }
    static bool IsTemporaryCopy(string file)
    {
        string real=Path.GetTempPath();
        return Under(file,UpdateFolder)||Under(file,MaintenanceFolder)||
               Under(file,Path.Combine(real,"DesktopStudioUpdate"))||Under(file,Path.Combine(real,"DesktopStudioMaintenance"));
    }
    // Removes earlier downloaded or copied installers and maintenance copies, except the running one.
    static void CleanTempInstallers()
    {
        foreach(var pair in new[]{new[]{UpdateFolder,"DesktopStudioSetup-*.exe"},new[]{MaintenanceFolder,"maintenance-*.exe"}}){
            string folder=pair[0];
            try{
                NoLink(folder);if(!Directory.Exists(folder))continue;
                foreach(string old in Directory.EnumerateFiles(folder,pair[1]))
                    try{if(!Paths.Equals(Path.GetFullPath(old),Path.GetFullPath(Source))){NoLink(old);File.Delete(old);}}
                    catch(IOException){}catch(UnauthorizedAccessException){}
                if(!Directory.EnumerateFileSystemEntries(folder).Any())Directory.Delete(folder);
            }catch(IOException){}catch(UnauthorizedAccessException){}
        }
    }
    // A temporary copy deletes itself once this process has exited.
    static void DeleteSelfLater()
    {
        if(TestRoot!=null||!IsTemporaryCopy(Source))return;
        try{
            string cmd=Path.Combine(Environment.SystemDirectory,"cmd.exe");
            Process.Start(new ProcessStartInfo(cmd,"/d /c ping -n 6 127.0.0.1 >nul & del /f /q \""+Source+"\""){UseShellExecute=false,CreateNoWindow=true,WindowStyle=ProcessWindowStyle.Hidden});
        }catch(Exception e){Log("Could not schedule removal of "+Source+": "+e.Message);}
    }

    // ---------------------------------------------------------------- update trust
    internal sealed class UpdateManifest{public Version Version;public string Sha256;}
    // build.ps1 writes DesktopStudioSetup.sha256.json next to DesktopStudioSetup.exe.
    internal static string ManifestFor(string installer)
    {
        string full=Path.GetFullPath(installer);
        return Path.Combine(Path.GetDirectoryName(full),Path.GetFileNameWithoutExtension(full)+".sha256.json");
    }
    internal static UpdateManifest ReadManifest(string file)
    {
        if(!File.Exists(file))throw new InvalidDataException("The update has no checksum manifest ("+Path.GetFileName(file)+"). Rebuild it with build.ps1.");
        if(new FileInfo(file).Length>65536)throw new InvalidDataException("The update manifest is too large.");
        Dictionary<string,object> doc;
        try{doc=new System.Web.Script.Serialization.JavaScriptSerializer().Deserialize<Dictionary<string,object>>(File.ReadAllText(file));}
        catch(ArgumentException){throw new InvalidDataException("The update manifest is not valid JSON.");}
        catch(InvalidOperationException){throw new InvalidDataException("The update manifest is not valid JSON.");}
        object v,h;
        if(doc==null||!doc.TryGetValue("version",out v)||!doc.TryGetValue("sha256",out h))throw new InvalidDataException("The update manifest is incomplete.");
        var m=new UpdateManifest{Version=ParseVersion(v as string),Sha256=((h as string)??"").Trim().ToLowerInvariant()};
        if(m.Version==null||!IsSha256(m.Sha256))throw new InvalidDataException("The update manifest is incomplete.");
        return m;
    }
    static bool IsSha256(string text){return text!=null&&text.Length==64&&text.All(c=>c>='0'&&c<='9'||c>='a'&&c<='f'||c>='A'&&c<='F');}
    static string Sha256(string file){using(var sha=System.Security.Cryptography.SHA256.Create())using(var s=File.OpenRead(file))return BitConverter.ToString(sha.ComputeHash(s)).Replace("-","").ToLowerInvariant();}
    [DllImport("kernel32.dll",CharSet=CharSet.Unicode,SetLastError=true)]
    static extern SafeFileHandle CreateFile(string name,uint access,uint share,IntPtr security,uint disposition,uint flags,IntPtr template);
    // The Mark of the Web zone of a file (3 = Internet, 4 = Restricted), or -1 when it has none.
    internal static int ZoneOf(string file)
    {
        using(var handle=CreateFile(file+":Zone.Identifier",0x80000000,7,IntPtr.Zero,3,0,IntPtr.Zero)){
            if(handle.IsInvalid)return -1;
            using(var reader=new StreamReader(new FileStream(handle,FileAccess.Read))){
                string line;
                while((line=reader.ReadLine())!=null){
                    line=line.Trim();int zone;
                    if(line.StartsWith("ZoneId=",StringComparison.OrdinalIgnoreCase)&&Int32.TryParse(line.Substring(7).Trim(),out zone))return zone;
                }
            }
        }
        return 0;
    }
    internal static void WriteZone(string file,int zone)
    {
        using(var handle=CreateFile(file+":Zone.Identifier",0x40000000,0,IntPtr.Zero,2,0,IntPtr.Zero)){
            if(handle.IsInvalid)throw new IOException("Could not write a zone marker on "+file);
            using(var writer=new StreamWriter(new FileStream(handle,FileAccess.Write),Encoding.ASCII))writer.Write("[ZoneTransfer]\r\nZoneId="+zone+"\r\n");
        }
    }
    [StructLayout(LayoutKind.Sequential,CharSet=CharSet.Unicode)] struct WinTrustFileInfo{public uint Size;[MarshalAs(UnmanagedType.LPWStr)]public string Path;public IntPtr File;public IntPtr Subject;}
    [StructLayout(LayoutKind.Sequential)] struct WinTrustData{public uint Size;public IntPtr Policy;public IntPtr Sip;public uint UI;public uint Revocation;public uint Union;public IntPtr FileInfo;public uint StateAction;public IntPtr State;public IntPtr Url;public uint Flags;public uint Context;public IntPtr Signature;}
    [DllImport("wintrust.dll",CharSet=CharSet.Unicode)] static extern int WinVerifyTrust(IntPtr hwnd,ref Guid action,ref WinTrustData data);
    // A valid Authenticode signature that chains to a trusted root, checked without network access.
    internal static bool SignedValid(string file)
    {
        var info=new WinTrustFileInfo{Size=(uint)Marshal.SizeOf(typeof(WinTrustFileInfo)),Path=file};
        IntPtr pointer=Marshal.AllocHGlobal(Marshal.SizeOf(typeof(WinTrustFileInfo)));
        try{
            Marshal.StructureToPtr(info,pointer,false);
            var data=new WinTrustData{Size=(uint)Marshal.SizeOf(typeof(WinTrustData)),UI=2,Revocation=0,Union=1,FileInfo=pointer,StateAction=1,Flags=0x1000};
            Guid action=new Guid("00AAC56B-CD44-11d0-8CC2-00C04FC295EE");
            int result=WinVerifyTrust(new IntPtr(-1),ref action,ref data);
            data.StateAction=2;WinVerifyTrust(new IntPtr(-1),ref action,ref data);
            return result==0;
        }catch(Exception){return false;}
        finally{Marshal.DestroyStructure(pointer,typeof(WinTrustFileInfo));Marshal.FreeHGlobal(pointer);}
    }
    static string SignerThumbprint(string file)
    {
        try{using(var cert=new X509Certificate2(X509Certificate.CreateFromSignedFile(file)))return cert.Thumbprint;}
        catch(Exception){return null;}
    }
    // Refuses a candidate whose checksum differs, that came from the internet unsigned, or whose
    // publisher differs from a signed installed copy.
    internal static void VerifyCandidate(string file,string expectedSha256,IEnumerable<string> zoneSources,string pinFrom)
    {
        if(!IsSha256(expectedSha256)||!String.Equals(Sha256(file),expectedSha256.Trim(),StringComparison.OrdinalIgnoreCase))
            throw new InvalidDataException("The update did not match its checksum.");
        bool signed=SignedValid(file);
        int zone=zoneSources.Concat(new[]{file}).Select(ZoneOf).Max();
        if(zone>=3&&!signed)throw new InvalidDataException("The update came from the internet and is not signed, so it was not run. Unblock it in its file Properties only if you trust where it came from.");
        if(pinFrom!=null&&SignedValid(pinFrom)){
            string pin=SignerThumbprint(pinFrom);
            if(pin!=null&&(!signed||!String.Equals(SignerThumbprint(file),pin,StringComparison.OrdinalIgnoreCase)))
                throw new InvalidDataException("The update is not signed by the publisher of the installed copy.");
        }
    }
    static Version FileVersionOf(string file)
    {
        try{return ParseVersion(FileVersionInfo.GetVersionInfo(file).FileVersion);}catch(Exception){return null;}
    }
    static string PrivateCopyName(Version version)
    {
        string folder=UpdateFolder;NoLink(folder);Directory.CreateDirectory(folder);
        return Own(folder,"DesktopStudioSetup-"+version+"-"+Guid.NewGuid().ToString("N").Substring(0,8)+".exe");
    }
    static void TryDelete(string file){try{if(File.Exists(file))File.Delete(file);}catch(IOException){}catch(UnauthorizedAccessException){}}
    static bool IsSkipped(Version version)
    {
        Version skipped=ParseVersion(ReadSetting("SkippedVersion") as string);
        if(skipped==null||version==null||skipped!=version)return false;
        Log("Version "+version+" was rolled back after it failed to start; waiting for a newer build.");
        return true;
    }

    // ---------------------------------------------------------------- update check
    // Updates come from the installer that was originally run (a local build such as
    // dist\DesktopStudioSetup.exe, with its DesktopStudioSetup.sha256.json) or from an HTTPS feed:
    // {"version":"…","url":"https://…","sha256":"…"}.
    static string UpdateSource(){return ReadSetting("UpdateSource") as string;}
    internal static bool IsFeed(string source){Uri uri;return Uri.TryCreate(source??"",UriKind.Absolute,out uri) && uri.Scheme==Uri.UriSchemeHttps;}
    static System.Net.HttpWebResponse Request(string url)
    {
        System.Net.ServicePointManager.SecurityProtocol|=System.Net.SecurityProtocolType.Tls12|(System.Net.SecurityProtocolType)12288;
        var request=(System.Net.HttpWebRequest)System.Net.WebRequest.Create(url);
        request.Timeout=30000;request.ReadWriteTimeout=60000;request.MaximumAutomaticRedirections=5;
        var response=(System.Net.HttpWebResponse)request.GetResponse();
        if(!IsFeed(response.ResponseUri.ToString())){response.Dispose();throw new InvalidDataException("The update was redirected away from HTTPS.");}
        return response;
    }
    static void Download(string url,Stream output,long cap)
    {
        using(var response=Request(url)){
            if(response.ContentLength>cap)throw new InvalidDataException("The update is larger than expected.");
            using(var input=response.GetResponseStream()){
                var buffer=new byte[81920];long total=0;int read;
                while((read=input.Read(buffer,0,buffer.Length))>0){
                    total+=read;if(total>cap)throw new InvalidDataException("The update is larger than expected.");
                    output.Write(buffer,0,read);
                }
            }
        }
    }
    // Returns the verified private copy of a newer installer to run, or null when the installation is current.
    static string FindUpdate(string source,out Version found)
    {
        found=null;
        if(IsFeed(source)){
            string json;
            using(var memory=new MemoryStream()){Download(source,memory,65536);json=Encoding.UTF8.GetString(memory.ToArray());}
            var feed=new System.Web.Script.Serialization.JavaScriptSerializer().Deserialize<Dictionary<string,object>>(json);
            object v,u,h;
            if(feed==null||!feed.TryGetValue("version",out v)||!feed.TryGetValue("url",out u)||!feed.TryGetValue("sha256",out h))throw new InvalidDataException("The update feed is incomplete.");
            found=ParseVersion(v as string);
            if(!Newer(found,InstalledVersion())||IsSkipped(found))return null;
            if(!IsFeed(u as string))throw new InvalidDataException("Updates are only downloaded over HTTPS.");
            string file=PrivateCopyName(found);
            try{
                using(var output=File.Create(file))Download((string)u,output,256L*1024*1024);
                VerifyCandidate(file,((h as string)??"").Trim(),new string[0],Source);
                Version stamped=FileVersionOf(file);
                if(stamped!=null&&stamped!=found)throw new InvalidDataException("The update's file version "+stamped+" does not match the feed ("+found+").");
            }catch{TryDelete(file);throw;}
            return file;
        }
        if(String.IsNullOrEmpty(source)||!File.Exists(source)||Paths.Equals(Path.GetFullPath(source),Path.GetFullPath(Source)))return null;
        // The version comes from the manifest and the file's version resource; the candidate is never
        // run before it is copied privately and its checksum, zone and publisher are checked.
        var manifest=ReadManifest(ManifestFor(source));
        found=manifest.Version;
        if(!Newer(found,InstalledVersion())||IsSkipped(found))return null;
        string copy=PrivateCopyName(found);
        try{
            File.Copy(source,copy);
            VerifyCandidate(copy,manifest.Sha256,new[]{source},Source);
            Version stamped=FileVersionOf(copy);
            if(stamped!=null&&stamped!=found)throw new InvalidDataException("The update's file version "+stamped+" does not match its manifest ("+found+").");
        }catch{TryDelete(copy);throw;}
        return copy;
    }
    static DateTime? ReadStamp(string name)
    {
        long value;
        if(!Int64.TryParse(ReadSetting(name) as string,out value))return null;
        try{return DateTime.FromFileTimeUtc(value);}catch(ArgumentOutOfRangeException){return null;}
    }
    static void WriteStamp(string name,DateTime? when){WriteSetting(name,when.HasValue?when.Value.ToFileTimeUtc().ToString(CultureInfo.InvariantCulture):null);}
    // Quiet checks: at most every 5.5 h after a successful check, and 15 min after a failed one.
    internal static bool ShouldCheck(DateTime now,DateTime? lastSuccess,DateTime? lastFailure)
    {
        if(lastSuccess.HasValue&&now>=lastSuccess.Value&&now-lastSuccess.Value<CheckInterval)return false;
        if(lastFailure.HasValue&&now>=lastFailure.Value&&now-lastFailure.Value<FailureBackoff)return false;
        return true;
    }
    static bool UpdaterRunning()
    {
        Mutex existing;
        if(Mutex.TryOpenExisting(UpdaterMutex,out existing)){existing.Dispose();return true;}
        return false;
    }
    static int CheckForUpdates(bool quiet,bool signIn)
    {
        if(!File.Exists(Own(Product,Marker)))return 0;
        string source=UpdateSource();
        if(quiet){
            if(UpdaterRunning()){Log("An update is already waiting or running.");return 0;}
            if(!ShouldCheck(DateTime.UtcNow,ReadStamp("LastUpdateCheck"),ReadStamp("LastUpdateFailure"))){Log("Update check skipped: checked recently or backing off after a failure.");return 0;}
        }
        Version found;string update;
        try{update=FindUpdate(source,out found);}
        catch(Exception e){
            Log("Update check failed for "+source+": "+e);
            WriteStamp("LastUpdateFailure",DateTime.UtcNow);
            if(!quiet)MessageBox.Show("Could not check for updates. "+e.GetBaseException().Message,"Desktop Studio");
            return 0;
        }
        // The stamp is written only once the check succeeded.
        WriteStamp("LastUpdateCheck",DateTime.UtcNow);WriteStamp("LastUpdateFailure",null);
        if(update==null){
            if(!quiet)MessageBox.Show(String.IsNullOrEmpty(source)?"No update source is set. Run a newer installer once, or set an HTTPS feed.":
                "Desktop Studio is up to date"+(InstalledVersion()==null?".":" (version "+InstalledVersion()+")."),"Desktop Studio");
            return 0;
        }
        // A periodic check in the middle of a session waits until the session is idle.
        string args="--update-quietly --from \""+(IsFeed(source)?update:source)+"\""+(quiet&&!signIn?" --when-idle":"");
        Log("Found version "+found+" at "+source+"; starting "+update+" "+args);
        var p=Launch(update,args);if(p!=null)p.Dispose();
        return 0;
    }
    static void WaitForInstalledSetup(TimeSpan limit)
    {
        string installed=Own(Product,"Setup.exe");
        var until=DateTime.UtcNow+limit;
        foreach(var process in Process.GetProcessesByName("Setup")){
            using(process){
                try{
                    if(process.Id==Process.GetCurrentProcess().Id || !Paths.Equals(process.MainModule.FileName,installed))continue;
                    var left=until-DateTime.UtcNow;
                    if(left>TimeSpan.Zero)process.WaitForExit((int)left.TotalMilliseconds);
                }catch(Exception){}
            }
        }
    }
    static TimeSpan IdleTime()
    {
        var info=new LastInput{Size=(uint)Marshal.SizeOf(typeof(LastInput))};
        if(!GetLastInputInfo(ref info))return TimeSpan.Zero;
        return TimeSpan.FromMilliseconds(unchecked((uint)Environment.TickCount-info.Time));
    }
    static bool EditorOpen()
    {
        string prefix=Path.GetFullPath(Product).TrimEnd('\\')+"\\";
        foreach(string name in new[]{"Studio","Addons"})
            foreach(var p in Process.GetProcessesByName(name))using(p){
                try{if(p.MainWindowHandle!=IntPtr.Zero&&p.MainModule.FileName.StartsWith(prefix,StringComparison.OrdinalIgnoreCase))return true;}
                catch(Exception){}
            }
        return false;
    }
    // Waits until nobody has used the session for a while and no editor is open.
    static bool WaitUntilIdle()
    {
        if(TestRoot!=null)return !Fixture("busy");
        var until=DateTime.UtcNow+IdleWaitLimit;
        while(true){
            if(IdleTime()>=IdleNeeded&&!EditorOpen())return true;
            if(DateTime.UtcNow>=until)return false;
            Thread.Sleep(30000);
        }
    }
    static bool MainRuntimeRunning()
    {
        string runtime=Path.Combine(Product,"Runtime.exe");
        foreach(var p in Process.GetProcessesByName("Runtime"))using(p){
            try{if(Paths.Equals(p.MainModule.FileName,runtime)&&RelaunchArgs("Runtime",CommandLineOf(p.Id)??"Runtime.exe")!=null)return true;}
            catch(Exception){}
        }
        return false;
    }
    // The new runtime must stay up for HealthSeconds after an update.
    static bool RuntimeHealthy(Process runtime)
    {
        if(TestRoot!=null){Record("health|checked");return !Fixture("unhealthy");}
        if(runtime==null)return true;
        if(!runtime.WaitForExit(HealthSeconds*1000))return true;
        int code=runtime.ExitCode;
        bool other=MainRuntimeRunning();
        Log("The restarted runtime exited with code "+code+" within "+HealthSeconds+" s"+(other?"; another runtime is running.":"."));
        return other;
    }
    static void ShowNotice(string text)
    {
        Log("Notice: "+text);
        if(TestRoot!=null){Record("notice|"+text);return;}
        try{
            using(var icon=new NotifyIcon())
            using(var timer=new System.Windows.Forms.Timer{Interval=8000}){
                try{icon.Icon=System.Drawing.Icon.ExtractAssociatedIcon(Source);}catch(Exception){icon.Icon=System.Drawing.SystemIcons.Information;}
                icon.Text="Desktop Studio";icon.Visible=true;
                icon.ShowBalloonTip(6000,"Desktop Studio",text,ToolTipIcon.Info);
                timer.Tick+=delegate{timer.Stop();Application.ExitThread();};
                timer.Start();Application.Run();
                icon.Visible=false;
            }
        }catch(Exception e){Log("Could not show the notice: "+e.Message);}
    }
    static int UpdateQuietly(bool whenIdle)
    {
        if(Paths.Equals(Path.GetDirectoryName(Source),Product))return 2;
        using(var gate=new Mutex(false,UpdaterMutex)){
            bool owned;try{owned=gate.WaitOne(0);}catch(AbandonedMutexException){owned=true;}
            if(!owned){Log("Another update is already waiting or running.");return 0;}
            try{
                CleanTempInstallers();
                // The installed Setup.exe that found this update is still closing; it must not hold
                // its own file while the update replaces it. Wait for it, then retry a locked file briefly.
                WaitForInstalledSetup(TimeSpan.FromSeconds(20));
                Version before=InstalledVersion(),next=PayloadVersion();
                if(whenIdle&&!WaitUntilIdle()){Log("The update to "+next+" was deferred because the session stayed in use. It is applied at the next sign-in.");return 0;}
                Log("Updating "+(before==null?"(none)":before.ToString())+" to "+next+".");
                int attempts=TestRoot!=null?2:8;
                for(int attempt=1;;attempt++){
                    try{Operate(false,true);break;}
                    catch(IOException e){Log("Update attempt "+attempt+" failed: "+e.Message);if(attempt>=attempts)throw;Thread.Sleep(TestRoot!=null?20:1500);}
                }
                Process runtime;var restarted=RestartStopped(out runtime);
                bool healthy=!restarted.Any(r=>r.Name=="Runtime")||RuntimeHealthy(runtime);
                if(runtime!=null)runtime.Dispose();
                if(!healthy){
                    Log("Version "+next+" did not stay running; restoring the previous version.");
                    foreach(var r in restarted)AddStopped(r);
                    Version restored=RollbackToPrevious();
                    if(next!=null)WriteSetting("SkippedVersion",next.ToString());
                    Process again;RestartStopped(out again);if(again!=null)again.Dispose();
                    ShowNotice("Desktop Studio "+next+" did not start correctly, so version "+restored+" was restored.");
                    return 3;
                }
                ShowNotice("Desktop Studio updated to "+next+".");
                return 0;
            }finally{gate.ReleaseMutex();}
        }
    }

    // ---------------------------------------------------------------- operations
    static FileStream AcquireMaintenanceLock()
    {
        Directory.CreateDirectory(Path.GetDirectoryName(Product));
        string lockPath=Product+".maintenance.lock";
        NoLink(lockPath);
        try{return new FileStream(lockPath,FileMode.OpenOrCreate,FileAccess.ReadWrite,FileShare.None,128,FileOptions.DeleteOnClose);}
        catch(IOException){throw new IOException("A setup operation is already in progress.");}
    }
    // Processes stopped here are started again by the caller on success, or by Main on any failure.
    static void Operate(bool uninstall,bool quiet)
    {
        using(AcquireMaintenanceLock()){
            if(uninstall&&!File.Exists(Own(Product,Marker)))return;
            var registration=new Registration();
            if(uninstall){
                bool themesReverted=false;
                Change(Product,null,null,()=>ReleaseInstalled(true),()=>registration.Apply(true,null),registration.Undo,
                    delegate{themesReverted=RevertThemesWithStudio();},
                    delegate(string backup){RemovePanelIdentityIfOwned(backup);RemoveManagedBackend(backup);});
                lock(Stopped)Stopped.Clear();
                Log("Uninstalled Desktop Studio from "+Product+".");
                AfterUninstall(themesReverted);
                return;
            }
            string stage=Product+".install-"+Guid.NewGuid().ToString("N");
            try{
                var files=Extract(stage).ToList();File.Copy(Source,Own(stage,"Setup.exe"));files.Add("Setup.exe");
                Version version=PayloadVersion();
                Change(Product,stage,files.ToArray(),()=>ReleaseInstalled(false),()=>registration.Apply(false,version),registration.Undo,null,null,PreviousFolder);
                Log("Installed version "+version+" in "+Product+(quiet?" (background update).":"."));
            }finally{if(Directory.Exists(stage))DeletePrivate(stage);}
        }
    }
    static string[] StageFrom(string previous,string stage)
    {
        var names=Names(previous,File.ReadAllLines(Own(previous,Marker))).Where(n=>File.Exists(Own(previous,n))).ToArray();
        foreach(string n in names){string dest=Own(stage,n);Directory.CreateDirectory(Path.GetDirectoryName(dest));File.Copy(Own(previous,n),dest);}
        return names;
    }
    // Reinstalls the kept previous version (Product.previous); the kept copy itself is left in place.
    static Version RollbackToPrevious()
    {
        using(AcquireMaintenanceLock()){
            string previous=PreviousFolder;NoLink(previous);
            if(!File.Exists(Own(previous,Marker)))throw new IOException("No previous version of Desktop Studio is kept.");
            Version version=null;try{version=ParseVersion(File.ReadAllText(Own(previous,"version.txt")));}catch(IOException){}
            var registration=new Registration();
            string stage=Product+".install-"+Guid.NewGuid().ToString("N");
            try{
                string[] files=StageFrom(previous,stage);
                Change(Product,stage,files,()=>ReleaseInstalled(false),()=>registration.Apply(false,version),registration.Undo);
            }finally{if(Directory.Exists(stage))DeletePrivate(stage);}
            Log("Restored version "+version+" from "+previous+".");
            return version;
        }
    }
    // Studio.exe --app-themes-revert-all removes the Discord theme and its enabled entries from every
    // client mod and resets Spicetify from the Desktop Studio theme. It runs before files move, with a
    // timeout; any failure is logged and never blocks the uninstall.
    const string RevertThemesCommand="--app-themes-revert-all";
    internal static bool Contains(byte[] data,byte[] part)
    {
        for(int i=0;i+part.Length<=data.Length;i++){
            int j=0;while(j<part.Length&&data[i+j]==part[j])j++;
            if(j==part.Length)return true;
        }
        return false;
    }
    static bool RevertThemesWithStudio()
    {
        string studio=Own(Product,"Studio.exe");
        try{
            // An older Studio without the command would open the editor instead, so look for it first.
            if(!File.Exists(studio)||!Contains(File.ReadAllBytes(studio),Encoding.Unicode.GetBytes(RevertThemesCommand))){
                Log("The installed Studio.exe has no "+RevertThemesCommand+"; Setup removes the app themes itself.");
                return false;
            }
            if(TestRoot!=null){Record("tool|Studio.exe|"+RevertThemesCommand);return true;}
            using(var p=Process.Start(new ProcessStartInfo(studio,RevertThemesCommand){UseShellExecute=false,CreateNoWindow=true,WorkingDirectory=Product})){
                if(!p.WaitForExit(60000)){
                    Log("Studio.exe "+RevertThemesCommand+" did not finish within a minute and was stopped.");
                    try{p.Kill();p.WaitForExit(5000);}catch(Exception){}
                    return false;
                }
                if(p.ExitCode!=0){Log("Studio.exe "+RevertThemesCommand+" exited with "+p.ExitCode+".");return false;}
            }
            Log("Removed the app themes with Studio.exe "+RevertThemesCommand+".");
            return true;
        }catch(Exception e){Log("Could not run Studio.exe "+RevertThemesCommand+": "+e.Message);return false;}
    }
    static void AfterUninstall(bool themesReverted)
    {
        try{DeletePrevious(PreviousFolder);}catch(Exception e){Log("Could not remove the kept previous version: "+e.Message);}
        if(!themesReverted)try{
            if(TestRoot!=null)RevertAppThemes(Path.Combine(TestRoot,"Roaming"),Path.Combine(TestRoot,"Local"),Path.Combine(TestRoot,"Home"));
            else RevertAppThemes(Environment.GetFolderPath(Environment.SpecialFolder.ApplicationData),
                Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData),Environment.GetFolderPath(Environment.SpecialFolder.UserProfile));
        }catch(Exception e){Log("Could not remove the app themes: "+e);}
        CleanTempInstallers();
    }
    // After an interactive install: start again what was stopped, and open the editor.
    static void FinishInteractive(bool uninstall)
    {
        if(uninstall){lock(Stopped)Stopped.Clear();return;}
        Process runtime;var started=RestartStopped(out runtime);if(runtime!=null)runtime.Dispose();
        if(!started.Any(r=>r.Name=="Studio")){var p=Launch(Own(Product,"Studio.exe"),"");if(p!=null)p.Dispose();}
    }

    // ---------------------------------------------------------------- app themes
    // The same locations Studio's AppThemes writes to.
    const string DiscordTheme="DesktopStudio.theme.css";
    static readonly string[][] DiscordMods={
        new[]{"Vencord","themes",@"settings\settings.json"},new[]{"Equicord","themes",@"settings\settings.json"},
        new[]{"equibop","themes",@"settings\settings.json"},new[]{"vesktop","themes",@"settings\settings.json"},
        new[]{"BetterDiscord","themes",@"data\stable\themes.json"}};
    static readonly System.Text.RegularExpressions.Regex ModFolder=new System.Text.RegularExpressions.Regex(
        @"(vencord|equicord|equibop|vesktop|betterdiscord|legcord|armcord|discord.?mod)",System.Text.RegularExpressions.RegexOptions.IgnoreCase);
    static void RevertAppThemes(string appData,string localAppData,string home)
    {
        var seen=new HashSet<string>(Paths);
        foreach(var m in DiscordMods){
            string root=Path.Combine(appData,m[0]);if(!Directory.Exists(root))continue;
            seen.Add(root);
            RemoveDiscordTheme(Path.Combine(root,m[1]));
            UnlistDiscordTheme(Path.Combine(root,m[2]),m[0]=="BetterDiscord");
        }
        try{
            if(Directory.Exists(appData))foreach(string dir in Directory.GetDirectories(appData))
                if(!seen.Contains(dir)&&ModFolder.IsMatch(Path.GetFileName(dir)))RemoveDiscordTheme(Path.Combine(dir,"themes"));
        }catch(IOException){}catch(UnauthorizedAccessException){}
        RemoveSteamThemes();
        string spice=Directory.Exists(Path.Combine(appData,"spicetify"))?Path.Combine(appData,"spicetify"):
                     Directory.Exists(Path.Combine(home,".spicetify"))?Path.Combine(home,".spicetify"):null;
        if(spice==null)return;
        string folder=Path.Combine(spice,"Themes","DesktopStudio");
        if(SpicetifyCurrent(spice)){
            string cli=SpicetifyCli(localAppData);
            if(cli==null){Log("Spicetify still uses the Desktop Studio theme and its command was not found; its theme folder is kept.");return;}
            RunTool(cli,"config current_theme SpicetifyDefault color_scheme green-dark");
            RunTool(cli,"apply");
        }
        if(!SpicetifyCurrent(spice)&&Directory.Exists(folder)){Directory.Delete(folder,true);Log("Removed "+folder+".");}
    }
    static void RemoveSteamThemes()
    {
        try{
            if(TestRoot!=null)return;
            string steam=null;
            using(var key=Registry.CurrentUser.OpenSubKey(@"Software\Valve\Steam"))
                if(key!=null)steam=key.GetValue("SteamPath") as string;
            if(String.IsNullOrWhiteSpace(steam))return;
            steam=steam.Replace('/','\\');
            foreach(string rel in new[]{@"millennium\themes\DesktopStudio",@"steamui\skins\DesktopStudio"}){
                string folder=Path.Combine(steam,rel);
                if(!Directory.Exists(folder))continue;
                string skinJson=Path.Combine(folder,"skin.json");
                if(File.Exists(skinJson)&&File.ReadAllText(skinJson).Contains("\"DesktopStudio\"")){
                    Directory.Delete(folder,true);
                    Log("Removed "+folder+".");
                }
            }
        }catch(Exception e){Log("Could not remove Steam theme: "+e.Message);}
    }
    static void RemoveDiscordTheme(string themes)
    {
        string file=Path.Combine(themes,DiscordTheme);
        try{if(File.Exists(file)&&File.ReadAllText(file).Contains("@name Desktop Studio")){File.Delete(file);Log("Removed "+file+".");}}
        catch(IOException e){Log("Could not remove "+file+": "+e.Message);}catch(UnauthorizedAccessException e){Log("Could not remove "+file+": "+e.Message);}
    }
    static void UnlistDiscordTheme(string settingsFile,bool betterDiscord)
    {
        try{
            if(!File.Exists(settingsFile))return;
            var json=new System.Web.Script.Serialization.JavaScriptSerializer{MaxJsonLength=Int32.MaxValue};
            var settings=json.Deserialize<Dictionary<string,object>>(File.ReadAllText(settingsFile));
            if(settings==null)return;
            bool changed=false;
            if(betterDiscord)changed=settings.Remove("Desktop Studio");
            else{
                object raw;
                if(settings.TryGetValue("enabledThemes",out raw)&&raw is System.Collections.IEnumerable&&!(raw is string)){
                    var list=((System.Collections.IEnumerable)raw).OfType<object>().Select(o=>Convert.ToString(o,CultureInfo.InvariantCulture)).ToList();
                    if(list.RemoveAll(x=>x==DiscordTheme)>0){settings["enabledThemes"]=list.ToArray();changed=true;}
                }
            }
            if(!changed)return;
            string temp=settingsFile+".desktop-studio.tmp";
            File.WriteAllText(temp,json.Serialize(settings),new UTF8Encoding(false));
            File.Replace(temp,settingsFile,null);
            Log("Turned the Desktop Studio theme off in "+settingsFile+".");
        }catch(Exception e){Log("Could not update "+settingsFile+": "+e.Message);}
    }
    static bool SpicetifyCurrent(string root)
    {
        try{
            string config=Path.Combine(root,"config-xpui.ini");
            return File.Exists(config)&&System.Text.RegularExpressions.Regex.IsMatch(File.ReadAllText(config),@"^\s*current_theme\s*=\s*DesktopStudio\s*$",
                System.Text.RegularExpressions.RegexOptions.Multiline|System.Text.RegularExpressions.RegexOptions.IgnoreCase);
        }catch(IOException){return false;}
    }
    static string SpicetifyCli(string localAppData)
    {
        string installed=Path.Combine(localAppData,"spicetify","spicetify.exe");
        if(File.Exists(installed))return installed;
        if(TestRoot!=null)return null;
        foreach(var dir in (Environment.GetEnvironmentVariable("PATH")??"").Split(';')){
            try{string candidate=Path.Combine(dir.Trim(),"spicetify.exe");if(File.Exists(candidate))return candidate;}
            catch(ArgumentException){}
        }
        return null;
    }

    // ---------------------------------------------------------------- self-test
    static void Check(bool ok,string message){if(!ok)throw new InvalidOperationException(message);}
    static void CheckHiddenEditorClose()
    {
        string prefix="Desktop Studio Editor | "+Guid.NewGuid().ToString("N")+" | ";
        using(var hidden=new Form{Text=prefix+"layout.json",ShowInTaskbar=false})
        using(var current=Process.GetCurrentProcess()){
            bool closed=false;
            hidden.FormClosed+=delegate{closed=true;};
            IntPtr handle=hidden.Handle;
            Check(!CloseOwnedWindow(current,prefix,false,0x0010),"An exact title must match the whole window name");
            Check(CloseOwnedWindow(current,prefix,true,0x0010),"Find the hidden editor by process and profile prefix");
            Application.DoEvents();
            Check(closed,"The hidden editor processed its close request");
        }
    }
    static void UnitTests(string temp)
    {
        // Update-check throttle: shorter than the runtime's 6 h timer, separate short failure backoff.
        var now=new DateTime(2026,11,23,12,0,0,DateTimeKind.Utc);
        Check(ShouldCheck(now,null,null) && !ShouldCheck(now,now.AddHours(-5),null) && ShouldCheck(now,now.AddHours(-5.75),null) &&
              !ShouldCheck(now,null,now.AddMinutes(-5)) && ShouldCheck(now,now.AddHours(-7),now.AddMinutes(-20)) && ShouldCheck(now,now.AddHours(3),null),"update check throttle and failure backoff");
        // Restart arguments keep the profile and drop one-shot helpers.
        Check(RelaunchArgs("Runtime","\"C:\\A B\\Runtime.exe\" --startup --profile \"C:\\p q\\layout.json\"")=="--profile \"C:\\p q\\layout.json\"","runtime restart keeps its profile");
        Check(RelaunchArgs("Runtime","Runtime.exe --restore-native-taskbar 12 34")==null && RelaunchArgs("Runtime","Runtime.exe --stop")==null,"recovery helpers are not restarted");
        Check(RelaunchArgs("Runtime","\"C:\\x\\Runtime.exe\"")=="" && RelaunchArgs("Runtime","Runtime.exe --safe")=="--safe","runtime defaults");
        Check(RelaunchArgs("Panels","Panels.exe --panel start --profile x --parent 4 --preload")==null && RelaunchArgs("Panels","Panels.exe --panel clock --profile \"a b\"")=="--panel clock --profile \"a b\"","panels owned by the runtime are left to it");
        Check(RelaunchArgs("QmlHost","QmlHost.exe --run \"C:\\s\\bar\" --parent 4 --stop-event DesktopStudio.QmlHost.Stop.bar")==null && RelaunchArgs("QmlHostCore","QmlHostCore.exe --run x")==null,"QML shell hosts are restarted by the runtime, not by setup");
        Check(RelaunchArgs("Studio","Studio.exe --apply-app-themes --profile x")==null && RelaunchArgs("Studio","Studio.exe --profile x")=="--profile x" && RelaunchArgs("Media","Media.exe")==null,"studio restart");
        string tricky="a \"quoted\" path\\ end\\";
        var round=SplitCommandLine("x.exe "+QuoteArg(tricky)+" "+QuoteArg(""));
        Check(round.Length==3 && round[1]==tricky && round[2]=="","argument quoting round trip");
        Check(NeedsTaskbarRestore(9) && !NeedsTaskbarRestore(0),"a forced stop that leaves a taskbar hidden restores it");
        // Restarts always use the installed path, so the runtime never needs --takeover.
        Check(Paths.Equals(Path.GetDirectoryName(Path.Combine(Product,"Runtime.exe")),Product),"restarts launch the installed runtime");
        byte[] flag=Encoding.Unicode.GetBytes(RevertThemesCommand);
        Check(Contains(Encoding.Unicode.GetBytes("x"+RevertThemesCommand+"y"),flag) && !Contains(Encoding.Unicode.GetBytes("--app-themes"),flag),"Studio revert command probe");
        // Rotating log.
        string log=Path.Combine(temp,"logs","setup.log");
        for(int i=0;i<12;i++)WriteLog(log,"entry "+i+" "+new string('x',60),100);
        Check(File.Exists(log) && File.Exists(log+".1") && File.Exists(log+".2") && !File.Exists(log+".3") && File.ReadAllText(log).Contains("entry 11"),"setup.log rotation");
        // Update verification: checksum manifest, Mark of the Web, publisher.
        string candidate=Path.Combine(temp,"cand","DesktopStudioSetup.exe");Directory.CreateDirectory(Path.GetDirectoryName(candidate));
        File.WriteAllBytes(candidate,Encoding.ASCII.GetBytes("not a real installer "+Guid.NewGuid()));
        string sha=Sha256(candidate),manifest=ManifestFor(candidate);
        Check(Path.GetFileName(manifest)=="DesktopStudioSetup.sha256.json","manifest name");
        bool refused=false;try{ReadManifest(manifest);}catch(InvalidDataException){refused=true;}Check(refused,"a missing manifest is refused");
        File.WriteAllText(manifest,"{\"version\":\"2026.11.23.1200\",\"file\":\"DesktopStudioSetup.exe\",\"sha256\":\""+sha+"\"}");
        var m=ReadManifest(manifest);Check(m.Version==new Version(2026,11,23,1200)&&m.Sha256==sha,"manifest parse");
        VerifyCandidate(candidate,m.Sha256,new string[0],null);
        refused=false;try{VerifyCandidate(candidate,new string('0',64),new string[0],null);}catch(InvalidDataException){refused=true;}Check(refused,"a checksum mismatch is refused");
        Check(ZoneOf(candidate)==-1,"no zone marker");
        WriteZone(candidate,2);Check(ZoneOf(candidate)==2,"zone read");VerifyCandidate(candidate,sha,new string[0],null);
        WriteZone(candidate,3);
        refused=false;try{VerifyCandidate(candidate,sha,new string[0],null);}catch(InvalidDataException){refused=true;}
        Check(refused&&!SignedValid(candidate),"an unsigned download from the internet is refused");
        // Kept previous version and file rollback.
        string root=Path.Combine(temp,"keep-app"),stage=Path.Combine(temp,"keep-stage"),previous=root+".previous";
        Action idle=delegate{};
        Action<string,string> put=delegate(string name,string contents){string f=Own(stage,name);Directory.CreateDirectory(Path.GetDirectoryName(f));File.WriteAllText(f,contents);};
        put("Runtime.exe","v1");put("version.txt","1.0");Change(root,stage,new[]{"Runtime.exe","version.txt"},idle,idle,idle,null,null,previous);
        Check(!Directory.Exists(previous),"a fresh install keeps no previous version");
        put("Runtime.exe","v2");put("version.txt","2.0");put("new.dll","n");Change(root,stage,new[]{"Runtime.exe","version.txt","new.dll"},idle,idle,idle,null,null,previous);
        Check(File.ReadAllText(Path.Combine(previous,"Runtime.exe"))=="v1" && File.Exists(Path.Combine(previous,Marker)) && File.ReadAllText(Path.Combine(root,"Runtime.exe"))=="v2","an update keeps the previous version");
        string rollStage=Path.Combine(temp,"roll-stage");
        Change(root,rollStage,StageFrom(previous,rollStage),idle,idle,idle);
        Check(File.ReadAllText(Path.Combine(root,"Runtime.exe"))=="v1" && !File.Exists(Path.Combine(root,"new.dll")) && File.Exists(Path.Combine(previous,"Runtime.exe")),"rollback restores the previous files");
        string stranger=Path.Combine(temp,"stranger");Directory.CreateDirectory(stranger);File.WriteAllText(Path.Combine(stranger,"mine.txt"),"x");
        refused=false;try{DeletePrevious(stranger);}catch(IOException){refused=true;}
        Check(refused&&File.Exists(Path.Combine(stranger,"mine.txt")),"only a Desktop Studio backup is deleted");
        DeletePrevious(previous);Check(!Directory.Exists(previous),"the kept version is removable");
        Check(RollbackPrompt("1.0",new Version(2,0),true).Contains("Desktop Studio 2.0 closed unexpectedly") && RollbackPrompt("1.0",new Version(2,0),true).Contains("back to Desktop Studio 1.0") &&
              RollbackPrompt("1.0",null,true).StartsWith("Desktop Studio closed") && RollbackPrompt("1.0",null,false)=="Go back to Desktop Studio 1.0? Its windows will close and start again.","rollback prompts");
    }
    static int RunChild(string root,string arguments)
    {
        var start=new ProcessStartInfo(Source,arguments){UseShellExecute=false,CreateNoWindow=true};
        start.EnvironmentVariables["DESKTOPSTUDIO_SETUP_TEST_ROOT"]=root;
        using(var p=Process.Start(start)){
            if(!p.WaitForExit(240000)){try{p.Kill();}catch(Exception){}throw new TimeoutException("Setup "+arguments+" timed out in the test root.");}
            return p.ExitCode;
        }
    }
    static int Count(string text,string part){int n=0,at=0;while((at=text.IndexOf(part,at,StringComparison.Ordinal))>=0){n++;at+=part.Length;}return n;}
    // Runs this installer end to end in a scratch TestRoot: install, failed and successful background
    // updates, rollback of a build that does not stay up, idle deferral, check stamps and uninstall.
    static void EndToEndTest()
    {
        string root=Path.Combine(Path.GetTempPath(),"DesktopStudio-setup-e2e-"+Guid.NewGuid().ToString("N").Substring(0,12));
        string reg=TestRegistryRoot(root),settings=reg+@"Software\DesktopStudio";
        string product=Path.Combine(root,"Programs","DesktopStudio"),actions=Path.Combine(root,"actions.txt");
        string marker=Path.Combine(product,Marker),version=Path.Combine(product,"version.txt");
        Version payload=PayloadVersion();
        Func<string> acts=()=>File.Exists(actions)?File.ReadAllText(actions):"";
        Action clear=()=>{if(File.Exists(actions))File.Delete(actions);};
        Func<string,object> setting=n=>{using(var k=Registry.CurrentUser.OpenSubKey(settings))return k==null?null:k.GetValue(n);};
        Action<string,bool> flag=(name,on)=>{string f=Path.Combine(root,name);if(on)File.WriteAllText(f,"");else if(File.Exists(f))File.Delete(f);};
        Directory.CreateDirectory(root);
        try{
            string roaming=Path.Combine(root,"Roaming"),vencord=Path.Combine(roaming,"Vencord");
            Directory.CreateDirectory(Path.Combine(vencord,"themes"));Directory.CreateDirectory(Path.Combine(vencord,"settings"));
            File.WriteAllText(Path.Combine(vencord,"themes",DiscordTheme),"/**\n * @name Desktop Studio\n */\n:root{}");
            File.WriteAllText(Path.Combine(vencord,"themes","other.css"),"keep");
            File.WriteAllText(Path.Combine(vencord,"settings","settings.json"),"{\"enabledThemes\":[\"other.css\",\""+DiscordTheme+"\"],\"keep\":1}");
            string spice=Path.Combine(roaming,"spicetify"),spiceTheme=Path.Combine(spice,"Themes","DesktopStudio");
            Directory.CreateDirectory(spiceTheme);File.WriteAllText(Path.Combine(spiceTheme,"color.ini"),"[Base]");
            File.WriteAllText(Path.Combine(spice,"config-xpui.ini"),"[Setting]\ncurrent_theme = SpicetifyDefault\n");

            Check(RunChild(root,"--finish-install -1")==0 && File.Exists(marker) && File.Exists(Path.Combine(product,"Runtime.exe")),"e2e install into the test root");
            Check(acts().Contains("launch|Studio.exe|") && File.Exists(Path.Combine(root,"logs","setup.log")),"e2e interactive install opens the editor and writes setup.log");
            File.WriteAllLines(Path.Combine(root,"running.txt"),new[]{
                "Runtime|\""+Path.Combine(product,"Runtime.exe")+"\" --startup --profile \"C:\\Profiles\\my layout.json\"",
                "Runtime|\""+Path.Combine(product,"Runtime.exe")+"\" --restore-native-taskbar 10 20",
                "Panels|\""+Path.Combine(product,"Panels.exe")+"\" --panel start --profile x --parent 42 --preload",
                "Panels|\""+Path.Combine(product,"Panels.exe")+"\" --panel clock --profile x"});
            const string runtimeLaunch="launch|Runtime.exe|--profile \"C:\\Profiles\\my layout.json\"";

            clear();flag("block-release",true);
            Check(RunChild(root,"--update-quietly")!=0,"e2e blocked background update fails");
            string a=acts();
            Check(Count(a,runtimeLaunch)==1 && a.Contains("launch|Panels.exe|--panel clock --profile x") && !a.Contains("--parent 42") && !a.Contains("restore-native-taskbar"),
                "e2e failed background update restarts the runtime and panels it stopped, once, with their profile");
            flag("block-release",false);

            clear();
            Check(RunChild(root,"--finish-install -1")==0 && Count(acts(),runtimeLaunch)==1 && acts().Contains("launch|Studio.exe|"),"e2e interactive reinstall restarts the runtime for every layout");

            File.WriteAllText(version,"2000.1.1.1");
            clear();flag("unhealthy",true);
            Check(RunChild(root,"--update-quietly")==3,"e2e an update that does not stay up reports rollback");
            Check(File.ReadAllText(version).Trim()=="2000.1.1.1","e2e rollback restored the previous version");
            Check((setting("SkippedVersion") as string)==payload.ToString(),"e2e the failed version is skipped by later checks");
            Check(Count(acts(),runtimeLaunch)==2 && acts().Contains("notice|") && acts().Contains("health|"),"e2e runtime restarted after update and after rollback, with a notice");
            flag("unhealthy",false);

            clear();flag("busy",true);
            Check(RunChild(root,"--update-quietly --when-idle")==0 && File.ReadAllText(version).Trim()=="2000.1.1.1" && !acts().Contains("stop|"),"e2e a mid-session update waits while the session is in use");
            flag("busy",false);
            clear();File.WriteAllText(Path.Combine(root,"stop-exit"),"9");
            Check(RunChild(root,"--update-quietly --when-idle")==0 && ParseVersion(File.ReadAllText(version))==payload &&
                  File.ReadAllText(Path.Combine(product+".previous","version.txt")).Trim()=="2000.1.1.1","e2e an idle update applies and keeps the previous version");
            Check(acts().Contains("notice|Desktop Studio updated to "+payload) && Count(acts(),runtimeLaunch)==1,"e2e update notice and restart");
            Check(acts().Contains("tool|Runtime.exe|--stop|9") && acts().Contains("tool|ShellSettings.exe|--restore"),"e2e a forced stop that leaves a taskbar hidden restores it");
            File.Delete(Path.Combine(root,"stop-exit"));

            // Update-check stamps: written only after a successful check; failures back off briefly.
            string src=Path.Combine(root,"src","DesktopStudioSetup.exe");Directory.CreateDirectory(Path.GetDirectoryName(src));File.Copy(Source,src);
            using(var k=Registry.CurrentUser.CreateSubKey(settings)){k.SetValue("UpdateSource",src);k.DeleteValue("LastUpdateCheck",false);k.DeleteValue("LastUpdateFailure",false);}
            Check(RunChild(root,"--check-for-updates --quiet")==0 && setting("LastUpdateCheck")==null && setting("LastUpdateFailure")!=null,"e2e a failed check records only a failure stamp");
            File.WriteAllText(ManifestFor(src),"{\"version\":\""+payload+"\",\"sha256\":\""+Sha256(src)+"\"}");
            Check(RunChild(root,"--check-for-updates --quiet")==0 && setting("LastUpdateCheck")==null,"e2e checks back off after a failure");
            using(var k=Registry.CurrentUser.CreateSubKey(settings))k.DeleteValue("LastUpdateFailure",false);
            clear();
            Check(RunChild(root,"--check-for-updates --quiet")==0 && setting("LastUpdateCheck")!=null && setting("LastUpdateFailure")==null && !acts().Contains("launch|"),"e2e a successful check writes its stamp and finds the copy current");

            // After a crash loop the runtime's recovery helper starts --rollback --after-crash: declining changes
            // nothing; accepting restores the kept version, restarts what it stopped and skips the crashed build.
            using(var k=Registry.CurrentUser.CreateSubKey(settings))k.DeleteValue("SkippedVersion",false);
            clear();flag("decline",true);
            Check(RunChild(root,"--rollback --after-crash")==0 && ParseVersion(File.ReadAllText(version))==payload && setting("SkippedVersion")==null &&
                  acts().Contains("confirm|Desktop Studio "+payload+" closed unexpectedly") && !acts().Contains("launch|"),"e2e a declined crash-loop rollback changes nothing");
            flag("decline",false);clear();
            Check(RunChild(root,"--rollback --after-crash")==0 && File.ReadAllText(version).Trim()=="2000.1.1.1" && Directory.Exists(product+".previous"),"e2e a crash-loop rollback restores the kept version");
            Check((setting("SkippedVersion") as string)==payload.ToString() && Count(acts(),runtimeLaunch)==1 && acts().Contains("confirm|"),"e2e a crash-loop rollback skips the crashed build and restarts the runtime");
            Check(RunChild(root,"--rollback --bogus")!=0,"e2e unknown rollback options are refused");

            clear();flag("fail-register",true);
            Check(RunChild(root,"--finish-uninstall -1")!=0 && File.Exists(marker) && !acts().Contains("backend|") && Count(acts(),runtimeLaunch)==1,
                "e2e a failed uninstall keeps the backend and restarts the runtime");
            flag("fail-register",false);
            Directory.CreateDirectory(Path.Combine(root,"Temp","DesktopStudioUpdate"));
            File.WriteAllText(Path.Combine(root,"Temp","DesktopStudioUpdate","DesktopStudioSetup-1.0-old.exe"),"stale");
            clear();
            Check(RunChild(root,"--finish-uninstall -1")==0 && !File.Exists(marker) && !Directory.Exists(product+".previous") && acts().Contains("backend|") && !acts().Contains("launch|"),
                "e2e uninstall removes files, the kept version and the backend, and starts nothing");
            // A payload Studio with --app-themes-revert-all is asked to revert (recorded here); an older one
            // falls back to Setup's own removal, checked on the fixtures.
            string vs=File.ReadAllText(Path.Combine(vencord,"settings","settings.json"));
            bool byStudio=acts().Contains("tool|Studio.exe|"+RevertThemesCommand);
            Check(byStudio || !File.Exists(Path.Combine(vencord,"themes",DiscordTheme)) && File.Exists(Path.Combine(vencord,"themes","other.css")) &&
                  !vs.Contains(DiscordTheme) && vs.Contains("other.css") && vs.Contains("keep") && !Directory.Exists(spiceTheme),"e2e uninstall reverts the Discord and Spicetify themes");
            Check(!byStudio || File.Exists(Path.Combine(vencord,"themes",DiscordTheme)),"e2e Setup's own removal runs only when Studio cannot revert");
            using(var k=Registry.CurrentUser.OpenSubKey(settings))Check(k==null,"e2e uninstall removes the settings key");
            Check(!File.Exists(Path.Combine(root,"Startup",StartupLink)) && !Directory.Exists(Path.Combine(root,"Temp","DesktopStudioUpdate")),"e2e uninstall removes sign-in startup and temporary installers");
        }finally{
            try{Registry.CurrentUser.DeleteSubKeyTree(reg.TrimEnd('\\'),false);}catch(Exception){}
            try{DropEmptyKey(@"Software\DesktopStudioSetupTest");}catch(Exception){}
            for(int i=0;i<10;i++){try{if(Directory.Exists(root))Directory.Delete(root,true);break;}catch(IOException){Thread.Sleep(300);}catch(UnauthorizedAccessException){Thread.Sleep(300);}}
        }
    }
    static void SelfTest(){
        string temp=Path.Combine(Path.GetTempPath(),"DesktopStudio-setup-test-"+Guid.NewGuid().ToString("N"));
        string root=Path.Combine(temp,"app"),stage=Path.Combine(temp,"stage"),registration=Path.Combine(temp,"registered");
        Directory.CreateDirectory(stage);
        Action idle=delegate{};
        Action<string,string> put=delegate(string name,string contents){string f=Own(stage,name);Directory.CreateDirectory(Path.GetDirectoryName(f));File.WriteAllText(f,contents);};
        try{
            Check(Newer(new Version(2026,11,22,10),new Version(2026,11,21,2359)) && !Newer(new Version(1,0),new Version(1,0)) &&
                  !Newer(new Version(1,0),new Version(1,1)) && Newer(new Version(1,0),null) && !Newer(null,null),"update version comparison");
            Check(StartupCommand(@"C:\Apps\DS")=="\"C:\\Apps\\DS\\Runtime.exe\" --startup","sign-in command");
            Check(Registration.EnabledRecord().Length==12 && Registration.EnabledRecord()[0]==2,"sign-in approval record");
            Check(Registration.IsDisabled(Registration.DisabledRecord()) && !Registration.IsDisabled(Registration.EnabledRecord()) && !Registration.IsDisabled(null),"sign-in disabled record");
            Check(IsFeed("https://example.test/feed.json") && !IsFeed("http://example.test/feed.json") && !IsFeed(@"C:\dist\DesktopStudioSetup.exe"),"update feed scheme");
            Version own=FileVersionOf(Source),payload=PayloadVersion();
            Check(own==null||payload==null||own==payload,"the installer's file version matches its payload version");
            CheckHiddenEditorClose();
            var old=new[]{"Studio.exe",@"sdk\one.txt"};var next=new[]{"Studio.exe",@"sdk\two.txt"};
            put(old[0],"one");put(old[1],"sdk");
            Change(root,stage,old,idle,()=>File.WriteAllText(registration,"one"),()=>File.Delete(registration));
            Check(File.ReadAllText(Own(root,"Studio.exe"))=="one"&&File.Exists(Own(root,Marker)),"fresh install");
            Directory.CreateDirectory(Own(root,"my-folder"));File.WriteAllText(Own(root,"notes.txt"),"keep");
            put(next[0],"two");put(next[1],"new");
            bool blocked=false;
            using(var held=new FileStream(Own(root,"Studio.exe"),FileMode.Open,FileAccess.Read,FileShare.None)){
                try{Change(root,stage,next,idle,idle,idle);}catch(IOException){blocked=true;}
            }
            Check(blocked&&File.ReadAllText(Own(root,"Studio.exe"))=="one"&&File.Exists(Own(root,old[1])),"lock preflight preserved installation");
            failedChange(root,stage,next,registration,old);
            put(next[0],"two");put(next[1],"new");
            Change(root,stage,next,idle,()=>File.WriteAllText(registration,"two"),idle);
            Check(File.ReadAllText(Own(root,next[0]))=="two"&&!File.Exists(Own(root,old[1]))&&File.Exists(Own(root,next[1])),"atomic update");
            put("notes.txt","overwrite");blocked=false;try{Change(root,stage,new[]{"notes.txt"},idle,idle,idle);}catch(IOException){blocked=true;}
            Check(blocked&&File.ReadAllText(Own(root,"notes.txt"))=="keep","unowned collision");
            bool escaped=false;try{Own(root,@"..\other");}catch(InvalidDataException){escaped=true;}Check(escaped,"external path rejection");
            bool failure=false;
            try{Change(root,null,null,idle,delegate{File.Delete(registration);throw new IOException("fixture unregister failure");},()=>File.WriteAllText(registration,"two"));}
            catch(IOException){failure=true;}
            Check(failure&&File.Exists(Own(root,Marker))&&File.Exists(Own(root,next[1]))&&File.ReadAllText(registration)=="two","uninstall rollback");
            Change(root,null,null,idle,()=>File.Delete(registration),idle);
            Check(!File.Exists(Own(root,Marker))&&!File.Exists(Own(root,next[0]))&&File.Exists(Own(root,"notes.txt"))&&Directory.Exists(Own(root,"my-folder"))&&!Directory.Exists(Own(root,"sdk"))&&!File.Exists(registration),"uninstall preserved unowned content");
            put("Studio.exe","reinstall");Change(root,stage,new[]{"Studio.exe"},idle,idle,idle);Check(File.ReadAllText(Own(root,"notes.txt"))=="keep","reinstall beside preserved files");
            string unrecovered=Path.Combine(temp,"rollback-app");put("Studio.exe","original");Change(unrecovered,stage,new[]{"Studio.exe"},idle,idle,idle);
            put("Studio.exe","update");bool recorded=false;
            try{Change(unrecovered,stage,new[]{"Studio.exe"},idle,delegate{throw new IOException("fixture registration failed");},delegate{throw new IOException("fixture registration rollback failed");});}catch(IOException e){recorded=e.Message.Contains("previous files");}
            var backup=Directory.GetDirectories(temp,"rollback-app.previous-*").Single();
            Check(recorded&&File.Exists(Own(backup,Marker))&&File.ReadAllText(Own(backup,"Studio.exe"))=="original","retained recovery snapshot");
            UnitTests(temp);
        }finally{DeletePrivate(temp);}
        if(PayloadVersion()!=null)EndToEndTest();
    }
    static void failedChange(string root,string stage,string[] next,string reg,string[] previous){
        bool failed=false;
        try{Change(root,stage,next,delegate{},delegate{File.WriteAllText(reg,"partial");throw new IOException("fixture registration failure");},()=>File.WriteAllText(reg,"one"));}
        catch(IOException){failed=true;}
        Check(failed&&File.ReadAllText(Own(root,"Studio.exe"))=="one"&&File.Exists(Own(root,previous[1]))&&!File.Exists(Own(root,next[1]))&&File.ReadAllText(reg)=="one"&&File.ReadAllLines(Own(root,Marker)).Contains(previous[1]),"update rollback restored original files, marker and registration");
    }
    static void ContinueInTemp(string verb){
        string folder=MaintenanceFolder;NoLink(folder);Directory.CreateDirectory(folder);
        string file=Own(folder,"maintenance-"+Guid.NewGuid().ToString("N")+".exe");
        foreach(string old in Directory.EnumerateFiles(folder,"maintenance-*.exe"))try{
            Guid id;if(Guid.TryParseExact(Path.GetFileNameWithoutExtension(old).Substring("maintenance-".Length),"N",out id)){NoLink(old);File.Delete(old);}
        }catch(IOException){}catch(UnauthorizedAccessException){}
        File.Copy(Source,file);
        using(var me=Process.GetCurrentProcess())Process.Start(new ProcessStartInfo(file,verb+" "+me.Id){UseShellExecute=false});
    }

    // ---------------------------------------------------------------- entry point
    [STAThread]static int Main(string[] args){
        bool quiet=TestRoot!=null||args.Contains("--self-test")||args.Contains("--extract")||args.Contains("--version")||args.Contains("--quiet")||args.Contains("--update-quietly");
        bool operation=!(args.Contains("--self-test")||args.Contains("--extract")||args.Contains("--version"));
        AppDomain.CurrentDomain.UnhandledException+=delegate(object sender,UnhandledExceptionEventArgs e){
            Log("Unhandled exception: "+e.ExceptionObject);
            try{Process p;RestartStopped(out p);}catch(Exception){}
        };
        Application.SetUnhandledExceptionMode(UnhandledExceptionMode.CatchException);
        Application.ThreadException+=delegate(object sender,ThreadExceptionEventArgs e){Log("Unhandled UI exception: "+e.Exception);};
        if(operation)Log("Setup "+FileVersionOf(Source)+" started from "+Source+": "+String.Join(" ",args));
        try{
            if(args.Length==1&&args[0]=="--self-test"){SelfTest();Console.WriteLine("PASS installer fresh install, update, locks, rollback, retained ownership, collision, uninstall recovery, restart, health rollback, crash-loop rollback, update trust, stamps, logging and end-to-end TestRoot lifecycle");return 0;}
            if(args.Length==2&&args[0]=="--extract"){
                if(Directory.Exists(args[1])&&Directory.EnumerateFileSystemEntries(args[1]).Any())throw new IOException("Extract into an empty directory.");
                Extract(args[1]);return 0;
            }
            if(args.Length==1&&args[0]=="--version"){var v=PayloadVersion();Console.WriteLine(v==null?"":v.ToString());return v==null?1:0;}
            Application.EnableVisualStyles();
            int fromAt=Array.IndexOf(args,"--from");
            if(fromAt>=0 && fromAt+1<args.Length){Origin=Path.GetFullPath(args[fromAt+1]);args=args.Where((a,i)=>i!=fromAt && i!=fromAt+1).ToArray();}
            if(args.Length>=1&&args[0]=="--check-for-updates")return CheckForUpdates(args.Contains("--quiet"),args.Contains("--sign-in"));
            if(args.Length>=1&&args[0]=="--update-quietly"&&args.Skip(1).All(a=>a=="--when-idle"))return UpdateQuietly(args.Contains("--when-idle"));
            if(args.Length==2&&(args[0]=="--finish-install"||args[0]=="--finish-uninstall"||args[0]=="--finish-rollback")){
                int pid;if(!Int32.TryParse(args[1],out pid))throw new ArgumentException("Invalid parent process.");
                try{using(var p=Process.GetProcessById(pid))if(!p.WaitForExit(10000))throw new IOException("Previous setup is still running. Close it and retry.");}catch(ArgumentException){}
                if(args[0]=="--finish-rollback"){RollbackToPrevious();FinishInteractive(false);return 0;}
                bool remove=args[0]=="--finish-uninstall";
                Operate(remove,false);FinishInteractive(remove);return 0;
            }
            bool afterCrash=args.Length==2&&args[0]=="--rollback"&&args[1]=="--after-crash";
            if((args.Length==1&&args[0]=="--rollback")||afterCrash){
                string kept=Path.Combine(PreviousFolder,"version.txt");
                if(!File.Exists(Path.Combine(PreviousFolder,Marker)))throw new IOException("No previous version of Desktop Studio is kept.");
                string label=File.Exists(kept)?File.ReadAllText(kept).Trim():"the previous version";
                Version current=InstalledVersion();
                if(afterCrash)Log("The runtime of version "+current+" crashed repeatedly without ever staying up; offering version "+label+".");
                if(!Confirm(RollbackPrompt(label,current,afterCrash))){Log("Going back to "+label+" was declined.");return 0;}
                // A build rolled back after a crash loop is not offered again by update checks; a newer one is.
                if(afterCrash&&current!=null)WriteSetting("SkippedVersion",current.ToString());
                if(Paths.Equals(Path.GetDirectoryName(Source),Product))ContinueInTemp("--finish-rollback");else{RollbackToPrevious();FinishInteractive(false);}
                return 0;
            }
            bool uninstall=args.Length==1&&args[0]=="--uninstall";
            if(args.Length!=0&&!uninstall)throw new ArgumentException("Unknown setup command.");
            string prompt=uninstall?"Remove Desktop Studio? Its windows will close. Your saved profiles will be kept.":"Install Desktop Studio for your Windows account? Open Desktop Studio windows will close during an update.\n\n"+Product;
            if(MessageBox.Show(prompt,uninstall?"Uninstall Desktop Studio":"Desktop Studio Setup",MessageBoxButtons.OKCancel,MessageBoxIcon.Information)!=DialogResult.OK)return 0;
            if(Paths.Equals(Path.GetDirectoryName(Source),Product))ContinueInTemp(uninstall?"--finish-uninstall":"--finish-install");
            else{Operate(uninstall,false);FinishInteractive(uninstall);}
            return 0;
        }catch(Exception e){
            if(operation)Log("Setup failed: "+e);
            if(!quiet)MessageBox.Show(e.GetBaseException()==e?e.Message:e.Message+"\n"+e.GetBaseException().Message,"Desktop Studio Setup");else Console.Error.WriteLine(e);
            return 1;
        }finally{
            // Whatever happened, the bars, dock, widgets and panels this setup stopped come back.
            bool pending;lock(Stopped)pending=Stopped.Count>0;
            if(pending){
                Log("Starting again what this setup stopped.");
                try{Process p;RestartStopped(out p);if(p!=null)p.Dispose();}catch(Exception e){Log("Restart failed: "+e);}
            }
            if(operation)DeleteSelfLater();
        }
    }
}
