using System;
using System.Collections.Concurrent;
using System.Collections.Generic;
using System.Diagnostics;
using System.Globalization;
using System.IO;
using System.Linq;
using System.Text;
using System.Threading;
using System.Web.Script.Serialization;

namespace DesktopStudio.Media
{
    sealed class Host:IDisposable
    {
        readonly string folder;
        readonly JavaScriptSerializer json=new JavaScriptSerializer();
        readonly AutoResetEvent wake=new AutoResetEvent(false);
        readonly ConcurrentQueue<Action> work=new ConcurrentQueue<Action>();
        readonly Stopwatch elapsed=Stopwatch.StartNew();
        long demandRetryAt=-1;
        int demandRetryDelay;
        FileSystemWatcher inputs;
        Process parent;
        volatile bool closed;
        SessionFeed session;
        AudioCapture audio;
        string audioDevice="", audioStatus="Off", lastCommand="", lastOutput="";
        int fps=30, audioEpoch;double audioGain=1,audioSmoothing=.4;
        bool dirty=true,quit,media,lyrics,visualizer;
        public Host(string path){folder=Path.GetFullPath(path);Directory.CreateDirectory(folder);}
        void Post(Action f){if(!closed){work.Enqueue(f);try{wake.Set();}catch(ObjectDisposedException){}}}
        void Dirty(){dirty=true;}
        static string StringValue(Dictionary<string,object> map,string name,string fallback)
        {object value;return map.TryGetValue(name,out value) && value!=null ? Convert.ToString(value,CultureInfo.InvariantCulture) : fallback;}
        static bool Flag(Dictionary<string,object> map,string name,bool fallback)
        {bool val;return Boolean.TryParse(StringValue(map,name,""),out val) ? val : fallback;}
        static double Number(Dictionary<string,object> map,string key,double fallback,double low,double high)
        {
            double value;
            return Double.TryParse(StringValue(map,key,""),NumberStyles.Float,CultureInfo.InvariantCulture,out value) && !Double.IsNaN(value) && !Double.IsInfinity(value)
                ? Math.Max(low,Math.Min(high,value)) : fallback;
        }
        Dictionary<string,object> Read(string name)
        {
            string path=Path.Combine(folder,name+".json");
            try {
                using(var stream=new FileStream(path,FileMode.Open,FileAccess.Read,FileShare.ReadWrite|FileShare.Delete))
                using(var reader=new StreamReader(stream))
                {return stream.Length<=(name=="state"?1024*1024:128*1024) ? json.Deserialize<Dictionary<string,object>>(reader.ReadToEnd()) : null;}
            }
            catch(FileNotFoundException){return null;}
            catch(DirectoryNotFoundException){return null;}
        }
        void Demand()
        {
            Dictionary<string,object> d;
            try{d=Read("demand");}
            catch(IOException){DeferDemand();return;}
            catch(UnauthorizedAccessException){DeferDemand();return;}
            demandRetryAt=-1;demandRetryDelay=0;
            if(d==null)d=new Dictionary<string,object>();
            media=Flag(d,"media",false);lyrics=Flag(d,"lyrics",false);visualizer=Flag(d,"visualizer",false);
            object chosen,known;d.TryGetValue("lyricProviders",out chosen);d.TryGetValue("lyricProvidersKnown",out known);
            bool providersChanged=LyricProviderChoice.Set(LyricProviderChoice.Parse(chosen,known));
            if(media || lyrics)
            {
                if(session==null)session=new SessionFeed(folder,Post,Dirty);
                session.Configure(lyrics,Flag(d,"online",true),StringValue(d,"preferredSource",""),Flag(d,"artwork",true),providersChanged);
            }
            else if(session!=null){session.Dispose();session=null;}
            string newDevice=StringValue(d,"device",""); int targetFps=StringValue(d,"fps","30")=="60" ? 60 : 30;
            double gain=Number(d,"gain",1,.25,4),smoothing=Number(d,"smoothing",.4,0,.95);
            if(audio!=null && (!visualizer || newDevice!=audioDevice || targetFps!=fps || gain!=audioGain || smoothing!=audioSmoothing))
            {++audioEpoch;audio.Dispose();audio=null;audioStatus="Off";}
            if(visualizer && audio==null)
            {
                audioDevice=newDevice;fps=targetFps;audioGain=gain;audioSmoothing=smoothing;int epoch=++audioEpoch;audioStatus="Starting";
                audio=new AudioCapture(audioDevice,fps,audioGain,audioSmoothing,s=>Post(delegate{if(epoch==audioEpoch){audioStatus=s;Dirty();}}));
            }
            Dirty();
        }
        void DeferDemand()
        {
            // A sharing violation can outlast the only file notification for this change.
            demandRetryDelay=demandRetryDelay==0?100:Math.Min(30000,2*demandRetryDelay);
            demandRetryAt=elapsed.ElapsedMilliseconds+demandRetryDelay;
        }
        void Command()
        {
            var d=Read("command");if(d==null)return;
            var id=StringValue(d,"id","");if(id.Length==0 || id==lastCommand)return;
            lastCommand=id;
            string cmd=StringValue(d,"action","");
            if(cmd=="stop"){quit=true;return;}
            if(cmd=="retry" || cmd=="reconnectPlayer")
            {
                if(session!=null){session.Dispose();session=null;}
                if(cmd=="retry" && audio!=null){++audioEpoch;audio.Dispose();audio=null;}
                Demand();
            }
            else if(session!=null && ((cmd!="offset" && cmd!="importLrc" && cmd!="retryLyrics") || session.MatchesExpected(d)))session.Command(cmd,StringValue(d,"value",""));
        }
        void Event(string name)
        {
            if(String.Equals(name,"demand.json",StringComparison.OrdinalIgnoreCase))Post(Demand);
            else if(String.Equals(name,"command.json",StringComparison.OrdinalIgnoreCase))Post(Command);
        }
        void Publish()
        {
            var d=new Dictionary<string,object>{
                {"version",1},{"workerPid",Process.GetCurrentProcess().Id},{"title",""},{"artist",""},{"album",""},{"current",""},{"next",""},{"previous",""},
                {"playing",false},{"source",""},{"status","Off"},{"audioStatus",audioStatus},{"visualizer",visualizer}
            };
            if(session!=null)session.Fill(d);
            string output=json.Serialize(d);
            if(output!=lastOutput){Library.Write(Path.Combine(folder,"state.json"),output);lastOutput=output;}
            dirty=false;
        }
        public int Run(int parentId)
        {
            if(parentId>0)
            {
                try{parent=Process.GetProcessById(parentId);parent.EnableRaisingEvents=true;parent.Exited+=(s,e)=>Post(delegate{quit=true;});if(parent.HasExited)return 0;}
                catch(ArgumentException){return 0;}
            }
            inputs=new FileSystemWatcher(folder,"*.json"){NotifyFilter=NotifyFilters.FileName|NotifyFilters.LastWrite};
            inputs.Changed+=(s,e)=>Event(e.Name);inputs.Created+=(s,e)=>Event(e.Name);inputs.Deleted+=(s,e)=>Event(e.Name);
            inputs.Renamed+=(s,e)=>Event(e.Name);inputs.Error+=(s,e)=>Post(Demand);inputs.EnableRaisingEvents=true;
            // A command left over from a previous worker must not control the new process.
            var existing=Read("command");if(existing!=null)lastCommand=StringValue(existing,"id","");
            Demand();
            int publishRetryDelay=0;
            while(!quit)
            {
                Action action;while(work.TryDequeue(out action))
                {
                    try{action();}catch(IOException){}catch(ArgumentException){}
                    if(quit)break;
                }
                if(quit)break;
                if(demandRetryAt>=0 && elapsed.ElapsedMilliseconds>=demandRetryAt)Demand();
                if(session!=null)session.Reconcile();
                if(dirty)
                {
                    try { Publish();publishRetryDelay=0; }
                    catch(IOException)
                    {
                        // Even a paused player may never send another event to retry the replacement.
                        publishRetryDelay=publishRetryDelay==0 ? 100 : Math.Min(30000,publishRetryDelay*2);
                    }
                }
                int delay=session!=null ? session.Deadline() : Timeout.Infinite;
                if(publishRetryDelay>0 && (delay==Timeout.Infinite || publishRetryDelay<delay))delay=publishRetryDelay;
                if(demandRetryAt>=0)
                {
                    int remaining=(int)Math.Max(0,demandRetryAt-elapsed.ElapsedMilliseconds);
                    if(delay==Timeout.Infinite || remaining<delay)delay=remaining;
                }
                if(!wake.WaitOne(delay) && (publishRetryDelay>0 || (session!=null && session.CueDue())))Dirty();
            }
            return 0;
        }
        public void Dispose()
        {
            closed=true;if(inputs!=null)inputs.Dispose();
            if(audio!=null)audio.Dispose();if(session!=null)session.Dispose();
            try
            {
                var saved=Read("state");object pid;
                if(saved!=null && saved.TryGetValue("workerPid",out pid) && Object.Equals(pid,Process.GetCurrentProcess().Id))
                {
                    File.Delete(Path.Combine(folder,"state.json"));
                    string art=Path.Combine(folder,"artwork.bin");if(File.Exists(art))File.Delete(art);
                }
            }catch(IOException){}catch(UnauthorizedAccessException){}
            if(parent!=null)parent.Dispose();wake.Dispose();
        }
    }

