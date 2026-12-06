using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.Globalization;
using System.IO;
using System.Linq;
using System.Text;
using System.Threading;
using System.Threading.Tasks;
using Windows.Foundation;
using Windows.Media.Control;
using Windows.Storage.Streams;
using Manager = Windows.Media.Control.GlobalSystemMediaTransportControlsSessionManager;
using Session = Windows.Media.Control.GlobalSystemMediaTransportControlsSession;

namespace DesktopStudio.Media
{
    sealed partial class SessionFeed : IDisposable
    {
        readonly Action<Action> post;
        readonly Action changed;
        readonly string folder;
        Manager manager;
        Session session;
        readonly List<Session> watchedPlayers=new List<Session>();
        readonly CancellationTokenSource lifetime=new CancellationTokenSource();
        CancellationTokenSource sessionReads;
        int sessionGen, metadataGen, lyricsGen;
        bool disposed, connecting, fetching, pendingMetadata,metadataVerified,confirming;
        int connectionFailures, metadataFailures, metadataReconnections, artRead;
        string pendingArt="";
        readonly Stopwatch uptime=Stopwatch.StartNew();
        long nextProbe;
        long nextLyricRetry=Int64.MaxValue,lastTimelineTransition=-10000;
        long settleUntil;
        struct PublishedTimeline
        {
            internal bool Playing,Valid;
            internal double Duration,Position;
            internal string RecordingLength;
        }
        PublishedTimeline publishedTimeline;
        int lyricFailures;
        bool awaitNewTimeline;
        DateTimeOffset oldSampleTime;
        double oldSamplePosition,oldSampleDuration;
        int publishedCue=-1;
        CancellationTokenSource request;
        string selected="",track="",lastLookup="";
        string title="",artist="",album="",artPath="",status="Connecting",source="",trackState="connecting";
        string readableLyrics="";
        bool playing, validPosition, wantsLyrics, online, wantsArtwork;
        double duration,basePosition,rate=1,adjust,lookupDuration,samplePosition;
        DateTimeOffset sampleTime;
        readonly Stopwatch clock=new Stopwatch();
        Lyrics lyrics=new Lyrics();
        string[] sources=new string[0];

