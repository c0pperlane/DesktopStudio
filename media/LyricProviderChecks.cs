using System;
using System.Collections.Generic;
using System.Linq;
using System.Net;
using System.Threading;

namespace DesktopStudio.Media
{
    static class LyricProviderChecks
    {
        const string Row = "{\"artistName\":\"Test Artist\",\"trackName\":\"Test Song\",\"albumName\":\"Record\",\"duration\":150,\"id\":8,\"syncedLyrics\":\"[00:11.250]fixture\"}";
        const string Apple = "{\"results\":[{\"kind\":\"song\",\"artistName\":\"Test Artist\",\"trackName\":\"Test Song\",\"collectionName\":\"Record\",\"trackTimeMillis\":150000,\"trackId\":123}]}";
        const string Ttml = "<tt xmlns:amll='http://www.example.test/amll' xmlns:ttm='http://www.w3.org/ns/ttml#metadata'><head><metadata><amll:meta key='appleMusicId' value='123'/><amll:meta key='artists' value='Test Artist'/><amll:meta key='musicName' value='Test Song'/></metadata></head><body><div><p begin='0:12.125'><span>one </span><span>two</span><span ttm:role='x-translation'>skip</span></p><p begin='14.32'>three</p></div></body></tt>";
        static void Check(bool condition,string check)
        {
            if (!condition) throw new InvalidOperationException("Lyrics provider check failed: " + check);
        }
        static string Envelope(string data) { return "{\"subsonic-response\":{\"status\":\"ok\"," + data + "}}"; }

