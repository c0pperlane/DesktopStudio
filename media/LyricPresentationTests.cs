using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.IO;
using System.Text;
using System.Web.Script.Serialization;

namespace DesktopStudio.Media
{
    internal static class LyricPresentationTests
    {
        static void Expect(Dictionary<string,object> state,string key,string value)
        {
            if(!Object.Equals(state[key],value))throw new InvalidOperationException("Lyric presentation: "+key+" should be "+value);
        }
        public static void Run()
        {
            CheckTranscriptLimits();
            var state=new Dictionary<string,object>();
            var lyrics=Lyrics.Parse("[00:05]One\n[00:09]\n[00:13]Two\n[00:15]Three\n[00:18]","test source");
            const string body="One\n\nTwo\nThree";
            SessionFeed.FillLyrics(state,lyrics,body,true,true,true,1,true);
            Expect(state,"lyricMode","synced");Expect(state,"lyricGap","Intro");
            Expect(state,"current","");Expect(state,"next","One");Expect(state,"following","Two\nThree");
            SessionFeed.FillLyrics(state,lyrics,body,true,true,true,10,true);
            Expect(state,"lyricGap","Between lines");Expect(state,"previous","One");Expect(state,"next","Two");
            SessionFeed.FillLyrics(state,lyrics,body,true,true,true,16,true);
            Expect(state,"current","Three");Expect(state,"previous","Two");Expect(state,"lyricSource","test source");
            var past=(List<string>)state["previousLines"];
            if((int)state["cueIndex"]!=3 || past.Count!=2 || past[0]!="Two" || past[1]!="One")
                throw new InvalidOperationException("Context must follow cue order in both directions");
            SessionFeed.FillLyrics(state,lyrics,body,true,true,true,6,true);
            Expect(state,"previous","");Expect(state,"current","One");Expect(state,"next","Two");
            SessionFeed.FillLyrics(state,lyrics,body,true,true,true,19,true);
            Expect(state,"lyricGap","End of lyrics");Expect(state,"next","");
            SessionFeed.FillLyrics(state,lyrics,body,true,true,false,0,true);
            Expect(state,"lyricMode","no-timeline");Expect(state,"plainLyrics",body);Expect(state,"current","");
            var plain=Lyrics.Parse("Untimed first line\nUntimed second line","another source");
            SessionFeed.FillLyrics(state,plain,plain.Plain,true,true,true,300,true);
            Expect(state,"lyricMode","plain");Expect(state,"plainLyrics",plain.Plain);Expect(state,"current","");
            foreach(string mode in new[]{"searching","instrumental","ambiguous","unavailable","no-match","offline"})
            {
                SessionFeed.FillLyrics(state,new Lyrics{Status=mode},"",true,true,false,0,true);
                Expect(state,"lyricMode",mode);Expect(state,"current","");Expect(state,"plainLyrics","");
            }
            SessionFeed.FillLyrics(state,lyrics,body,false,true,true,16,false);
            Expect(state,"lyricMode","disabled");Expect(state,"next","");Expect(state,"lyricSource","");
            if((int)state["cueIndex"]!=-1 || ((string[])state["nextLines"]).Length!=0)
                throw new InvalidOperationException("Disabled lyrics retained a stale cue window");
            SessionFeed.FillLyrics(state,lyrics,body,true,false,true,16,false);
            Expect(state,"lyricMode","waiting");Expect(state,"current","");Expect(state,"plainLyrics","");Expect(state,"lyricSource","");
            if(SessionFeed.CueDeadline(lyrics,0,false,6,18,0,1)!=System.Threading.Timeout.Infinite ||
               SessionFeed.CueDeadline(lyrics,0,true,6,18,0,1)!=3000 ||
               SessionFeed.CueDeadline(lyrics,0,true,6,0,0,2)!=1500 ||
               SessionFeed.CueDeadline(lyrics,0,true,6,18,.5,1)!=2500)
                throw new InvalidOperationException("Pause, rate, offset and unknown-duration cue scheduling");
            if(SessionFeed.CueDeadline(lyrics,3,true,6,18,0,1)!=1 ||
               SessionFeed.CueDeadline(lyrics,-1,true,5.001,18,0,1)!=1 ||
               SessionFeed.CueDeadline(lyrics,3,true,18,18,0,1)!=1 ||
               SessionFeed.CueDeadline(lyrics,4,true,18,18,0,1)!=System.Threading.Timeout.Infinite ||
               SessionFeed.CueDeadline(lyrics,3,true,17,17,0,1)!=System.Threading.Timeout.Infinite)
                throw new InvalidOperationException("Seek, crossed deadline, final cue and clipped playhead scheduling");
        }
        static void CheckTranscriptLimits()
        {
            var regular=Lyrics.Parse("[00:01]One\n[00:02]\n[00:05]Two","test");
            if(SessionFeed.Transcript(regular)!="One\n\nTwo")throw new InvalidOperationException("Complete regular transcript");
            string fitting=new String('a',SessionFeed.TranscriptLimit);
            if(SessionFeed.Transcript(new Lyrics{Plain=fitting})!=fitting)throw new InvalidOperationException("Complete transcript at limit");
            string unicode=fitting.Substring(0,fitting.Length-2)+Char.ConvertFromUtf32(0x1f3b5)+"end";
            string clipped=SessionFeed.Transcript(new Lyrics{Plain=unicode});
            if(!clipped.EndsWith("…") || Char.IsSurrogate(clipped[clipped.Length-2]))throw new InvalidOperationException("Unicode transcript clipping");
            var repeated=new Lyrics{Source="test"};
            string escaped=new String('<',32*1024);
            for(int i=0;i<512;++i)repeated.Cues.Add(new Cue{At=i,Line=escaped});
            string text=SessionFeed.Transcript(repeated);
            if(text.Length!=SessionFeed.TranscriptLimit || !text.EndsWith("…"))throw new InvalidOperationException("Bounded repeated timestamps");
            var state=new Dictionary<string,object>{{"workerPid",Process.GetCurrentProcess().Id}};
            var json=new JavaScriptSerializer();
            SessionFeed.FillLyrics(state,repeated,text,true,true,true,10,true);
            if(Encoding.UTF8.GetByteCount(json.Serialize(state))>1024*1024)throw new InvalidOperationException("Timed snapshot exceeds IPC limit");
            SessionFeed.FillLyrics(state,repeated,text,true,true,false,0,true);
            string snapshot=json.Serialize(state);
            int bytes=Encoding.UTF8.GetByteCount(snapshot);
            if(bytes<=128*1024 || bytes>1024*1024)throw new InvalidOperationException("Transcript snapshot size");
            string folder=Path.Combine(Path.GetTempPath(),"desktopstudio-lyric-state-"+Guid.NewGuid().ToString("N"));
            string path=Path.Combine(folder,"state.json");
            try
            {
                using(var worker=new Host(folder))File.WriteAllText(path,snapshot,new UTF8Encoding(false));
                if(File.Exists(path))throw new InvalidOperationException("Large lyric snapshot survived worker shutdown");
            }
            finally{if(File.Exists(path))File.Delete(path);if(Directory.Exists(folder))Directory.Delete(folder);}
        }
    }
}
