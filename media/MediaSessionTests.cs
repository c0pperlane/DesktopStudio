using System;
using System.Threading;
using Windows.Foundation;

namespace DesktopStudio.Media
{
    static class MediaSessionTests
    {
        sealed class Pending : IAsyncOperation<string>
        {
            internal readonly ManualResetEventSlim Cancelled=new ManualResetEventSlim();
            public AsyncOperationCompletedHandler<string> Completed { get;set; }
            public string GetResults(){return "connected";}
            public uint Id{get{return 1;}}
            public AsyncStatus Status{get{return AsyncStatus.Started;}}
            public Exception ErrorCode{get{return null;}}
            public void Cancel(){Cancelled.Set();}
            public void Close(){}
        }
        static void Check(bool ok,string name)
        {
            if(!ok)throw new InvalidOperationException("Windows media sessions: "+name);
        }

        internal static void Run()
        {
            string first="Spotify/session1",proxy="Spotify/current",second="Spotify/session2";
            Func<string,string> app=s=>s.Split('/')[0];
            Check(SessionFeed.ListedCurrent(new[]{first},proxy,app)==first,"current and listed Windows projections of one player");
            Check(SessionFeed.ListedCurrent(new[]{first,second},proxy,app)==proxy,"preserve distinct sessions from one app");
            Check(SessionFeed.ListedCurrent(new[]{first,second},second,app)==second,"preserve exact session identity");
            Check(SessionFeed.RecheckRecording(false,true,180,180,true,true,42,42),"resume reconciles metadata");
            Check(SessionFeed.RecheckRecording(true,true,180,200,true,true,80,81),"new duration reconciles metadata");
            Check(SessionFeed.RecheckRecording(true,true,180,180,true,true,150,1),"timeline reset while player remains active");
            Check(!SessionFeed.RecheckRecording(true,true,180,180,true,true,42,43),"steady timeline avoids redundant metadata reads");
            Check(SessionFeed.ProbeInterval(true,true,90)==12000 && SessionFeed.ProbeInterval(true,true,2)<3000 &&
                SessionFeed.ProbeInterval(true,false,90)==30000,"bounded reads by playback state and track boundary");
            Check(SessionFeed.LyricRetryDelay("unavailable",1)==8000 && SessionFeed.LyricRetryDelay("unavailable",3)==45000 &&
                SessionFeed.LyricRetryDelay("unavailable",9)==120000 && SessionFeed.LyricRetryDelay("no-match",1)==45000 &&
                SessionFeed.LyricRetryDelay("no-match",2)==Timeout.Infinite && SessionFeed.LyricRetryDelay("instrumental",1)==Timeout.Infinite,
                "unreachable lyric services keep being retried; a miss is asked once more");
            // Observed live: Spotify trims the timeline by its 12 s crossfade a second after each track starts.
            Check(SessionFeed.CrossfadeTrim("Spotify.exe",117.242,105.242) && SessionFeed.CrossfadeTrim("Spotify.exe",91.662,79.663) &&
                  SessionFeed.CrossfadeTrim("Spotify.exe",133.236,121.236),"Spotify crossfade trim keeps the recording length");
            Check(!SessionFeed.CrossfadeTrim("chrome.exe",117.242,105.242) && !SessionFeed.CrossfadeTrim("Spotify.exe",210,175.36) &&
                  !SessionFeed.CrossfadeTrim("Spotify.exe",117.242,105.9) && !SessionFeed.CrossfadeTrim("Spotify.exe",105.242,117.242),
                "another player, edition or fractional change is a new recording length");
            Check(SessionFeed.SpotifyTimeline("Spotify.exe") && SessionFeed.SpotifyTimeline("SpotifyAB.SpotifyMusic_zpdnekdrzrea0!Spotify") &&
                !SessionFeed.SpotifyTimeline("other.spotify"),"Spotify timeline eligibility requires its Windows source");
            SessionFeed.TestSilentTrackChange(Check);
            SessionFeed.TestStaleSessionRecovery(Check);
            string[] both={"browser","player"};
            Check(SessionFeed.ChoosePlayer(both,"browser",null,x=>x=="player")=="player","playing session wins over paused Windows current");
            Check(SessionFeed.ChoosePlayer(both,null,null,x=>x=="player")=="player","playing session when Windows current is empty");
            Check(SessionFeed.ChoosePlayer(both,"browser","player",x=>true)=="browser","Windows breaks simultaneous playback ties");
            Check(SessionFeed.ChoosePlayer(both,null,"player",x=>true)=="player","stable player when Windows has no preference");
            Check(SessionFeed.ChoosePlayer(both,"browser","player",x=>false)=="browser","retain paused Windows current");
            Check(SessionFeed.ChoosePlayer(both,null,"removed",x=>false)=="browser","discard disconnected session");
            Check(SessionFeed.ChoosePlayer(new[]{"pinned"},"unrelated",null,x=>x=="unrelated")=="pinned","pin excludes other sources");
            Check(SessionFeed.ChoosePlayer(new string[0],"unrelated",null,x=>true)==null,"unavailable pin stays empty");
            var stalled=new Pending();
            var read=SessionFeed.TimedResult(stalled,40,CancellationToken.None,"timed out");
            try{read.GetAwaiter().GetResult();}catch(TimeoutException){}
            Check(read.IsFaulted && read.Exception.GetBaseException() is TimeoutException && stalled.Cancelled.Wait(1000),"cancel a stalled Windows request");
            stalled.Completed(stalled,AsyncStatus.Completed);
            Check(read.IsFaulted,"late completion cannot replace timed-out request");
            var released=new Pending();
            using(var demand=new CancellationTokenSource()){
                read=SessionFeed.TimedResult(released,30000,demand.Token,"timed out");
                demand.Cancel();
                try{read.GetAwaiter().GetResult();}catch(OperationCanceledException){}
                Check(read.IsCanceled && released.Cancelled.IsSet,"release pending Windows request when demand ends");
            }
            var ready=new Pending();
            read=SessionFeed.TimedResult(ready,30000,CancellationToken.None,"timed out");
            ready.Completed(ready,AsyncStatus.Completed);
            Check(read.GetAwaiter().GetResult()=="connected" && !ready.Cancelled.IsSet,"successful Windows request");
        }
    }

