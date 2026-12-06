using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.Globalization;
using System.IO;
using System.Linq;
using System.Runtime.InteropServices;
using System.Text;
using System.Threading;
using System.Threading.Tasks;

namespace DesktopStudio.Addons {
    public sealed class Frame {
        public string label { get; set; } public string text { get; set; } public double? value { get; set; } public double? max { get; set; }
        public static Frame Status(string name,string msg) { return new Frame{label=name,text=msg}; }
    }
    public sealed class Demand { public string[] ids {get;set;} }
    public sealed class WidgetInput { public string id {get;set;} public string action {get;set;} public string instance {get;set;} }
    public sealed class Worker : IDisposable {
        readonly Installed item; Process child; Dictionary<string,object> lastData; bool answered;
        // A freshly started worker (wasmtime compiles the module first) gets a longer budget than steady frames.
        public const int FirstFrameMs=10000, FrameMs=2500;
        public Worker(Installed item) {this.item=item;}
        [DllImport("kernel32.dll")] static extern ulong GetTickCount64();
        static string Short(string s,int length) { return (s??"").Length<=length?s??"":s.Substring(0,length); }
        static string BoundedLine(TextReader r) {
            var line=new StringBuilder();
            for(int i=0;i<4096;i++) { int c=r.Read(); if(c<0) throw new EndOfStreamException("Worker exited."); if(c==10) return line.ToString(); if(c!=13) line.Append((char)c); }
            throw new InvalidDataException("Widget output exceeds 4096 characters.");
        }
        public Frame Next(WidgetInput input=null) {
            if(child==null) {
                var m=item.manifest; var entry=Path.Combine(Files.InstalledDir(item),m.entry);
                var exe=m.kind=="native"?Path.Combine(Files.Bin,"Addons.exe"):Path.Combine(Files.Bin,"wasmtime.exe");
                var args=m.kind=="native"?"--native-worker "+Files.Arg(m.id)+" --profile "+Files.Arg(Files.Profile):
                    "run -C cache=n -W fuel=500000000 -W max-memory-size=16777216 -W threads=n "+Files.Arg(entry);
                var si=new ProcessStartInfo(exe,args) {UseShellExecute=false, CreateNoWindow=true, RedirectStandardInput=true, RedirectStandardOutput=true, RedirectStandardError=true,WorkingDirectory=Files.InstalledDir(item)};
                child=Process.Start(si); answered=false;
                var errors=child.StandardError;
                Task.Run(delegate { try { var buffer=new char[512];while(errors.Read(buffer,0,buffer.Length)>0){} } catch(IOException){} catch(ObjectDisposedException){} });
            }
            var caps=item.manifest.capabilities??new string[0];
            if(input==null||lastData==null){
                lastData=new Dictionary<string,object>();
                if(caps.Contains("uptime")) lastData["uptimeSeconds"]=GetTickCount64()/1000;
                if(caps.Contains("clock")) lastData["unixSeconds"]=(long)(DateTime.UtcNow-new DateTime(1970,1,1)).TotalSeconds;
                Capabilities.Append(lastData,item.manifest);
            }
            var data=new Dictionary<string,object>(lastData);
            if(input!=null&&caps.Contains("input")) data["input"]=new{action=input.action,instance=input.instance};
            var p=child;
            var read=Task.Run(delegate {
                p.StandardInput.WriteLine(Files.Json.Serialize(data));p.StandardInput.Flush();return BoundedLine(p.StandardOutput);
            });
            if(!read.Wait(answered?FrameMs:FirstFrameMs)) {Dispose();throw new TimeoutException("Widget timed out.");}
            var f=Files.Json.Deserialize<Frame>(read.Result);
            answered=true;
            if(f==null || f.text==null) throw new InvalidDataException("Widget did not return a text value.");
            f.label=Short(f.label??item.manifest.name,70); f.text=Short(f.text,320);
            if(f.max<=0) f.max=null;
            return f;
        }
        public void Dispose() { var p=child; child=null; if(p!=null) {try{if(!p.HasExited)p.Kill();}catch(InvalidOperationException){}finally{p.Dispose();}} }
    }
    public sealed class Host {
        static readonly int[] RetrySeconds={5,30,120,600};
        public static int RetryAfterSeconds(int failures){return RetrySeconds[Math.Min(Math.Max(failures,1),RetrySeconds.Length)-1];}
        sealed class Slot: IDisposable {
            public Installed item; public Worker worker; public DateTime due; public int failures;
            public void Dispose(){worker.Dispose();}
            // One missed frame no longer pauses a widget for the whole session: retry after 5 s, 30 s,
            // 2 min, then every 10 min, and start over after the next good frame.
            public void Failed(Dictionary<string,Frame> frames,string id,string name,Exception e){
                worker.Dispose(); failures++;
                int wait=RetryAfterSeconds(failures);
                frames[id]=Frame.Status(name,"Paused · "+e.GetBaseException().Message+" · retrying in "+(wait<60?wait+" s":wait/60+" min"));
                due=DateTime.UtcNow.AddSeconds(wait);
            }
        }
        public static void Run(string dir,int parentPid) {
            Directory.CreateDirectory(dir); Directory.CreateDirectory(Files.Root);
            var inputs=Directory.CreateDirectory(Path.Combine(dir,"input"));
            var slots=new Dictionary<string,Slot>(); var frames=new Dictionary<string,Frame>();
            using(var signal=new AutoResetEvent(false))
            using(var demandWatch=new FileSystemWatcher(dir,"demand.json"))
            using(var inputWatch=new FileSystemWatcher(inputs.FullName,"*.json"))
            using(var settingWatch=new FileSystemWatcher(Files.Root,"settings.json"))
            using(var parent=parentPid>0?Process.GetProcessById(parentPid):null) {
                FileSystemEventHandler changed=(s,e)=>signal.Set(); RenamedEventHandler renamed=(s,e)=>signal.Set();
                foreach(var watch in new[]{demandWatch,settingWatch,inputWatch}) {
                    watch.Changed+=changed; watch.Renamed+=renamed; watch.Created+=changed; watch.Deleted+=changed; watch.EnableRaisingEvents=true;
                }
                if(parent!=null) {parent.Exited+=(s,e)=>signal.Set();parent.EnableRaisingEvents=true;}
                try {
                    while(parent==null || !parent.HasExited) {
                        string path=Path.Combine(dir,"demand.json"); var ids=new HashSet<string>();
                        Settings settings;
                        try{settings=Files.Load();if(File.Exists(path))ids.UnionWith((Files.Read<Demand>(path).ids??new string[0]).Take(64));}
                        catch(Exception){
                            foreach(var slot in slots.Values)slot.Dispose();
                            slots.Clear();frames.Clear();
                            Files.Write(Path.Combine(dir,"values.json"),"{}");
                            signal.WaitOne();continue;
                        }
                        bool dirty=false; var now=DateTime.UtcNow;
                        foreach(var id in slots.Keys.ToArray()) {
                            Installed installed;var slot=slots[id];
                            if(!ids.Contains(id)||!settings.installed.TryGetValue(id,out installed)||installed.hash!=slot.item.hash||(installed.manifest.kind=="native"&&!settings.allowNative)) {
                                slot.Dispose();slots.Remove(id);frames.Remove(id);dirty=true;
                            }
                        }
                        foreach(var id in frames.Keys.Where(x=>!ids.Contains(x)).ToArray()){frames.Remove(id);dirty=true;}
                        foreach(var id in ids) {
                            Installed item;
                            if(!settings.installed.TryGetValue(id,out item)||item.manifest.IsTheme()||(item.manifest.kind=="native"&&!settings.allowNative)){
                                if(!frames.ContainsKey(id)) {frames[id]=Frame.Status(id,"Disabled");dirty=true;}continue;
                            }
                            Slot slot; if(!slots.TryGetValue(id,out slot)) {slot=new Slot{item=item,worker=new Worker(item)};slots[id]=slot;}
                            if(slot.due>now)continue;
                            try{frames[id]=slot.worker.Next();slot.failures=0;slot.due=DateTime.UtcNow.AddSeconds(item.manifest.refreshSeconds);}
                            catch(Exception e){slot.Failed(frames,id,item.manifest.name,e);}
                            dirty=true;
                        }
                        foreach(var file in inputs.EnumerateFiles("*.json").OrderBy(x=>x.Name,StringComparer.Ordinal).Take(128)){
                            try{
                                if(file.Length>4096||(DateTime.UtcNow-file.LastWriteTimeUtc).TotalSeconds>15)continue;
                                var input=Files.Read<WidgetInput>(file.FullName);Slot slot;
                                if(input.action!="click"||input.id==null||!slots.TryGetValue(input.id,out slot)||slot.failures>0||!(slot.item.manifest.capabilities??new string[0]).Contains("input"))continue;
                                try{frames[input.id]=slot.worker.Next(input);}
                                catch(Exception e){slot.Failed(frames,input.id,slot.item.manifest.name,e);}
                                dirty=true;
                            }catch(IOException){}catch(ArgumentException){}finally{file.Delete();}
                        }
                        if(dirty || !File.Exists(Path.Combine(dir,"values.json"))) Files.Write(Path.Combine(dir,"values.json"),Files.Json.Serialize(frames));
                        var next=slots.Values.Select(s=>s.due).DefaultIfEmpty(DateTime.MaxValue).Min();
                        int ms=next==DateTime.MaxValue?Timeout.Infinite:(int)Math.Max(1,Math.Min(Int32.MaxValue,(next-DateTime.UtcNow).TotalMilliseconds));
                        signal.WaitOne(ms);
                    }
                }finally{foreach(var s in slots.Values)s.Dispose();}
            }
        }
    }
    public static class NativeWorker {
        [UnmanagedFunctionPointer(CallingConvention.Cdecl)] delegate IntPtr Render(IntPtr json);
        [DllImport("kernel32.dll",CharSet=CharSet.Unicode,SetLastError=true)] static extern IntPtr LoadLibraryEx(string file,IntPtr reserved,uint flags);
        [DllImport("kernel32.dll",CharSet=CharSet.Ansi,ExactSpelling=true)] static extern IntPtr GetProcAddress(IntPtr module,string name);
        [DllImport("kernel32.dll")] static extern bool FreeLibrary(IntPtr module);
        public static void Run(string entry) {
            var module=LoadLibraryEx(Path.GetFullPath(entry),IntPtr.Zero,0x1100);
            if(module==IntPtr.Zero)throw new IOException("Could not open native widget.");
            try{
                var address=GetProcAddress(module,"studio_render"); if(address==IntPtr.Zero)throw new InvalidDataException("Missing studio_render export.");
                var render=(Render)Marshal.GetDelegateForFunctionPointer(address,typeof(Render));string line;
                while((line=Console.ReadLine())!=null){
                    var bytes=Encoding.UTF8.GetBytes(line+"\0");var pin=GCHandle.Alloc(bytes,GCHandleType.Pinned);
                    try{var result=render(pin.AddrOfPinnedObject());if(result==IntPtr.Zero)break; int n=0;while(n<4096&&Marshal.ReadByte(result,n)!=0)n++;
                        if(n==4096)throw new InvalidDataException("Native result too large."); var a=new byte[n];Marshal.Copy(result,a,0,n);Console.WriteLine(Encoding.UTF8.GetString(a));Console.Out.Flush();
                    }finally{pin.Free();}
                }
            }finally{FreeLibrary(module);}
        }
    }
}
