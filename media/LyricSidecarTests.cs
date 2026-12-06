using System;
using System.IO;

namespace DesktopStudio.Media
{
    internal static class LyricSidecarTests
    {
        static void Check(bool ok,string message)
        {
            if (!ok) throw new InvalidOperationException("Lyric sidecar: "+message);
        }

        static string Line(Lyrics lyrics,double at)
        {
            int index=lyrics.Index(at);
            return index<0 ? "" : lyrics.Cues[index].Line;
        }

        public static void Run()
        {
            string root=Path.Combine(Path.GetTempPath(),"DesktopStudio-lyric-sidecars-"+Guid.NewGuid().ToString("N"));
            string folder=Path.Combine(root,"Sidecars");
            Directory.CreateDirectory(folder);
            try
            {
                var track=new LyricTrack("Band","Tune","Record",12);
                string lrc=Path.Combine(folder,"Band - Tune.lrc");
                string srt=Path.Combine(folder,"Band - Tune.srt");
                string vtt=Path.Combine(folder,"Band - Tune.vtt");
                File.WriteAllText(lrc,"[ar:Band]\n[ti:Tune]\n[al:Record]\n[length:00:12.00]\n[offset:500]\n[00:03.000]Fixture");
                var hit=LyricSidecars.Find(track,root);
                Check(hit!=null && hit.Source=="local LRC" && Line(Lyrics.Parse(hit.Synced,hit.Source),2.5)=="Fixture","metadata-verified LRC and offset");
                File.WriteAllText(lrc,"[ar:Other]\n[00:01.000]Mismatch");
                Check(LyricSidecars.Read(track,lrc)==null,"reject artist mismatch");

                File.WriteAllText(srt,"1\r\n00:00:01,125 --> 00:00:05,000\r\n<i>Test</i> &amp;\r\nfixture\r\n\r\n2\r\n00:00:03,000 --> 00:00:04,000\r\nSecond\r\n\r\n3\r\n00:00:06,000 --> 00:00:07,000\r\nThird");
                hit=LyricSidecars.Find(track,root);
                Check(hit!=null && hit.Source=="local SRT","miss on wrong LRC falls through to SRT");
                var cues=Lyrics.Parse(hit.Synced,hit.Source);
                Check(Line(cues,1.124)=="" && Line(cues,1.125)=="Test & fixture" &&
                      Line(cues,3)=="Test & fixture / Second" && Line(cues,4)=="Test & fixture","real millisecond boundaries and overlap");
                Check(Line(cues,5)=="" && Line(cues,6)=="Third" && Line(cues,7)=="","instrumental gap and final end");
                File.Delete(srt);

                string vttBody="WEBVTT\nTitle: Tune\nArtist: Band\n\nNOTE\nAlbum: Record\n\nfirst\n00:01.000 --> 00:02.000 align:center\n<v Test>First</v>\n\n00:02.000 --> 00:03.000\n<c.highlight>Next</c>";
                File.WriteAllText(vtt,vttBody);
                hit=LyricSidecars.Find(new LyricTrack("Band - Topic","Band – Tune (Official Audio)","Record",12),root);
                Check(hit!=null && hit.Source=="local WebVTT","clean filename alias and WebVTT header");
                cues=Lyrics.Parse(hit.Synced,hit.Source);
                Check(cues.Cues.Count==3 && Line(cues,1)=="First" && Line(cues,2)=="Next" && Line(cues,3)=="","touching intervals and markup");
                File.WriteAllText(vtt,vttBody.Replace("Title: Tune","Title: Tune (Live)"));
                Check(LyricSidecars.Read(track,vtt)==null,"reject recording qualifier conflict");
                File.WriteAllText(vtt,vttBody.Replace("Album: Record","Album: Live at Hall"));
                Check(LyricSidecars.Read(track,vtt)==null,"reject album conflict");
                File.WriteAllText(vtt,vttBody.Replace("Album: Record","Duration: 52"));
                Check(LyricSidecars.Read(track,vtt)==null,"reject declared length conflict");
                File.WriteAllText(vtt,vttBody.Replace("00:03.000","03:03.000"));
                Check(LyricSidecars.Read(track,vtt)==null,"reject cues past song duration");
                File.WriteAllText(vtt,"WEBVTT\n\n00:02.000 --> 00:01.000\nOut of order");
                Check(LyricSidecars.Read(track,vtt)==null,"reject inverted intervals");
                File.WriteAllText(lrc,"Untimed fixture");
                Check(LyricSidecars.Read(track,lrc)==null,"plain text never gains a fabricated timeline");
                File.WriteAllText(Path.Combine(root,"Outside - Tune.lrc"),"[00:01]Private fixture");
                Check(LyricSidecars.Find(new LyricTrack("..\\Outside","Tune","",0),root)==null,
                    "metadata cannot walk above Sidecars");
            }
            finally
            {
                foreach (string file in Directory.GetFiles(folder)) File.Delete(file);
                Directory.Delete(folder);
                foreach (string file in Directory.GetFiles(root)) File.Delete(file);
                Directory.Delete(root);
            }
        }
    }
}