    sealed partial class SessionFeed
    {
        internal static void TestStaleSessionRecovery(Action<bool,string> check)
        {
            using(var feed=new SessionFeed(".",a=>a(),()=>{})){
                var timeout=new TimeoutException("test Windows property read");
                var disconnected=new System.Runtime.InteropServices.COMException("disconnected",unchecked((int)0x80010108));
                check(!feed.ReacquireAfterMetadataFailure(timeout) && !feed.ReacquireAfterMetadataFailure(timeout),"a single interrupted property read keeps its session");
                feed.ApplyMetadata("","","",()=>{});
                check(feed.metadataFailures==0 && feed.metadataReconnections==0,"empty metadata is a responsive player");
                check(!feed.ReacquireAfterMetadataFailure(timeout) && !feed.ReacquireAfterMetadataFailure(timeout) &&
                    feed.ReacquireAfterMetadataFailure(timeout) && feed.metadataReconnections==1 && feed.sessionGen>0,
                    "repeated failed property reads release the stale wrapper and queue manager acquisition");
                check(feed.ReacquireAfterMetadataFailure(disconnected) && feed.nextProbe-feed.uptime.ElapsedMilliseconds>=9900 &&
                    feed.ReacquireAfterMetadataFailure(disconnected) && feed.nextProbe-feed.uptime.ElapsedMilliseconds>=59900,
                    "repeated disconnected wrappers back off");
                feed.ApplyMetadata("Recovered","Artist","Album",()=>{});
                check(!feed.ReacquireAfterMetadataFailure(timeout) && feed.metadataReconnections==0,"responsive player clears recovery backoff");
            }
        }
        internal static void TestSilentTrackChange(Action<bool,string> check)
        {
            int publications=0,reads=0;string reported="First";
            using(var feed=new SessionFeed(".",a=>a(),()=>publications++)){
                var timestamp=DateTimeOffset.UtcNow;
                feed.source="Spotify.exe";feed.playing=true;
                Action read=delegate{
                    ++reads;
                    feed.ApplyMetadata(reported,"Test Artist","Test Album",delegate{
                        feed.ApplyTimelineSample(timestamp,42,180,0);
                    });
                };
                if(ProbeDue(ref feed.nextProbe,0))read();
                var snapshot=new System.Collections.Generic.Dictionary<string,object>();
                feed.Fill(snapshot);
                check((string)snapshot["title"]=="First" && (double)snapshot["duration"]==180,"initial recording");
                int count=publications;read();
                check(publications==count,"unchanged reconciliation does not publish a playing position");
                // The broker silently updated metadata while continuing to return the previous timeline.
                var previousLookup=feed.request=new CancellationTokenSource();
                var previousToken=previousLookup.Token;int oldGeneration=feed.lyricsGen;
                feed.lyrics=Lyrics.Parse("[00:00.00]First recording","test");feed.readableLyrics="First recording";
                reported="Second";
                long due=feed.nextProbe;
                if(ProbeDue(ref feed.nextProbe,due-1))read();
                check(reads==2 && feed.title=="First","missed event waits for the verification deadline");
                if(ProbeDue(ref feed.nextProbe,due))read();
                feed.Fill(snapshot);
                check(reads==3 && (string)snapshot["title"]=="Second" && (string)snapshot["source"]=="Spotify.exe",
                    "missed event updates metadata in the same player");
                check((double)snapshot["duration"]==0 && snapshot["position"]==null && previousToken.IsCancellationRequested &&
                    feed.lyricsGen!=oldGeneration && feed.readableLyrics=="" && feed.lyrics.Cues.Count==0,
                    "old timeline, outstanding lookup and lyric cues expire together on silent change");
                feed.ApplyTimelineSample(timestamp.AddSeconds(1),0,211,0);
                feed.Fill(snapshot);
                check((double)snapshot["duration"]==211 && snapshot["position"]!=null,"new recording obtains its own duration and position");
                // In the reverse order, a reset/changed timeline already arrived for the third song.
                feed.ApplyTimelineSample(timestamp.AddSeconds(1),45,211,feed.Elapsed);
                feed.lyrics=Lyrics.Parse("[00:00.00]Opening\n[00:30.00]Second verse","test");feed.wantsLyrics=true;
                feed.Fill(snapshot);
                check((string)snapshot["current"]=="Second verse","known lyric follows the second song's playhead");
                feed.BeginConfirmation();
                Action thirdTimeline=delegate{feed.ApplyTimelineSample(timestamp.AddSeconds(2),0,197,feed.Elapsed);};
                thirdTimeline();
                feed.ApplyMetadata("Second","Test Artist","Test Album",thirdTimeline);
                feed.Fill(snapshot);
                check((string)snapshot["title"]=="Second" && (double)snapshot["duration"]==211 &&
                    (double)snapshot["position"]>=45 && (string)snapshot["current"]=="Second verse",
                    "new duration and playhead cannot rewind old lyrics while metadata is settling");
                feed.wantsLyrics=false;
                feed.ApplyMetadata("Third","Test Artist","Test Album",thirdTimeline);
                feed.Fill(snapshot);
                check((string)snapshot["title"]=="Third" && (double)snapshot["duration"]==197 && snapshot["position"]!=null,
                    "timeline received before a new title survives metadata reconciliation");
                feed.BeginConfirmation();feed.settleUntil=0;
                feed.BeginConfirmation();
                feed.ApplyMetadata("Third","Test Artist","Test Album",thirdTimeline);
                check(!feed.confirming,"repeated metadata signals cannot keep an unchanged song in the settling window");
            }
        }
    }
}