    class Program
    {
        static void Check(bool condition,string detail){if(!condition)throw new Exception("FAIL "+detail);}
        static void Test()
        {
            var test=Lyrics.Parse("[ar:example]\n[offset:100]\n[00:01.2][00:04.123]A\n[00:02.04]B\n[00:03.00]\n","file");
            Check(test.Cues.Count==4 && test.Cues[1].Line=="B" && test.Cues[2].Line=="","multiple stamps, sorting, blank cue");
            Check(test.Index(1.099)==-1 && test.Index(1.101)==0 && test.Index(1.941)==1 && test.Index(4.024)==3,"LRC time and offset");
            Check(Lyrics.Parse("First\nSecond","plain").Plain=="First\nSecond","plain fallback");
            var guess=Lyrics.Estimate("\nShort\nA much longer second line\n\nAfter the break\n",180,"plain");
            Check(guess.Estimated && guess.Cues.Count==3 && guess.Cues[0].Line=="Short" && guess.Cues[0].At>3 && guess.Cues[0].At<20 &&
                  guess.Cues[1].At-guess.Cues[0].At<guess.Cues[2].At-guess.Cues[1].At && guess.Cues[2].At<180-3 &&
                  guess.Index(guess.Cues[1].At+.01)==1,"untimed lyrics get estimated cue times");
            Check(Lyrics.Estimate("Line",0,"plain").Cues.Count==0 && Lyrics.Estimate("",200,"plain").Cues.Count==0,"no estimate without a length");
            var estimatedState=new Dictionary<string,object>();
            SessionFeed.FillLyrics(estimatedState,guess,"Short",true,true,true,guess.Cues[1].At+1,true);
            Check((string)estimatedState["lyricMode"]=="synced" && (string)estimatedState["current"]=="A much longer second line","estimated lyrics publish as synced lines");
            Check(Library.Key(" ARTist "," TITLE ")==Library.Key("artist","title"),"stable local lookup");
            var fft=new Spectrum();var bars=new byte[Spectrum.Bands];var wave=new byte[Spectrum.Wave];
            fft.Frame(48000,bars,wave);Check(bars.All(b=>b==0) && wave.All(b=>b==128),"silence");
            for(int i=0;i<Spectrum.Size;i++)fft.Push((float)Math.Sin(i*2*Math.PI*1000/48000));
            fft.Frame(48000,bars,wave);Check(bars.Max()>225 && bars[0]<80 && wave.Min()<20 && wave.Max()>235,"spectrum and waveform");
            LyricMatchTests.Run();
            LyricWordTiming.SelfTest();
            LyricProviders.SelfTest();
            LyricFallbackTests.Run();
            LyricSidecars.SelfTest();
            LyricPresentationTests.Run();
            LyricLibraryTests.Run();
            HostPublicationTests.Run();
            MediaSessionTests.Run();
            ProviderChoiceTest();
            EncodingRoundTrip();
            CrashLog.SelfTest("media");
            Console.WriteLine("PASS media playback, recording verification, timed lyric sources, import and cache tests");
        }
        static void VerifyPublicFixture(string directory)
        {
            directory=Path.GetFullPath(directory);
            Directory.CreateDirectory(directory);
            string artist="Rick Astley",title="Never Gonna Give You Up",album="Whenever You Need Somebody";
            var online=Library.Load(artist,title,album,213,true,CancellationToken.None,directory);
            Check(online.Cues.Count>0 && online.Source.Length>0,"public synced lyric lookup ("+online.Source+" / "+online.Status+")");
            var offline=Library.Load(artist,title,album,213,false,CancellationToken.None,directory);
            Check(offline.Cues.Count==online.Cues.Count && offline.Source==online.Source+" (cache)","offline cache with provider attribution");
            string local=Path.Combine(directory,"test-override.lrc");File.WriteAllText(local,"[00:05.00]Fixture");
            Library.Import(artist,title,local,directory);
            var result=Library.Load(artist,title,album,213,false,CancellationToken.None,directory);
            Check(result.Cues.Count==1 && result.Cues[0].Line=="Fixture" && result.Source=="local LRC","local lyric precedence");
            Console.WriteLine("PASS "+artist+" / "+title+" | "+online.Source+" | "+online.Cues.Count+" cues, offline replay and local override");
            foreach (int seconds in new[]{175,210})
            {
                var version=Library.Load("Caramella Girls","Caramelldansen","Supergott (Speedy Mixes)",seconds,true,CancellationToken.None,directory);
                Check(version.Cues.Count>0,"Caramelldansen "+seconds+"s version ("+version.Status+")");
                var replay=Library.Load("Caramella Girls","Caramelldansen","Supergott (Speedy Mixes)",seconds,false,CancellationToken.None,directory);
                Check(replay.Cues.Count==version.Cues.Count && replay.Source==version.Source+" (cache)","edition-specific offline playback");
                Console.WriteLine("PASS Caramella Girls / Caramelldansen | "+seconds+" s | "+version.Source+" | "+version.Cues.Count+" timed cues");
            }
            var ambiguous=Library.Load("Caramella Girls","Caramelldansen","",0,true,CancellationToken.None,directory);
            Check(ambiguous.Status=="ambiguous" && ambiguous.Cues.Count==0,"decline conflicting Caramelldansen versions without recording metadata");
            Console.WriteLine("PASS ambiguous recordings withheld when album and duration are missing");
        }
        static void VerifyPublicFallbacks()
        {
            Func<string,string> get=url=>LyricProviders.Download(url,CancellationToken.None);
            var gateway=LiriQo.Find(new LyricTrack("BTS","Dynamite","",199),get);
            Check(gateway!=null && Lyrics.Parse(gateway.Synced,"").Cues.Count>0,"public LiriQo timed recording");
            Console.WriteLine("PASS BTS / Dynamite | "+gateway.Source+" | "+Lyrics.Parse(gateway.Synced,"").Cues.Count+" timed cues");
            var catalog=LyricCatalog.Amll(new LyricTrack("戴愛玲","我不離開 (with A-Lin)","",258),get);
            Check(catalog!=null && Lyrics.Parse(catalog.Synced,"").Cues.Count>0,"public AMLL timed recording");
            Console.WriteLine("PASS Apple catalog ID "+catalog.Id+" | AMLL | "+Lyrics.Parse(catalog.Synced,"").Cues.Count+" timed cues");
        }
        // Media.exe --lookup <new-empty-directory> <artist> <title> [album] [seconds] [--spotify] [--providers=lrclib,netease,kugou,amll,liriqo]
        // Without --providers the default services (all of them) are asked, as in the widget.
        static void Lookup(string[] args)
        {
            bool spotify=args.Contains("--spotify");
            string choice=args.FirstOrDefault(a=>a.StartsWith("--providers=",StringComparison.Ordinal));
            if(choice!=null)LyricProviderChoice.Set(LyricProviderChoice.Parse(choice.Substring(12).Split(new[]{','},StringSplitOptions.RemoveEmptyEntries)));
            Console.WriteLine("Online lyric services asked: "+String.Join(", ",LyricProviderChoice.Current.OrderBy(x=>x)));
            var rest=args.Skip(1).Where(a=>a!="--spotify" && !a.StartsWith("--providers=",StringComparison.Ordinal)).ToArray();
            if(rest.Length<3)throw new ArgumentException("Media.exe --lookup <new-empty-directory> <artist> <title> [album] [seconds] [--spotify]");
            string directory=Path.GetFullPath(rest[0]);
            if(Directory.Exists(directory) && Directory.EnumerateFileSystemEntries(directory).Any())
                throw new IOException("Choose a new or empty directory so the lookup cannot read an earlier cache.");
            string artist=rest[1],title=rest[2],album=rest.Length>3?rest[3]:"";
            double seconds=rest.Length>4?Double.Parse(rest[4],NumberStyles.Float,CultureInfo.InvariantCulture):0;
            var found=LyricProviders.Find(new LyricTrack(artist,title,album,seconds),CancellationToken.None,spotify);
            Console.WriteLine("Resolver paths for "+artist+" / "+title+(album.Length>0?" / "+album:"")+(seconds>0?" / "+seconds.ToString("0.###",CultureInfo.InvariantCulture)+" s":"")+(spotify?" / Spotify timeline":""));
            foreach(var line in found.Trace)Console.WriteLine("  "+line);
            string verdict=found.Hit==null?(found.Ambiguous?"multiple recordings match":found.Unavailable?"provider unavailable":"no match")
                :(String.IsNullOrEmpty(found.Hit.Synced)?"text only":"timed")+" from "+found.Hit.Source+" ("+found.Hit.Album+", "+found.Hit.Duration.ToString("0.###",CultureInfo.InvariantCulture)+" s)";
            Console.WriteLine("Resolver result: "+verdict+" | "+found.Requests+" of "+LyricProviders.MaxRequests+" HTTP requests");
            var shown=Library.Load(artist,title,album,seconds,true,CancellationToken.None,directory,false,spotify);
            Console.WriteLine("Widget result: "+(shown.Cues.Count>0?shown.Cues.Count+" timed lines":shown.Plain.Length>0?"text only ("+shown.Plain.Split('\n').Length+" lines)":"status "+shown.Status)
                +(shown.Source.Length>0?" | source "+shown.Source:""));
            foreach(var cue in shown.Cues.Where(c=>c.Line.Length>0).Take(3))
                Console.WriteLine("  "+LyricProviders.Stamp(cue.At*1000)+" "+cue.Line);
        }
        static void Coverage()
        {
            Console.WriteLine("Independent online sources ("+LyricCoverage.OnlineSources.Length+"): "+String.Join("; ",LyricCoverage.OnlineSources));
            Console.WriteLine("Reached through the LiriQo gateway: "+String.Join(", ",LyricCoverage.GatewayUpstreams));
            Console.WriteLine("Local sources ("+LyricCoverage.LocalSources.Length+"): "+String.Join("; ",LyricCoverage.LocalSources));
            Console.WriteLine("Alternate queries and retries of those sources ("+LyricCoverage.AlternatePaths.Length+"): "+String.Join("; ",LyricCoverage.AlternatePaths));
            Console.WriteLine("Request budget per lookup: "+LyricProviders.MaxRequests+" HTTP requests within 18 s");
            Console.WriteLine("On unless the profile's lyricProviders says otherwise: "+String.Join(", ",LyricProviderChoice.Defaults)+" (choices: "+String.Join(", ",LyricProviderChoice.Ids)+")");
        }
        // Device names can use any script: JSON for Studio is always written as UTF-8 (Studio reads UTF-8),
        // never in the console's OEM code page.
        internal const string EncodingProbe="Haut-parleurs (\u00dcn\u00efc\u00f8d\u00e9 \u97f3\u58f0 \u0395\u03bb\u03bb\u03b7\u03bd\u03b9\u03ba\u03ac \u2713)";
        static void EmitJson(object value)
        {
            var output=new StreamWriter(Console.OpenStandardOutput(),new UTF8Encoding(false));
            output.Write(new JavaScriptSerializer().Serialize(value));
            output.WriteLine();
            output.Flush();
        }
        static void EncodingRoundTrip()
        {
            var info=new ProcessStartInfo(Process.GetCurrentProcess().MainModule.FileName,"--encoding-probe"){
                UseShellExecute=false,CreateNoWindow=true,RedirectStandardOutput=true,StandardOutputEncoding=new UTF8Encoding(false)};
            using(var p=Process.Start(info))
            {
                string text=p.StandardOutput.ReadToEnd();
                Check(p.WaitForExit(10000) && p.ExitCode==0,"device list helper exits");
                var rows=new JavaScriptSerializer().DeserializeObject(text) as object[];
                var row=rows!=null && rows.Length==1 ? rows[0] as Dictionary<string,object> : null;
                Check(row!=null && (string)row["name"]==EncodingProbe,"device names outside the OEM code page survive --devices ("+text.Trim()+")");
            }
        }
        static void ProviderChoiceTest()
        {
            Check(LyricProviderChoice.Parse(null).SetEquals(LyricProviderChoice.Ids) && LyricProviderChoice.Parse("lrclib").SetEquals(LyricProviderChoice.Ids),
                "every lyric service is asked when the profile has no explicit choice");
            var known=LyricProviderChoice.Ids.Cast<object>().ToArray();
            Check(LyricProviderChoice.Parse(new object[]{"lrclib"},known).SetEquals(new[]{"lrclib"}),"an explicit single choice is kept");
            // A list saved before QQ Music and lyrics.ovh existed (no lyricProvidersKnown) gains them once.
            var saved=new object[]{"lrclib","netease","kugou","amll","liriqo"};
            Check(LyricProviderChoice.Parse(saved).SetEquals(LyricProviderChoice.Ids),"services added since the list was saved are switched on");
            Check(LyricProviderChoice.Parse(saved,known.Where(k=>(string)k!="lyricsovh").ToArray()).SetEquals(LyricProviderChoice.Ids.Where(i=>i!="qqmusic")),
                "a service turned off after it became known stays off");
            Check(LyricProviderChoice.Parse(new object[]{"lrclib"}).SetEquals(new[]{"lrclib","qqmusic","lyricsovh"}),"migration adds only services unknown to the saved list");
            Check(LyricProviderChoice.Parse(new object[]{"netease","liriqo","unknown"},LyricProviderChoice.Ids.Cast<object>().ToArray()).SetEquals(new[]{"netease","liriqo"}),"explicit provider choice");
            Check(LyricProviderChoice.Parse(new object[0],known).Count==0,"an empty choice asks no online service");
            var asked=new List<string>();
            var track=new LyricTrack("Fixture Artist","Fixture Song","Fixture Album",200);
            LyricProviders.Find(track,CancellationToken.None,(url,token)=>{lock(asked)asked.Add(new Uri(url).Host);return null;},null,null,false,true,
                LyricProviderChoice.Parse(null));
            Check(new[]{"lrclib.net","music.163.com","c.y.qq.com","lyrics.kugou.com","itunes.apple.com","api.lyrics.ovh","api.liriqo-alfarrizi.my.id"}.All(asked.Contains),
                "default lookup asks every service ("+String.Join(", ",asked.Distinct())+")");
            asked.Clear();
            LyricProviders.Find(track,CancellationToken.None,(url,token)=>{lock(asked)asked.Add(new Uri(url).Host);return null;},null,null,false,true,
                LyricProviderChoice.Parse(new object[]{"lrclib"},known));
            Check(asked.Count>0 && asked.All(h=>h=="lrclib.net"),"an explicit LRCLIB-only choice contacts LRCLIB only ("+String.Join(", ",asked.Distinct())+")");
            asked.Clear();
            LyricProviders.Find(track,CancellationToken.None,(url,token)=>{lock(asked)asked.Add(new Uri(url).Host);return null;},null,null,false,true,
                new HashSet<string>(new[]{"netease","kugou"}));
            Check(asked.Count>0 && asked.All(h=>h=="music.163.com" || h=="lyrics.kugou.com") && !asked.Contains("api.liriqo-alfarrizi.my.id"),
                "only chosen services are contacted ("+String.Join(", ",asked.Distinct())+")");
        }
        [MTAThread]
        static int Main(string[] args)
        {
            bool resident=args.Length>=2 && args[0]=="--run";
            // Self-tests never write into the user's Desktop Studio data.
            if(!resident)CrashLog.Folder=Path.Combine(Path.GetTempPath(),"DesktopStudio-media-cli-logs");
            CrashLog.Install("media");
            try
            {
                if(args.Length==1 && args[0]=="--self-test"){Test();return 0;}
                if(args.Length==1 && args[0]=="--coverage"){Coverage();return 0;}
                if(args.Length>=4 && args[0]=="--lookup"){
                    try{Console.OutputEncoding=new UTF8Encoding(false);}catch(IOException){}
                    Lookup(args);return 0;
                }
                if(args.Length>=2 && args[0]=="--survey"){
                    try{Console.OutputEncoding=new UTF8Encoding(false);}catch(IOException){}
                    string pause=args.FirstOrDefault(a=>a.StartsWith("--delay=",StringComparison.Ordinal));
                    LyricSurvey.Run(args[1],pause==null?1500:Math.Max(250,Int32.Parse(pause.Substring(8),CultureInfo.InvariantCulture)),args.Contains("--chain-only"));return 0;
                }
                if(args.Length==1 && args[0]=="--verify-public-fallbacks"){VerifyPublicFallbacks();return 0;}
                if(args.Length==2 && args[0]=="--verify-public-lyrics"){VerifyPublicFixture(args[1]);return 0;}
                if(args.Length==1 && args[0]=="--devices"){EmitJson(AudioCapture.Devices());return 0;}
                if(args.Length==1 && args[0]=="--encoding-probe"){EmitJson(new[]{new Dictionary<string,object>{{"id","probe"},{"name",EncodingProbe}}});return 0;}
                if(args.Length>=2 && args[0]=="--run")
                {
                    int pid=0; if(args.Length==4 && args[2]=="--parent")pid=Int32.Parse(args[3],CultureInfo.InvariantCulture);
                    using(var host=new Host(args[1]))return host.Run(pid);
                }
                Console.Error.WriteLine("Media.exe --run <session directory> [--parent <pid>] | --devices | --self-test");return 2;
            }
            catch(Exception ex){if(resident)CrashLog.Write("media","main",ex);Console.Error.WriteLine(ex.Message);return 1;}
        }
    }
}