        public SessionFeed(string folder,Action<Action> post,Action changed)
        {
            this.folder=folder;this.post=post;this.changed=changed;
        }
        static TaskCompletionSource<T> Completion<T>(IAsyncOperation<T> op)
        {
            var t=new TaskCompletionSource<T>();
            op.Completed=(sender,s)=>{try{t.TrySetResult(sender.GetResults());}catch(Exception e){t.TrySetException(e);}};
            return t;
        }
        static Task<T> Result<T>(IAsyncOperation<T> op){return Completion(op).Task;}
        internal static T ListedCurrent<T>(IList<T> all,T current,Func<T,string> sourceId) where T:class
        {
            if(current==null || all.Contains(current))return current;
            string id=sourceId(current);
            if(String.IsNullOrEmpty(id))return current;
            var same=all.Where(s=>String.Equals(sourceId(s),id,StringComparison.OrdinalIgnoreCase)).Take(2).ToArray();
            return same.Length==1?same[0]:current;
        }
        internal static T ChoosePlayer<T>(IList<T> available,T current,T previous,Func<T,bool> isPlaying) where T:class
        {
            var ordered=new[]{current,previous}.Where(s=>s!=null && available.Contains(s)).Concat(available).Distinct().ToList();
            return ordered.Count<2 ? ordered.FirstOrDefault() : ordered.FirstOrDefault(isPlaying) ?? ordered[0];
        }
        // The Windows broker can leave a request pending. Cancel its operation and reject
        // late completions when its time budget expires or the widget releases its demand.
        internal static async Task<T> TimedResult<T>(IAsyncOperation<T> op,int timeoutMs,CancellationToken token,string timeoutDetail)
        {
            var completion=Completion(op);
            using(var deadline=CancellationTokenSource.CreateLinkedTokenSource(token))
            {
                deadline.CancelAfter(timeoutMs);
                using(deadline.Token.Register(delegate{
                    bool won=token.IsCancellationRequested ? completion.TrySetCanceled() :
                        completion.TrySetException(new TimeoutException(timeoutDetail));
                    if(won)try{op.Cancel();}catch(Exception){}
                }))return await completion.Task.ConfigureAwait(false);
            }
        }
        static string Describe(Exception ex) { return ex.Message.Split(new[]{'\r','\n'},StringSplitOptions.RemoveEmptyEntries).FirstOrDefault() ?? ex.GetType().Name; }
        async void Connect()
        {
            if(connecting || disposed)return;
            connecting=true;
            var token=lifetime.Token;
            try {
                var m=await TimedResult(Manager.RequestAsync(),6000,token,"Windows did not respond to the media session request.").ConfigureAwait(false);
                post(delegate{
                    if(disposed)return;
                    connecting=false;
                    manager=m;
                    try {
                        manager.CurrentSessionChanged+=CurrentChanged;manager.SessionsChanged+=SessionsChanged;
                        SelectSession();
                    } catch(Exception ex){LostManager(ex);}
                });
            } catch(Exception e){
                post(delegate{if(!disposed){connecting=false;LostManager(e);}});
            }
        }
        void UnwatchManager()
        {
            if(manager==null)return;
            try{manager.CurrentSessionChanged-=CurrentChanged;}catch(Exception){}
            try{manager.SessionsChanged-=SessionsChanged;}catch(Exception){}
            manager=null;
        }
        void LostManager(Exception e)
        {
            WatchPlayback(new Session[0]);Detach();UnwatchManager();sources=new string[0];
            trackState="unavailable";status="Windows media unavailable: "+Describe(e);changed();
            connectionFailures=Math.Min(3,connectionFailures+1);
            nextProbe=Int64.MaxValue;ScheduleProbe(connectionFailures==1?1000:connectionFailures==2?4000:30000);
        }
        bool ReacquireAfterMetadataFailure(Exception error)
        {
            if(error is OperationCanceledException)return false;
            int hr=error.HResult;
            bool disconnected=hr==unchecked((int)0x80010108) || hr==unchecked((int)0x800401FD) ||
                hr==unchecked((int)0x800706BA); // RPC_E_DISCONNECTED, CO_E_OBJNOTCONNECTED, RPC server unavailable.
            if(++metadataFailures<3 && !disconnected)return false;
            metadataReconnections=Math.Min(3,metadataReconnections+1);
            LostManager(error);
            // Repeatedly acquiring a fresh manager can still yield the same dead session from the broker.
            int backoff=metadataReconnections==1?1000:metadataReconnections==2?10000:60000;
            nextProbe=Math.Max(nextProbe,uptime.ElapsedMilliseconds+backoff);
            return true;
        }
        void ScheduleProbe(int delay){nextProbe=Math.Min(nextProbe,uptime.ElapsedMilliseconds+delay);}
        internal static int ProbeInterval(bool known,bool playing,double remainingSeconds)
        {
            if(!known)return 5000;
            if(!playing)return 30000;
            // Check shortly after a projected track boundary, with a low-frequency backstop for a missing event.
            return remainingSeconds>0 && remainingSeconds<12 ? (int)Math.Ceiling(remainingSeconds*1000)+350 : 12000;
        }
        public void Reconcile()
        {
            if(disposed)return;
            long now=uptime.ElapsedMilliseconds;
            if(ProbeDue(ref nextProbe,now))RefreshSession();
            if(now>=nextLyricRetry){
                nextLyricRetry=Int64.MaxValue;
                if(metadataVerified && !confirming)StartLyrics(true,true);
                else if(wantsLyrics && online)nextLyricRetry=now+5000;
            }
        }
        static bool ProbeDue(ref long deadline,long now)
        {
            if(now<deadline)return false;
            deadline=Int64.MaxValue;
            return true;
        }
        void RefreshSession()
        {
            if(manager==null){Connect();return;}
            var previous=session;
            SelectSession();
            if(session!=null && Object.ReferenceEquals(session,previous)){
                ReadTimeline();
                if(!fetching)ReadMetadata(false);
            }
        }
        void CurrentChanged(Manager from,CurrentSessionChangedEventArgs args){post(SelectSession);}
        void SessionsChanged(Manager from,SessionsChangedEventArgs args){post(SelectSession);}
        void MetadataChanged(Session from,MediaPropertiesChangedEventArgs args){post(delegate{
            if(!Object.ReferenceEquals(from,session))return;
            BeginConfirmation();ReadMetadata();
        });}
        void BeginConfirmation()
        {
            if(!confirming){confirming=true;settleUntil=uptime.ElapsedMilliseconds+900;}
            ScheduleProbe(1000);
        }
        void PlaybackChanged(Session from,PlaybackInfoChangedEventArgs args){post(delegate{
            if(disposed || !watchedPlayers.Contains(from))return;
            var before=session;
            if(watchedPlayers.Count>1 || session==null)SelectSession();
            if(Object.ReferenceEquals(before,session) && Object.ReferenceEquals(from,session))ReadTimeline();
        });}
        void TimelineChanged(Session from,TimelinePropertiesChangedEventArgs args){post(delegate{if(Object.ReferenceEquals(from,session))ReadTimeline();});}

