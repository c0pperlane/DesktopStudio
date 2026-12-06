using System;
using System.Collections.Generic;
using System.Globalization;
using System.IO;
using System.Threading;
using System.Web.Script.Serialization;

namespace DesktopStudio.Media
{
    static class LyricLibraryTests
    {
        static void Check(bool ok,string message)
        {
            if (!ok) throw new Exception("FAIL lyrics: "+message);
        }
        static void Gateway()
        {
            var wanted=new LyricTrack("Example Artist","Example Track","Example Album",180);
            var json=new JavaScriptSerializer();
            var meta=new { artist=wanted.Artist,title=wanted.Title,album=wanted.Album,duration="3:00",isrc="X1" };
            var line=new[]{new { start=1250,end=3600,text="Test line" }};
            Func<string,string,int,string,object> row=(artist,isrc,seconds,label)=>new {
                artist=artist,title=wanted.Title,album=wanted.Album,duration=seconds,isrc=isrc,
                upstreamProvider=label,syncLevel="line",timed=line,plain="Test line"
            };
            var body=json.Serialize(new {metadata=meta,tracks=new[]{
                row("Other Artist","X1",180,"Incorrect artist"),row(wanted.Artist,"X2",180,"Incorrect ISRC"),
                row(wanted.Artist,"X1",210,"Other edition"),row(wanted.Artist,"X1",180,"Fixture")
            }});
            var found=LiriQo.Find(wanted,url=>body);
            Check(found!=null && found.Source=="LiriQo · Fixture" && Lyrics.Parse(found.Synced,"").Cues[0].At==1.25,"verified gateway attribution and millisecond timing");
            Check(LiriQo.Find(new LyricTrack("Other Artist",wanted.Title,"",180),url=>body)==null,"reject wrong resolved identity");
            Check(LiriQo.Find(wanted,url=>json.Serialize(new {tracks=new[]{row(wanted.Artist,"X1",180,"Unknown")}}))==null,"require independent catalog evidence");
            string bad=json.Serialize(new {metadata=meta,tracks=new[]{row(wanted.Artist,"X2",180,"Mismatched") }});
            Check(LiriQo.Find(wanted,url=>bad)==null,"ISRC conflict cannot supply a lyric");
            var contrary=new { album="Live at Hall",duration=270,plain="Another version" };
            Check(LiriQo.Find(wanted,url=>json.Serialize(new {metadata=meta,tracks=new[]{contrary}}))==null,"unattributed result cannot erase its conflicting version");
            var empty=new { artist=wanted.Artist,title=wanted.Title,album=wanted.Album,duration=180,syncLevel="line",timed=new[]{new {start=0,text=" "}},upstreamProvider="Empty" };
            body=json.Serialize(new {metadata=meta,tracks=new object[]{empty,contrary},primary=row(wanted.Artist,"X1",180,"Primary")});
            var primary=LiriQo.Find(wanted,url=>body);
            Check(primary!=null && primary.Source=="LiriQo · Primary" && primary.Synced.Length>0,"select usable primary when listed candidates have no lyrics");
            Check(LiriQo.Find(wanted,url=>url.Contains("full=1")?body:null,true)!=null,"full gateway fallback");
            var credit="{\"t\":-1,\"c\":[{\"tx\":\"Composer: \"},{\"tx\":\"Example\"}]}";
            Check(LiriQo.PlainText(credit)=="" && LiriQo.PlainText(credit+"\nFixture words")=="Fixture words",
                "serialized NetEase credits are not a lyric transcript");
            Check(Lyrics.Parse("[00:02.10]<00:02.10>One <00:02.50>line","").Cues[0].Line=="One line","enhanced LRC line display");
            var timed=Lyrics.Parse("[00:02.10] <00:02.10>One <00:02.50>line ","").Cues[0].Marks;
            Check(timed!=null && timed.Count==2 && timed[0].Key==0 && timed[0].Value==2.1 && timed[1].Key==4 && timed[1].Value==2.5,
                "enhanced LRC word timing follows the trimmed line");
            var twice=Lyrics.Parse("[00:01.00][00:09.00]<00:01.00>Twice","").Cues;
            Check(twice.Count==2 && twice[0].Marks==null && twice[1].Marks==null,
                "word timing is dropped from a line sung more than once");
        }
        internal static void Run()
        {
            Gateway();
            string dir=Path.Combine(Path.GetTempPath(),"DesktopStudio-lyric-library-"+Guid.NewGuid().ToString("N"));
            Directory.CreateDirectory(dir);
            try
            {
                const string artist="Example Artist", title="Example Track", album="Example Album";
                var key=Library.Key(artist,title);
                var version=Library.Key(key,album+"|180");
                string legacy=Path.Combine(dir,version+".json"),cache=Path.Combine(dir,version+".verified.json");
                var json=new JavaScriptSerializer();
                string shortened=Path.Combine(dir,Library.Key(key,album+"|168")+".verified.json");
                var release=new {Artist=artist,Title=title,Album=album+" - Single",Duration=180.317,Id="12345"};
                File.WriteAllText(shortened,json.Serialize(new {Artist=artist,Title=title,Album=album,Duration=180.0,
                    Source="LRCLIB",Synced="[00:02]Fixture",SpotifyRelease=release}));
                Check(Library.Load(artist,title,album,168.317,false,CancellationToken.None,dir,spotifyTimeline:true).Cues.Count==1 &&
                    Library.Load(artist,title,album,168.0,false,CancellationToken.None,dir,spotifyTimeline:true).Cues.Count==0 &&
                    Library.Load(artist,title,album,168.317,false,CancellationToken.None,dir).Cues.Count==0,
                    "offline cache rechecks Spotify source and precise release evidence");
                Func<int,Lyrics> load=seconds=>Library.Load(artist,title,album,seconds,false,CancellationToken.None,dir);
                File.WriteAllText(legacy,json.Serialize(new {artistName=artist,trackName=title,albumName=album,duration=180,syncedLyrics="",plainLyrics=""}));
                Check(load(180).Status=="offline","empty old hit does not block lookup");
                File.WriteAllText(legacy,json.Serialize(new {artistName="Cover Artist",trackName=title,duration=180,syncedLyrics="[00:01]Wrong"}));
                Check(load(180).Status=="offline","discard wrong-artist legacy hit");
                File.WriteAllText(legacy,json.Serialize(new {artistName=artist,trackName=title,albumName=album,duration=180,syncedLyrics="[00:01]Fixture"}));
                File.Copy(legacy,Path.Combine(dir,Library.Key(key,album+"|0")+".json"));
                Check(load(0).Status=="offline","legacy single result cannot settle an unknown recording length");
                File.WriteAllText(cache,"{");
                Check(load(180).Source=="LRCLIB (cache)" && load(180).Cues.Count==1,"recover a verified legacy cache despite a corrupt new cache");
                File.WriteAllText(cache,json.Serialize(new {Artist=artist,Title=title,Album=album,Duration=180,Source="Fixture source",Instrumental=true}));
                Check(load(180).Status=="instrumental","explicit verified instrumental");
                File.WriteAllText(cache,json.Serialize(new {Artist=artist,Title=title,Album=album,Duration=180,Source="Fixture source",Plain="Fixture text"}));
                Check(load(180).Plain=="Fixture text" && load(180).Cues.Count==0,"untimed cache stays untimed");
                var path=Path.Combine(dir,"chosen.lrc");
                File.WriteAllText(path,"[00:01]Manually bound");
                Library.Import("",title,"",0,path,dir);
                Check(Library.Load("",title,"",0,false,CancellationToken.None,dir).Cues.Count==1,"explicit import for a title-only player");
                File.WriteAllText(path,"[ar:Example Artist]\n[ti:Example Track]\n[00:02.00]Selected");
                Library.Import(artist,title,album,180,path,dir);
                Check(load(180).Source=="local LRC" && load(180).Cues[0].Line=="Selected","manual import precedes online cache");
                Check(load(210).Status=="offline","import stays with its recording");
                File.WriteAllText(path,"[ar:Cover Artist]\n[00:01]Wrong");
                bool rejected=false;
                try { Library.Import(artist,title,album,180,path,dir); } catch(InvalidDataException){rejected=true;}
                Check(rejected && load(180).Cues[0].Line=="Selected","wrong import preserves previous override");
                File.WriteAllText(Path.Combine(dir,key+".offset"),"300");
                Library.SaveOffset(artist,title,album,180,1750,dir);
                Check(Library.GetOffset(artist,title,album,180,dir)==1.75 && Library.GetOffset(artist,title,album,210,dir)==0.3,"per-recording offset with legacy fallback");
                bool cancelled=false;
                try { Library.Load(artist,title,album,180,true,new CancellationToken(true),dir); } catch(OperationCanceledException){cancelled=true;}
                Check(cancelled,"cancel before returning a result");
            }
            finally { Directory.Delete(dir,true); }
        }
    }
}