        public static void Run()
        {
            SpotifyReleaseChecks();
            var track = new LyricTrack("Test Artist","Test Song","Record",150);
            var seen = new List<string>();
            var lookup = LyricProviders.Find(track,CancellationToken.None,(url,token) => {
                seen.Add(url);
                return Row;
            }, null,null);
            // Line-synced: the other first-round services are still asked once each for word timing.
            Check(lookup.Hit != null && lookup.Hit.Source == "LRCLIB" && seen.Count(u => u.Contains("lrclib.net")) == 1 && seen[0].Contains("/get?"),"verified first result");

            // Racing: a dead service and a slow one do not hold up the service that answers.
            var raced = new List<string>();
            var started = DateTime.UtcNow;
            lookup = LyricProviders.Find(track,CancellationToken.None,(url,token) => {
                lock (raced) raced.Add(url);
                if (url.Contains("lrclib.net")) throw new WebException("tunnel");
                if (url.Contains("itunes.apple.com")) return Apple;
                if (url.Contains("raw.githubusercontent.com")) return Ttml;
                // Everything else hangs until the race is decided.
                token.WaitHandle.WaitOne(TimeSpan.FromSeconds(10));
                token.ThrowIfCancellationRequested();
                return null;
            }, null,null,false,race:true);
            Check(lookup.Hit != null && lookup.Hit.Source == "AMLL" && (DateTime.UtcNow - started).TotalSeconds < 8 &&
                lookup.Trace.Any(line => line.StartsWith("AMLL: line-timed lyrics")),"parallel lookup takes the first verified answer");

            string plain = Row.Replace("syncedLyrics","plainLyrics").Replace("[00:11.250]","");
            seen.Clear();
            lookup = LyricProviders.Find(track,CancellationToken.None,(url,token) => {
                seen.Add(url);
                if (url.Contains("lrclib.net")) return url.Contains("/get?") ? plain : "[" + plain + "]";
                if (url.Contains("itunes.apple.com")) return Apple;
                if (url.Contains("raw.githubusercontent.com")) return Ttml;
                return null;
            },null,null);
            Check(lookup.Hit != null && lookup.Hit.Source == "AMLL" && lookup.Hit.Synced.Contains("[00:12.125]one two")
                && lookup.Hit.Synced.Contains("[00:14.320]three") && !lookup.Hit.Synced.Contains("skip"),"TTML timing and fallback over plain");
            Check(seen.Count == seen.Distinct().Count(),"duplicate HTTP requests");

            foreach (var invalid in new[] { Ttml.Replace("value='123'","value='321'"), Ttml.Replace("Test Artist","Cover Artist"),
                "<!DOCTYPE x [<!ENTITY y SYSTEM 'file:///nonexistent'>]>" + Ttml })
            {
                lookup = LyricProviders.Find(track,CancellationToken.None,(url,token) => url.Contains("itunes.apple.com") ? Apple
                    : url.Contains("raw.githubusercontent.com") ? invalid : url.Contains("lrclib.net") ? plain : null, null,null);
                Check(lookup.Hit != null && lookup.Hit.Source == "LRCLIB" && lookup.Hit.Plain == "fixture","reject wrong or unsafe TTML");
            }

            lookup = LyricProviders.Find(new LyricTrack("Test Artist","Test Song","",0),CancellationToken.None,(url,token) =>
                url.Contains("lrclib.net") ? "["+Row+","+Row.Replace("150","209")+"]" : Row,null,null);
            Check(lookup.Ambiguous && lookup.Hit == null && lookup.Requests > 1,"unresolved incompatible recordings try independent providers");

            lookup = LyricProviders.Find(new LyricTrack("Test Artist","Test Song","Record",0),CancellationToken.None,(url,token) =>
                url.Contains("lrclib.net") ? "["+Row+","+Row.Replace("150","209")+"]" : url.Contains("itunes.apple.com") ? Apple :
                url.Contains("raw.githubusercontent.com") ? Ttml : null,null,null);
            Check(!lookup.Ambiguous && lookup.Hit!=null && lookup.Hit.Source=="AMLL","another verified provider resolves a catalog tie");

            lookup = LyricProviders.Find(track,CancellationToken.None,(url,token) =>
                url.Contains("lrclib.net") ? Row.Replace("Test Artist","Cover Artist") : null,null,null);
            Check(lookup.Hit == null && !lookup.Unavailable,"wrong artist");
            int outageRequests = 0;
            lookup = LyricProviders.Find(track,CancellationToken.None,(url,token) => {
                if (url.Contains("lrclib.net")) { outageRequests++; throw new WebException("offline fixture"); }
                return null;
            },null,null);
            Check(lookup.Hit == null && lookup.Unavailable && outageRequests == 1 && lookup.Requests < 11,"host outage isolation"); // one request per other service, two for AMLL storefronts
            Check(lookup.Trace.Count >= 8 && lookup.Trace[0].StartsWith("LRCLIB query 1: unavailable") &&
                  lookup.Trace.Any(t => t.StartsWith("NetEase: no verified match")) && lookup.Trace.Any(t => t.StartsWith("Kugou: no verified match")) &&
                  lookup.Trace.Any(t => t.StartsWith("QQ Music: no verified match")) && lookup.Trace.Any(t => t.StartsWith("lyrics.ovh: no verified match")),
                "provider trace separates outages from misses");
            var routes = new HashSet<string>();
            lookup = LyricProviders.Find(track,CancellationToken.None,(url,token) => {
                if (!routes.Add(url)) throw new Exception("Repeated lyric request");
                if (url.Contains("fast=1")) throw new WebException("fixture timeout",WebExceptionStatus.Timeout);
                return null;
            },null,null);
            Check(routes.Any(s=>s.Contains("full=1")) && lookup.Requests <= LyricProviders.MaxRequests,"bounded final federated fallback");
            LyricOpenCatalogs.SelfTest();
            Check(LyricCoverage.OnlineSources.Length + LyricCoverage.LocalSources.Length == 13 && LyricCoverage.AlternatePaths.Length >= 19,
                "coverage inventory distinguishes sources from alternate queries");

            var song=new LyricTrack("ThxSoMch","Hate.","Hate.",122);
            string single=Row.Replace("Test Artist","ThxSoMch").Replace("Test Song","Hate.").Replace("Record","Hate.").Replace("150","135");
            string variants="["+single+","+single.Replace("\"albumName\":\"Hate.","\"albumName\":\"Sleez")+","+
                single.Replace("\"albumName\":\"Hate.","\"albumName\":\"Compilation")+","+single.Replace("135","142")+"]";
            lookup=LyricProviders.Find(song,CancellationToken.None,(url,token)=>url.Contains("lrclib.net")?variants:null,null,null,true);
            Check(lookup.Hit!=null && lookup.Hit.Synced=="" && lookup.Hit.Plain=="fixture","release consensus displays text on a shortened Spotify timeline");
            var music = LyricCatalog.Subsonic(track,url => url.Contains("search3.view")
                ? Envelope("\"searchResult3\":{\"song\":[{\"id\":\"u/1\",\"artist\":\"Test Artist\",\"title\":\"Test Song\",\"album\":\"Record\",\"duration\":150}]}")
                : url.Contains("id=u%2F1") ? Envelope("\"lyricsList\":{\"structuredLyrics\":[{\"displayArtist\":\"Wrong Artist\",\"synced\":true,\"line\":[{\"start\":0,\"value\":\"wrong\"}]},{\"synced\":true,\"offset\":100,\"line\":[{\"start\":9900,\"value\":\"good\"}]}]}") : null,
                "https://music.example.test","fixture-key");
            Check(music != null && music.Source == "OpenSubsonic" && music.Synced.Contains("[offset:100]")
                && music.Synced.Contains("[00:09.900]good") && !music.Synced.Contains("wrong"),"structured lyrics by verified server ID");
            using (var cancelled = new CancellationTokenSource())
            {
                cancelled.Cancel(); bool threw = false;
                try { LyricProviders.Find(track,cancelled.Token,(url,token) => { throw new Exception("should not fetch"); },null,null); }
                catch (OperationCanceledException) { threw = true; }
                Check(threw,"cancellation");
            }
            using (var changed = new CancellationTokenSource())
            {
                bool threw = false;
                try { LyricProviders.Find(track,changed.Token,(url,token) => { changed.Cancel(); return Row; },null,null); }
                catch (OperationCanceledException) { threw = true; }
                Check(threw,"song changed before accepting a response");
            }
        }