        // relookup: the choice of online lyric services changed, so look the current track up again.
        public void Configure(bool lyricsOn,bool lookup,string preferred,bool artwork,bool relookup=false)
        {
            bool newPlayer=selected!=preferred, newLookup=wantsLyrics!=lyricsOn || online!=lookup || (relookup && lyricsOn && lookup);
            bool requestArtwork=artwork && !wantsArtwork && artPath.Length==0;
            selected=preferred;wantsLyrics=lyricsOn;online=lookup;wantsArtwork=artwork;
            if(newPlayer)SelectSession();
            else if(requestArtwork)ReadMetadata();
            if(newLookup){CancelLyrics();lastLookup="";lyrics=new Lyrics();readableLyrics="";StartLyrics();}
        }
        void CancelLyrics()
        {
            ++lyricsGen;
            nextLyricRetry=Int64.MaxValue;
            if(request!=null){request.Cancel();request.Dispose();request=null;}
        }
        void Detach()
        {
            sessionGen++;metadataGen++;artRead++;pendingArt="";CancelLyrics();fetching=false;pendingMetadata=false;metadataVerified=false;confirming=false;
            if(sessionReads!=null){sessionReads.Cancel();sessionReads.Dispose();sessionReads=null;}
            if(session!=null)
            {
                try{session.MediaPropertiesChanged-=MetadataChanged;}catch(Exception){}
                try{session.TimelinePropertiesChanged-=TimelineChanged;}catch(Exception){}
            }
            session=null;track="";lastLookup="";title="";artist="";album="";artPath="";adjust=0;
            source="";playing=false;validPosition=false;duration=0;lookupDuration=0;lyrics=new Lyrics();readableLyrics="";clock.Reset();
            awaitNewTimeline=false;lastTimelineTransition=-10000;lyricFailures=0;
            metadataFailures=0;
            publishedTimeline=new PublishedTimeline();
        }
        void WatchPlayback(IList<Session> players)
        {
            foreach(var old in watchedPlayers.Where(s=>!players.Contains(s)).ToArray()) {
                try{old.PlaybackInfoChanged-=PlaybackChanged;}catch(Exception){}
                watchedPlayers.Remove(old);
            }
            foreach(var player in players.Where(s=>!watchedPlayers.Contains(s))) {
                try{player.PlaybackInfoChanged+=PlaybackChanged;watchedPlayers.Add(player);}catch(Exception){}
            }
        }
        static bool IsPlaying(Session player)
        {
            try{
                var info=player.GetPlaybackInfo();
                return info!=null && info.PlaybackStatus==GlobalSystemMediaTransportControlsSessionPlaybackStatus.Playing;
            }catch(Exception){return false;}
        }
        void SelectSession()
        {
            if(disposed || manager==null)return;
            try
            {
                var all=manager.GetSessions().ToList();
                var current=ListedCurrent(all,manager.GetCurrentSession(),PlayerId);
                if(current!=null && !all.Contains(current))all.Add(current);
                var players=new List<Session>();var names=new List<string>();
                foreach(var player in all){
                    string name;
                    try{name=player.SourceAppUserModelId??"";}catch(Exception){continue;}
                    names.Add(name);
                    if(selected.Length==0 || String.Equals(name,selected,StringComparison.OrdinalIgnoreCase))players.Add(player);
                }
                var nextSources=names.Distinct(StringComparer.OrdinalIgnoreCase).ToArray();
                bool sourcesChanged=!sources.SequenceEqual(nextSources);
                sources=nextSources;
                WatchPlayback(players);
                var next=ChoosePlayer(players,current,session,IsPlaying);
                if(next==null)
                {
                    string state=selected.Length==0?"empty":"unavailable";
                    if(session!=null || trackState!=state || sourcesChanged){
                        Detach();trackState=state;status=selected.Length==0 ? "No media session" : "Selected player is unavailable";changed();
                    }
                    connectionFailures=0;ScheduleProbe(15000);return;
                }
                if(!Object.ReferenceEquals(session,next))
                {
                    Detach();session=next;sessionReads=new CancellationTokenSource();source=next.SourceAppUserModelId;
                    session.MediaPropertiesChanged+=MetadataChanged;
                    session.TimelinePropertiesChanged+=TimelineChanged;
                    trackState="reading";status="Reading track details";ReadTimeline(false);ReadMetadata();changed();
                }
                else if(sourcesChanged)changed();
                connectionFailures=0;ScheduleProbe(ProbeInterval(metadataVerified,playing,duration-Elapsed));
            }
            catch(Exception e){LostManager(e);}
        }
        static string PlayerId(Session player){try{return player.SourceAppUserModelId??"";}catch(Exception){return "";}}
        double Elapsed
        {
            get
            {
                double value=basePosition+(playing ? clock.Elapsed.TotalSeconds*rate : 0);
                return Math.Max(0,duration>0 ? Math.Min(duration,value) : value);
            }
        }
        internal static bool RecheckRecording(bool wasPlaying,bool nowPlaying,double oldDuration,double newDuration,
            bool hadPosition,bool havePosition,double previousPosition,double reportedPosition)
        {
            return (!wasPlaying && nowPlaying) ||
                (oldDuration>0 && newDuration>0 && Math.Abs(oldDuration-newDuration)>1) ||
                (hadPosition && havePosition && reportedPosition<previousPosition-2);
        }
        void ReadTimeline(bool checkRecording=true)
        {
            if(disposed || session==null)return;
            bool wasPlaying=playing,hadPosition=validPosition;
            double previousPosition=Elapsed,oldDuration=duration,oldRate=rate;
            try
            {
                var info=session.GetPlaybackInfo();var timeline=session.GetTimelineProperties();
                playing=info!=null && info.PlaybackStatus==GlobalSystemMediaTransportControlsSessionPlaybackStatus.Playing;
                rate=info!=null && info.PlaybackRate.HasValue ? info.PlaybackRate.Value : 1;
                if(Double.IsNaN(rate) || rate<=0 || rate>16)rate=1;
                if(timeline!=null)
                {
                    double length=Math.Max(0,(timeline.EndTime-timeline.StartTime).TotalSeconds);
                    var timestamp=timeline.LastUpdatedTime;
                    double position=(timeline.Position-timeline.StartTime).TotalSeconds;
                    ApplyTimelineSample(timestamp,position,length,previousPosition);
                }
                else{validPosition=false;duration=0;}
                bool recheck=RecheckRecording(wasPlaying,playing,oldDuration,duration,hadPosition,validPosition,previousPosition,Elapsed);
                if(checkRecording && recheck){
                    BeginConfirmation();ReadMetadata();
                }
                else if(checkRecording && !confirming)StartLyrics();
            }
            catch(Exception){validPosition=false;}
            if(wasPlaying!=playing || hadPosition!=validPosition || oldRate!=rate || oldDuration!=duration ||
                (validPosition && Math.Abs(previousPosition-Elapsed)>.5))
                changed();
            ScheduleProbe(ProbeInterval(metadataVerified,playing,duration-Elapsed));
        }
        void ApplyTimelineSample(DateTimeOffset timestamp,double position,double length,double previousPosition)
        {
            if(awaitNewTimeline && timestamp==oldSampleTime && position==oldSamplePosition && length==oldSampleDuration){
                validPosition=false;duration=0;return;
            }
            awaitNewTimeline=false;
            bool sameSample=validPosition && timestamp==sampleTime && position==samplePosition;
            bool wasValid=validPosition;double previousDuration=duration;
            validPosition=timestamp.Year>1999 && position>=0;duration=length;
            double delta=playing ? Math.Max(0,(DateTimeOffset.UtcNow-timestamp).TotalSeconds):0;
            // Repeated samples may predate a pause or playback-rate change.
            basePosition=sameSample?previousPosition:position+delta*rate;
            sampleTime=timestamp;samplePosition=position;clock.Restart();
            if(wasValid && validPosition && (Math.Abs(previousDuration-duration)>1 || Elapsed<previousPosition-2))
                lastTimelineTransition=uptime.ElapsedMilliseconds;
        }
        async void ReadMetadata(bool allowTimeoutRetry=true)
        {
            if(disposed || session==null)return;
            if(fetching){pendingMetadata=true;return;}
            fetching=true;
            var current=session;int generation=sessionGen;int read=++metadataGen;
            try
            {
                var props=await TimedResult(current.TryGetMediaPropertiesAsync(),6000,sessionReads.Token,
                    "The player did not respond to the track details request.").ConfigureAwait(false);
                post(delegate{
                    if(disposed || generation!=sessionGen || read!=metadataGen)return;
                    fetching=false;
                    if(pendingMetadata){
                        pendingMetadata=false;ReadMetadata();
                        // Coalesce a quick skip, but don't discard every completed read if notifications keep arriving.
                        if(confirming && uptime.ElapsedMilliseconds<settleUntil)return;
                    }
                    if(props==null){metadataFailures=metadataReconnections=0;metadataVerified=false;trackState="unavailable";status="Player has no track details";ScheduleProbe(2500);changed();return;}
                    string newTitle,newArtist,newAlbum;
                    try{newTitle=props.Title??"";newArtist=props.Artist??"";newAlbum=props.AlbumTitle??"";}
                    catch(Exception e){if(ReacquireAfterMetadataFailure(e))return;metadataVerified=false;trackState="unavailable";status="Metadata unavailable: "+Describe(e);ScheduleProbe(2500);changed();return;}
                    ApplyMetadata(newTitle,newArtist,newAlbum,delegate{ReadTimeline(false);});
                    if(metadataVerified && wantsArtwork && artPath.Length==0 && pendingArt!=track)
                        try{var art=props.Thumbnail;if(art!=null)ReadArt(art,generation,track);}catch(Exception){}
                });
            }
            catch(Exception e){post(delegate{
                if(disposed || generation!=sessionGen)return;
                fetching=false;
                if(ReacquireAfterMetadataFailure(e))return;
                if(pendingMetadata || (allowTimeoutRetry && e is TimeoutException)){
                    if(confirming && uptime.ElapsedMilliseconds>=settleUntil){
                        metadataVerified=false;confirming=false;trackState="unavailable";
                        status="Metadata unavailable: "+Describe(e);changed();
                    }
                    bool newEvent=pendingMetadata;pendingMetadata=false;ReadMetadata(newEvent);return;
                }
                if(confirming || !metadataVerified){metadataVerified=false;confirming=false;trackState="unavailable";}
                status="Metadata unavailable: "+Describe(e);ScheduleProbe(5000);changed();
            });}
        }
        void ApplyMetadata(string newTitle,string newArtist,string newAlbum,Action refreshTimeline)
        {
            metadataFailures=metadataReconnections=0;
            bool valid=!String.IsNullOrWhiteSpace(newTitle);
            string key=Library.Key(newArtist,newTitle)+"|"+newAlbum;
            // A transport event can precede the broker's metadata update. Allow one short settling read
            // before treating the old title with a discontinuous timeline as a seek in the same song.
            if(confirming && valid && key==track && uptime.ElapsedMilliseconds<settleUntil){
                ScheduleProbe((int)Math.Max(1,settleUntil-uptime.ElapsedMilliseconds));return;
            }
            string newStatus=valid?"Connected":"Player has no track details";
            bool publish=confirming || metadataVerified!=valid || status!=newStatus || title!=newTitle || artist!=newArtist || album!=newAlbum;
            metadataVerified=valid;confirming=false;
            title=newTitle;artist=newArtist;album=newAlbum;
            if(track!=key){
                // Windows publishes title and timeline independently in either order. Do not use
                // an unchanged sample from the previous track to match or time this one's lyrics.
                if(track.Length>0 && validPosition && uptime.ElapsedMilliseconds-lastTimelineTransition>5000){
                    awaitNewTimeline=true;oldSampleTime=sampleTime;oldSamplePosition=samplePosition;oldSampleDuration=duration;
                    ScheduleProbe(1500);
                }
                lastTimelineTransition=-10000;
                CancelLyrics();track=key;lastLookup="";artPath="";pendingArt="";++artRead;
                lyrics=new Lyrics();readableLyrics="";adjust=0;validPosition=false;duration=0;lookupDuration=0;
                refreshTimeline();
            }
            trackState=valid?"ready":"unavailable";status=newStatus;
            StartLyrics();
            if(publish)changed();
            ScheduleProbe(ProbeInterval(metadataVerified,playing,duration-Elapsed));
        }
        async void ReadArt(IRandomAccessStreamReference reference,int generation,string key)
        {
            var token=sessionReads.Token;int artGeneration=++artRead;pendingArt=key;
            try
            {
                byte[] bytes;
                using(var stream=await TimedResult(reference.OpenReadAsync(),5000,token,"Artwork unavailable").ConfigureAwait(false))
                {
                    if(stream.Size==0 || stream.Size>1024*1024)return;
                    using(var reader=new DataReader(stream.GetInputStreamAt(0)))
                    {
                        var op=reader.LoadAsync((uint)stream.Size);
                        uint n=await TimedResult<uint>(op,5000,token,"Artwork unavailable").ConfigureAwait(false);
                        bytes=new byte[n];reader.ReadBytes(bytes);
                    }
                }
                post(delegate{
                    if(disposed || !wantsArtwork || generation!=sessionGen || track!=key)return;
                    var path=Path.Combine(folder,"artwork.bin");
                    var temp=path+".tmp";File.WriteAllBytes(temp,bytes);
                    if(File.Exists(path))File.Replace(temp,path,null);else File.Move(temp,path);
                    artPath=path;changed();
                });
            }
            catch(Exception){ }
            finally{post(delegate{if(artGeneration==artRead)pendingArt="";});}
        }
        internal static bool SpotifyTimeline(string player)
        {
            return String.Equals(player,"Spotify.exe",StringComparison.OrdinalIgnoreCase) ||
                String.Equals(player,"SpotifyAB.SpotifyMusic_zpdnekdrzrea0!Spotify",StringComparison.OrdinalIgnoreCase);
        }
        // Spotify shortens the published timeline of the playing track by the crossfade length about a
        // second after it starts, for example 117.242 s to 105.242 s with a 12 s crossfade. Playback
        // position still follows the full recording, so the length reported first identifies it.
        internal static bool CrossfadeTrim(string player,double recording,double timeline)
        {
            if(!SpotifyTimeline(player) || recording<=0 || timeline<=0 || timeline>=recording)return false;
            double cut=recording-timeline,whole=Math.Round(cut);
            return whole>=1 && whole<=18 && Math.Abs(cut-whole)<=.005;
        }
        internal static int LyricRetryDelay(string result,int failure)
        {
            // A flaky connection (a train, a tunnel) never makes a song give up: services that could not
            // be reached are asked again soon, then every two minutes while the song is current.
            // A plain "not found" is asked once more, in case part of the network was down at the time.
            if(result=="no-match")return failure==1?45000:Timeout.Infinite;
            if(result!="unavailable")return Timeout.Infinite;
            return failure==1?8000:failure==2?20000:failure==3?45000:120000;
        }
        void StartLyrics(bool retry=false,bool automatic=false)
        {
            if(disposed)return;
            if(!wantsLyrics || title.Length==0){
                if(lastLookup.Length>0 || request!=null){CancelLyrics();lyrics=new Lyrics();readableLyrics="";lastLookup="";}
                return;
            }
            if(!metadataVerified || confirming)return;
            string id=track+"|"+online;
            double length=lookupDuration>0 && (duration==0 || Math.Abs(lookupDuration-duration)<=2 ||
                (lastLookup==id && CrossfadeTrim(source,lookupDuration,duration))) ? lookupDuration:duration;
            if(!retry && lastLookup==id && lookupDuration==length)return;
            if(!automatic)lyricFailures=0;
            CancelLyrics();lastLookup=id;lookupDuration=length;int gen=lyricsGen;
            string a=artist,t=title,al=album;bool net=online,spotify=SpotifyTimeline(source);
            try{adjust=Library.GetOffset(a,t,al,length);}catch(IOException){adjust=0;}
            request=new CancellationTokenSource();var token=request.Token;
            lyrics=new Lyrics{Status="searching"};readableLyrics="";changed();
            Task.Run(delegate{
                Lyrics result;
                try{result=Library.Load(a,t,al,length,net,token,forceRefresh:retry,spotifyTimeline:spotify);}
                catch(OperationCanceledException){return;}
                catch(Exception){result=new Lyrics{Status="unavailable"};}
                string readable=Transcript(result);
                post(delegate{
                    if(disposed || gen!=lyricsGen)return;
                    lyrics=result;readableLyrics=readable;
                    if(net && (result.Status=="unavailable" || result.Status=="no-match")){
                        int delay=LyricRetryDelay(result.Status,++lyricFailures);
                        if(delay!=Timeout.Infinite)nextLyricRetry=uptime.ElapsedMilliseconds+delay;
                    }
                    changed();
                });
                // Cached line timing is shown at once; a word-timed source, if any, replaces it once found.
                bool due;
                try{due=net && Library.WordCheckDue(result,a,t,al,length);}catch(IOException){due=false;}catch(UnauthorizedAccessException){due=false;}
                if(!due)return;
                Lyrics better;
                try{better=Library.UpgradeWords(a,t,al,length,token,spotifyTimeline:spotify);}
                catch(OperationCanceledException){return;}
                catch(Exception){return;}
                if(better==null)return;
                string text=Transcript(better);
                post(delegate{
                    if(disposed || gen!=lyricsGen)return;
                    lyrics=better;readableLyrics=text;changed();
                });
            });
        }
        // At six JSON-escaped bytes per UTF-16 code unit, this still leaves room for player metadata
        // within the one-MiB state snapshot. Timed tracks retain their complete cue list.
        internal const int TranscriptLimit=128*1024;
        const int CueTextLimit=8192;
        static string ClipText(string value,int limit)
        {
            if(value.Length<=limit)return value;
            int end=limit-1;
            if(end>0 && Char.IsHighSurrogate(value[end-1]))--end;
            return value.Substring(0,end)+"…";
        }
        internal static string Transcript(Lyrics result)
        {
            if(result.Cues.Count==0)return ClipText(result.Plain,TranscriptLimit);
            var text=new StringBuilder();
            for(int i=0;i<result.Cues.Count && text.Length<=TranscriptLimit;++i)
            {
                if(i!=0)text.Append('\n');
                string line=result.Cues[i].Line;
                text.Append(line,0,Math.Min(line.Length,TranscriptLimit+1-text.Length));
            }
            return ClipText(text.ToString(),TranscriptLimit);
        }
        public int Deadline()
        {
            int cue=NextCue();
            long next=Math.Min(nextProbe,nextLyricRetry);
            if(next==Int64.MaxValue)return cue;
            int probe=(int)Math.Max(1,Math.Min(Int32.MaxValue,next-uptime.ElapsedMilliseconds));
            return cue==Timeout.Infinite?probe:Math.Min(probe,cue);
        }
        int NextCue(){return metadataVerified && !confirming && wantsLyrics && validPosition ?
            CueDeadline(Timed,publishedCue,playing,Elapsed,duration,adjust,rate):Timeout.Infinite;}
        public bool CueDue(){var timed=Timed;return metadataVerified && !confirming && wantsLyrics && validPosition && playing &&
            timed.Cues.Count>0 && timed.Index(Elapsed+adjust)!=publishedCue;}
        // Untimed lyrics get estimated cue times once the player reports a position and length.
        Lyrics estimate;string estimateText;double estimateDuration;
        Lyrics Timed{get{
            if(lyrics.Cues.Count>0 || String.IsNullOrWhiteSpace(readableLyrics) || !validPosition || !(duration>20))return lyrics;
            if(estimate==null || !ReferenceEquals(estimateText,readableLyrics) || Math.Abs(estimateDuration-duration)>.5){
                estimate=Lyrics.Estimate(readableLyrics,duration,lyrics.Source);estimateText=readableLyrics;estimateDuration=duration;
            }
            return estimate.Cues.Count>0?estimate:lyrics;
        }}
        internal static int CueDeadline(Lyrics lyrics,int published,bool playing,double position,double duration,double adjust,double rate)
        {
            if(!playing || lyrics.Cues.Count==0)return Timeout.Infinite;
            int current=lyrics.Index(position+adjust);
            // A seek or a slow state-file write may have crossed a cue since Fill sampled the playhead.
            if(current!=published)return 1;
            if(current+1>=lyrics.Cues.Count || (duration>0 && position>=duration))return Timeout.Infinite;
            double boundary=lyrics.Cues[current+1].At-adjust-lyrics.Offset;
            if(duration>0 && boundary>duration)return Timeout.Infinite;
            double delta=(boundary-position)/rate;
            return (int)Math.Max(1,Math.Min(Int32.MaxValue-1,Math.Ceiling(delta*1000)));
        }
        public void Fill(Dictionary<string,object> d)
        {
            // Keep the published position, duration and lyric line together while the broker identifies
            // a replacement recording. Its timeline can reach us ahead of its title and artist.
            if(!confirming || !metadataVerified)publishedTimeline=new PublishedTimeline{
                Playing=playing, Valid=metadataVerified && validPosition, Duration=metadataVerified?duration:0,
                Position=Elapsed, RecordingLength=metadataVerified?RecordingLength:"0"
            };
            var timing=publishedTimeline;
            d["title"]=metadataVerified?title:"";d["artist"]=metadataVerified?artist:"";
            d["album"]=metadataVerified?album:"";d["artwork"]=metadataVerified?artPath:"";d["source"]=source;d["sources"]=sources;
            d["status"]=status;d["trackState"]=trackState;d["playing"]=timing.Playing;d["duration"]=timing.Duration;d["position"]=timing.Valid ? Math.Round(timing.Position,2) : (double?)null;
            var timed=timing.Valid?Timed:lyrics;
            FillLyrics(d,timed,readableLyrics,wantsLyrics,metadataVerified && title.Length>0,timing.Valid,timing.Position+adjust,online);
            publishedCue=timed.Index(timing.Position+adjust);
            d["offsetMs"]=(int)Math.Round(1000*adjust);d["recordingLength"]=timing.RecordingLength??"0";
        }
        internal static void FillLyrics(Dictionary<string,object> d,Lyrics lyrics,string readable,bool wanted,bool trackPresent,bool position,double elapsed,bool online)
        {
            string mode,status;
            // Timing quality for readers: word (per-word stamps), line (line-synced; the widget fills the line at a
            // singing pace), estimated (untimed text spread over the track), none (plain text or no lyrics).
            bool worded=lyrics.Cues.Any(c=>c.Marks!=null);
            if(!wanted){mode="disabled";status="Lyrics paused";}
            else if(!trackPresent){mode="waiting";status="Waiting for a track";}
            else if(lyrics.Cues.Count>0 && lyrics.Estimated && position){mode="synced";status="Untimed lyrics · estimated timing";}
            else if(lyrics.Cues.Count>0){mode=position?"synced":"no-timeline";status=position?(worded?"Word-synced lyrics":"Synced lyrics"):"Player has no playback position";}
            else if(!String.IsNullOrWhiteSpace(readable)){mode="plain";status="Untimed lyrics";}
            else{
                mode=lyrics.Status;
                switch(mode){
                    case "searching":status="Finding lyrics…";break;
                    case "instrumental":status="Instrumental recording";break;
                    case "unavailable":status="Lyrics service unavailable";break;
                    case "ambiguous":status="Multiple recordings match";break;
                    case "offline":status="No offline lyrics";break;
                    default:mode=online?"no-match":"offline";status=online?"No verified lyrics found":"No offline lyrics";break;
                }
            }
            d["lyricMode"]=mode;d["lyricStatus"]=status;
            d["lyricTiming"]=mode!="synced" && mode!="no-timeline"?"none":lyrics.Estimated?"estimated":worded?"word":"line";
            d["lyricSource"]=mode=="synced"||mode=="no-timeline"||mode=="plain"||mode=="instrumental"?lyrics.Source:"";
            d["plainLyrics"]=mode=="plain"||mode=="no-timeline"?readable:"";
            d["current"]="";d["previous"]="";d["next"]="";d["following"]="";d["lyricGap"]="";
            d["cueIndex"]=-1;d["previousLines"]=new string[0];d["nextLines"]=new string[0];
            d["cueStart"]=-1.0;d["cueEnd"]=-1.0;d["cueMarks"]=new double[0];
            if(mode!="synced")return;
            int index=lyrics.Index(elapsed);
            d["cueIndex"]=index;
            if(index>=0){
                // Times use the published position plus offsetMs, so a reader can follow the line word by word.
                var cue=lyrics.Cues[index];
                d["cueStart"]=Math.Round(cue.At-lyrics.Offset,3);
                d["cueEnd"]=index+1<lyrics.Cues.Count?Math.Round(lyrics.Cues[index+1].At-lyrics.Offset,3):-1.0;
                if(cue.Marks!=null){
                    var flat=new List<double>(Math.Min(256,cue.Marks.Count*2));
                    foreach(var mark in cue.Marks.Take(128)){flat.Add(mark.Key);flat.Add(Math.Round(mark.Value-lyrics.Offset,3));}
                    d["cueMarks"]=flat.ToArray();
                }
            }
            d["previousLines"]=ContextLines(lyrics,index-1,-1);
            d["nextLines"]=ContextLines(lyrics,index+1,1);
            if(index>=0)d["current"]=ClipText(lyrics.Cues[index].Line,CueTextLimit);
            if(index>0)d["previous"]=ClipText(lyrics.Cues[index-1].Line,CueTextLimit);
            var next=new List<string>(4);
            for(int i=index+1;i<lyrics.Cues.Count && next.Count<4;++i)
                if(!String.IsNullOrWhiteSpace(lyrics.Cues[i].Line))next.Add(ClipText(lyrics.Cues[i].Line,CueTextLimit));
            if(next.Count>0)d["next"]=next[0];
            if(next.Count>1)d["following"]=String.Join("\n",next.Skip(1));
            if(index<0)d["lyricGap"]="Intro";
            else if(String.IsNullOrWhiteSpace(lyrics.Cues[index].Line))d["lyricGap"]=next.Count>0?"Between lines":"End of lyrics";
        }
        static List<string> ContextLines(Lyrics lyrics,int start,int step)
        {
            var lines=new List<string>();
            int budget=8192;
            for(int i=start;i>=0 && i<lyrics.Cues.Count && budget>0 && lines.Count<96;i+=step){
                var text=lyrics.Cues[i].Line;
                if(String.IsNullOrWhiteSpace(text))continue;
                string line=ClipText(text,Math.Min(768,budget));
                lines.Add(line);budget-=line.Length;
            }
            return lines;
        }
        double RecordingDuration {get{return lastLookup.Length>0 && lookupDuration>0 ? lookupDuration:duration;}}
        string RecordingLength {get{return Math.Round(RecordingDuration).ToString(CultureInfo.InvariantCulture);}}
        public bool MatchesExpected(Dictionary<string,object> request)
        {
            if(confirming || !metadataVerified){status="Command skipped while identifying the recording.";changed();return false;}
            string[] names={"expectedTitle","expectedArtist","expectedSource","expectedAlbum","expectedLength"};
            string[] actual={title,artist,source,album,RecordingLength};
            for(int i=0;i<names.Length;i++)
            {
                object expected;
                if(request.TryGetValue(names[i],out expected) && !String.Equals(expected as string,actual[i],StringComparison.Ordinal))
                { status="Command skipped because the recording changed."; changed();return false; }
            }
            return true;
        }
        public async void Command(string cmd,string value)
        {
            if(session==null || disposed)return;
            var target=session;
            try
            {
                if(cmd=="playpause")await Result(target.TryTogglePlayPauseAsync()).ConfigureAwait(false);
                else if(cmd=="next")await Result(target.TrySkipNextAsync()).ConfigureAwait(false);
                else if(cmd=="previous")await Result(target.TrySkipPreviousAsync()).ConfigureAwait(false);
                else if(cmd=="offset"){int ms;if(Int32.TryParse(value,out ms) && title.Length>0){Library.SaveOffset(artist,title,album,RecordingDuration,ms);adjust=Library.GetOffset(artist,title,album,RecordingDuration);changed();}}
                else if(cmd=="importLrc" && title.Length>0){Library.Import(artist,title,album,RecordingDuration,value);StartLyrics(true);changed();}
                else if(cmd=="retryLyrics" && wantsLyrics && title.Length>0){StartLyrics(true);changed();}
            }
            catch(Exception e){post(delegate{if(!disposed){status="Command unavailable: "+Describe(e);changed();}});}
        }
        public void Dispose()
        {
            disposed=true; lifetime.Cancel();lifetime.Dispose();WatchPlayback(new Session[0]);Detach();
            UnwatchManager();
        }
    }
}