        static void SpotifyReleaseChecks()
        {
            var reported=new LyricTrack("Artist","Song","Song",118.21);
            const string apple="{\"results\":[{\"kind\":\"song\",\"artistName\":\"Artist & Guest\",\"trackName\":\"Song\",\"collectionName\":\"Song - Single\",\"trackTimeMillis\":130210,\"trackId\":123}]}";
            const string gateway="{\"metadata\":{\"artist\":\"Artist & Guest\",\"title\":\"Song\",\"album\":\"Song\",\"duration\":130},\"tracks\":[{\"artist\":\"Artist, Guest\",\"title\":\"Song\",\"album\":\"Song\",\"duration\":130,\"syncLevel\":\"line\",\"provider\":\"Test\",\"timed\":[{\"start\":12000,\"text\":\"Fixture\"}]}]}";
            Func<string,string,bool,LyricLookup> resolve=(catalog,lyrics,spotify)=>LyricProviders.Find(reported,CancellationToken.None,
                (url,token)=>url.Contains("itunes.apple")?catalog:url.Contains("&title=")?lyrics:null,null,null,spotify);
            var found=resolve(apple,gateway,true).Hit;
            Check(found!=null && found.SpotifyRelease!=null && Lyrics.Parse(found.Synced,"").Cues[0].At==12,"shortened Spotify timeline with catalog and independent lyric evidence");
            Check(resolve(apple,gateway,false).Hit==null,"unrelated player does not reinterpret timeline");
            Check(resolve(apple.Replace("130210","130630"),gateway,true).Hit==null,"fractional recording duration must corroborate");
            Check(resolve(apple.Replace("Song - Single","Other Release"),gateway,true).Hit==null,"album must corroborate");
            string middle=apple.Substring(apple.IndexOf('[')+1);
            string conflicting=apple.Replace("}]}","},"+middle.Replace("130210","118210"));
            Check(resolve(conflicting,gateway,true).Hit==null,"another edition at the reported length blocks the correction");
            string regional=apple.Replace("130210","130218").Replace("}]}","},"+middle);
            Check(resolve(regional,gateway,true).Hit!=null,"a second regional encode within 50 ms preserves the independently fingerprinted release");
            Check(resolve(apple,gateway.Replace("Artist, Guest","Artist, Someone"),true).Hit==null,"another guest cannot supply lyrics");
            Check(resolve(apple,gateway.Replace("\"artist\":\"Artist, Guest\",\"title\":\"Song\",",""),true).Hit==null,"echoed explicit query cannot identify a lyric row");
        }
    }
}
