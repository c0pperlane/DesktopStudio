using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.IO;
using System.Linq;
using System.Text;
using System.Threading;

namespace DesktopStudio.Media
{
    // Offline checks of the timing-quality fallback chain and the newer providers. The fixtures use the
    // response shapes recorded from each live service (LRCLIB, NetEase lyric v1 with yrc, QQ Music
    // client_search_cp and fcg_query_lyric_new, Kugou search and KRC download, lyrics.ovh), with
    // invented lyric text, so the self-test is deterministic and never touches the network.
    static class LyricFallbackTests
    {
        static void Check(bool condition, string detail) { if (!condition) throw new InvalidOperationException("Lyric fallback check failed: " + detail); }

        const string LineRow = "{\"id\":8,\"artistName\":\"Test Artist\",\"trackName\":\"Test Song\",\"albumName\":\"Record\",\"duration\":150,\"instrumental\":false,\"hasWordSync\":false,\"plainLyrics\":\"fixture line\",\"syncedLyrics\":\"[00:11.25]fixture line\"}";
        const string PlainRow = "{\"id\":8,\"artistName\":\"Test Artist\",\"trackName\":\"Test Song\",\"albumName\":\"Record\",\"duration\":150,\"instrumental\":false,\"plainLyrics\":\"fixture line\\nsecond fixture line\",\"syncedLyrics\":null}";
        const string WordRow = "{\"id\":9,\"artistName\":\"Test Artist\",\"trackName\":\"Test Song\",\"albumName\":\"Record\",\"duration\":150,\"instrumental\":false,\"hasWordSync\":true," +
            "\"plainLyrics\":\"fixture line\",\"syncedLyrics\":\"[00:11.25]fixture line\",\"lyricsfile\":\"version: '1.0'\\nlines:\\n- text: fixture line\\n  start_ms: 11250\\n  words:\\n  - text: 'fixture '\\n    start_ms: 11250\\n  - text: line\\n    start_ms: 11900\\n\"}";
        const string NetEaseSearch = "{\"result\":{\"songs\":[{\"id\":55,\"name\":\"Test Song\",\"artists\":[{\"name\":\"Test Artist\"}],\"album\":{\"name\":\"Record\"},\"duration\":150200}]},\"code\":200}";
        const string NetEaseLyric = "{\"lrc\":{\"version\":3,\"lyric\":\"[00:00.00] 作词 : Somebody\\n[00:11.25]fixture word line\\n\"}," +
            "\"yrc\":{\"lyric\":\"{\\\"t\\\":0,\\\"c\\\":[{\\\"tx\\\":\\\"作词: \\\"}]}\\n[11250,1500](11250,500,0)fixture (11750,500,0)word (12250,500,0)line\\n\"},\"code\":200}";
        const string QQSearch = "{\"code\":0,\"data\":{\"song\":{\"curnum\":1,\"list\":[{\"mid\":\"001fixture\",\"name\":\"Test Song\",\"singer\":[{\"name\":\"Test Artist\"}],\"album\":{\"name\":\"Record\"},\"interval\":150}]}}}";
        const string QQLyric = "{\"retcode\":0,\"code\":0,\"lyric\":\"[ti:Test Song]\\n[ar:Test Artist]\\n[00:00.00]Test Song - Test Artist\\n[00:00.50]词：Somebody\\n[00:01.00]曲：Somebody\\n[00:11.25]It&apos;s a fixture\\n\"}";
        const string KugouSearch = "{\"status\":200,\"candidates\":[{\"id\":\"77\",\"accesskey\":\"ABC123\",\"song\":\"Test Song\",\"singer\":\"Test Artist\",\"duration\":150100}]}";
        static string KugouKrc { get {
            return "{\"status\":200,\"fmt\":\"krc\",\"content\":\"" + Convert.ToBase64String(LyricWordTiming.EncodeKrc(
                "[ti:Test Song]\n[0,500]<0,250,0>Test <250,250,0>Song - <500,100,0>Test Artist\n[11250,1500]<0,500,0>kugou <500,500,0>word <1000,500,0>line\n")) + "\"}";
        } }

        static string LibraryKeyForTest(string artist, string title, string album, double duration)
        {
            return Library.Key(Library.Key(artist, title), album + "|" + Math.Round(duration).ToString(System.Globalization.CultureInfo.InvariantCulture));
        }

        static LyricLookup Find(LyricTrack track, Func<string,CancellationToken,string> fetch, bool race = false, ICollection<string> providers = null)
        {
            return LyricProviders.Find(track, CancellationToken.None, fetch, null, null, false, race, providers);
        }

        public static void Run()
        {
            var track = new LyricTrack("Test Artist", "Test Song", "Record", 150);

            // Word timing anywhere in the first round beats line timing found earlier.
            var seen = new List<string>();
            var lookup = Find(track, (url, token) => {
                lock (seen) seen.Add(url);
                if (url.Contains("lrclib.net")) return url.Contains("/get?") ? LineRow : "[" + LineRow + "]";
                if (url.Contains("/search/get")) return NetEaseSearch;
                if (url.Contains("/song/lyric") && url.Contains("yv=1") && url.Contains("id=55")) return NetEaseLyric;
                return null;
            });
            Check(lookup.Hit != null && lookup.Hit.Source == "NetEase" && LyricProviders.Quality(lookup.Hit) == LyricTiming.Word &&
                  !lookup.Hit.Synced.Contains("作词"), "word-timed NetEase YRC is preferred over line-synced LRCLIB");
            var cue = Lyrics.Parse(lookup.Hit.Synced, "").Cues.Single();
            Check(cue.Line == "fixture word line" && cue.Marks.Count == 3, "YRC words become cue marks");
            Check(lookup.Trace.Any(t => t.StartsWith("LRCLIB query 1: line-timed")) && lookup.Trace.Any(t => t.StartsWith("NetEase: word-timed")), "trace names the timing level");
            Check(seen.Count == seen.Distinct().Count(), "no repeated requests");

            // LRCLIB's own word sync (lyricsfile) wins at once; no other service is needed.
            seen.Clear();
            lookup = Find(track, (url, token) => { lock (seen) seen.Add(url); return url.Contains("lrclib.net") ? WordRow : null; });
            Check(lookup.Hit != null && lookup.Hit.Source == "LRCLIB" && LyricProviders.Quality(lookup.Hit) == LyricTiming.Word && seen.Count == 1,
                "LRCLIB lyricsfile word timing ends the lookup");

            // Racing: line timing arrives first, a word-timed Kugou KRC arrives inside the grace period.
            var watch = Stopwatch.StartNew();
            lookup = Find(track, (url, token) => {
                if (url.Contains("lrclib.net")) return url.Contains("/get?") ? LineRow : "[" + LineRow + "]";
                if (url.Contains("lyrics.kugou.com/search")) { token.WaitHandle.WaitOne(400); return KugouSearch; }
                if (url.Contains("lyrics.kugou.com/download") && url.Contains("fmt=krc") && url.Contains("accesskey=ABC123")) return KugouKrc;
                return null;
            }, race: true);
            Check(lookup.Hit != null && lookup.Hit.Source == "Kugou" && LyricProviders.Quality(lookup.Hit) == LyricTiming.Word &&
                  Lyrics.Parse(lookup.Hit.Synced, "").Cues.Single().Line == "kugou word line", "racing upgrades line timing to KRC word timing");

            // Racing: at the same level LRCLIB's curated word timing replaces an earlier Kugou KRC.
            lookup = Find(track, (url, token) => {
                if (url.Contains("lrclib.net")) { token.WaitHandle.WaitOne(300); return WordRow; }
                if (url.Contains("lyrics.kugou.com/search")) return KugouSearch;
                if (url.Contains("lyrics.kugou.com/download") && url.Contains("fmt=krc")) return KugouKrc;
                return null;
            }, race: true);
            Check(lookup.Hit != null && lookup.Hit.Source == "LRCLIB" && LyricProviders.Quality(lookup.Hit) == LyricTiming.Word, "curated word timing preferred at equal level");

            // Racing: with no word timing anywhere, the line-synced result is used once the grace period ends.
            watch.Restart();
            lookup = Find(track, (url, token) => {
                if (url.Contains("lrclib.net")) return url.Contains("/get?") ? LineRow : "[" + LineRow + "]";
                token.WaitHandle.WaitOne(TimeSpan.FromSeconds(10));
                token.ThrowIfCancellationRequested();
                return null;
            }, race: true);
            Check(lookup.Hit != null && lookup.Hit.Source == "LRCLIB" && LyricProviders.Quality(lookup.Hit) == LyricTiming.Line &&
                  watch.Elapsed.TotalSeconds < 6, "slow services do not hold up line-synced lyrics beyond the grace period");

            // Line timing from QQ Music beats LRCLIB's plain text. Entities, credits and the banner are removed.
            lookup = Find(track, (url, token) => {
                if (url.Contains("lrclib.net")) return url.Contains("/get?") ? PlainRow : "[" + PlainRow + "]";
                if (url.Contains("client_search_cp")) return QQSearch;
                if (url.Contains("fcg_query_lyric_new") && url.Contains("songmid=001fixture")) return QQLyric;
                return null;
            });
            Check(lookup.Hit != null && lookup.Hit.Source == "QQ Music" && LyricProviders.Quality(lookup.Hit) == LyricTiming.Line &&
                  Lyrics.Parse(lookup.Hit.Synced, "").Cues.Single().Line == "It's a fixture", "QQ Music line timing over plain text");
            Check(Find(new LyricTrack("Other Artist", "Test Song", "", 150), (url, token) =>
                url.Contains("client_search_cp") ? QQSearch : url.Contains("fcg_query_lyric_new") ? QQLyric : null, providers: new[] { "qqmusic" }).Hit == null,
                "QQ Music rejects another artist");

            // Only plain text exists: it is kept (shown untimed) and lyrics.ovh is not asked.
            seen.Clear();
            lookup = Find(track, (url, token) => { lock (seen) seen.Add(url); return url.Contains("lrclib.net") ? (url.Contains("/get?") ? PlainRow : "[" + PlainRow + "]") : null; });
            Check(lookup.Hit != null && lookup.Hit.Synced == "" && lookup.Hit.Plain.StartsWith("fixture line") && !seen.Any(u => u.Contains("lyrics.ovh")),
                "plain text is the last timing level");

            // Nothing anywhere but lyrics.ovh: its untimed text, without the French banner line.
            seen.Clear();
            lookup = Find(track, (url, token) => {
                lock (seen) seen.Add(url);
                return url.StartsWith("https://api.lyrics.ovh/v1/Test%20Artist/Test%20Song") ? "{\"lyrics\":\"Paroles de la chanson Test Song par Test Artist\\r\\nfirst words of the fixture\\nsecond words\"}" : null;
            });
            Check(lookup.Hit != null && lookup.Hit.Source == "lyrics.ovh" && lookup.Hit.Plain == "first words of the fixture\nsecond words" &&
                  seen.Last().Contains("lyrics.ovh"), "lyrics.ovh is the last resort");
            Check(Find(track, (url, token) => url.Contains("lyrics.ovh") ? "{\"lyrics\":\"Paroles de la chanson x par y\\r\\nfirst words\"}" : null, providers: new[] { "lrclib" }).Hit == null,
                "lyrics.ovh is not asked when turned off");

            // Instrumental: LRCLIB's flag is an answer; lyrics.ovh is not asked.
            seen.Clear();
            string instrumental = "{\"id\":3,\"artistName\":\"Test Artist\",\"trackName\":\"Test Song\",\"albumName\":\"Record\",\"duration\":150,\"instrumental\":true,\"plainLyrics\":null,\"syncedLyrics\":null}";
            lookup = Find(track, (url, token) => { lock (seen) seen.Add(url); return url.Contains("lrclib.net") ? (url.Contains("/get?") ? instrumental : "[" + instrumental + "]") : null; });
            Check(lookup.Hit != null && lookup.Hit.Instrumental && !seen.Any(u => u.Contains("lyrics.ovh")), "instrumental recording");

            // A curated instrumental flag outranks invented Kugou text; a QQ placeholder line means instrumental.
            lookup = Find(track, (url, token) => {
                if (url.Contains("lrclib.net")) return url.Contains("/get?") ? instrumental : "[" + instrumental + "]";
                if (url.Contains("lyrics.kugou.com/search")) return KugouSearch;
                if (url.Contains("lyrics.kugou.com/download") && url.Contains("fmt=krc")) return KugouKrc;
                return null;
            }, race: true);
            Check(lookup.Hit != null && lookup.Hit.Instrumental && lookup.Hit.Source == "LRCLIB" && lookup.Trace.Any(l => l.Contains("transcript not used")),
                "curated instrumental flag outranks a user-contributed transcript");
            lookup = Find(track, (url, token) => url.Contains("client_search_cp") ? QQSearch : url.Contains("fcg_query_lyric_new")
                ? "{\"retcode\":0,\"lyric\":\"[00:00.00]此歌曲为没有填词的纯音乐，请您欣赏\\n\"}" : null, providers: new[] { "qqmusic" });
            Check(lookup.Hit != null && lookup.Hit.Instrumental && lookup.Hit.Synced == "", "QQ Music instrumental placeholder");

            // A live edition nobody has timed shows the studio recording's text, untimed.
            var live = new LyricTrack("Test Artist", "Test Song - Live", "Live at the Fixture Hall", 171);
            lookup = Find(live, (url, token) => {
                if (!url.Contains("lrclib.net")) return null;
                if (url.Contains("search?track_name=Test%20Song&artist_name=Test%20Artist")) return "[" + LineRow + "]";
                return url.Contains("/get?") ? null : "[]";
            });
            Check(lookup.Hit != null && lookup.Hit.Source == "LRCLIB · studio text" && lookup.Hit.Synced == "" && lookup.Hit.Plain == "fixture line" &&
                  LyricMatch.Score(live, lookup.Hit.Track) >= 0, "studio text for an untimed live edition");

            // Library: plain-only results are shown untimed and cached; word timing reaches the published state.
            string directory = Path.Combine(Path.GetTempPath(), "DesktopStudio-fallback-test-" + Guid.NewGuid().ToString("N"));
            try
            {
                var shown = Library.Load("Test Artist", "Test Song", "Record", 150, false, CancellationToken.None, directory);
                Check(shown.Status == "offline", "offline without cache");
                // A cached line-synced entry is upgraded once to word timing, then served from the cache.
                Directory.CreateDirectory(directory);
                var line = new LyricHit { Artist = "Test Artist", Title = "Test Song", Album = "Record", Duration = 150, Source = "LRCLIB", Synced = "[00:11.25]fixture line" };
                // Seed the verified cache entry directly, as an earlier online lookup would have written it.
                string stem = Path.Combine(directory, LibraryKeyForTest("Test Artist", "Test Song", "Record", 150));
                Library.Write(stem + ".verified.json", new System.Web.Script.Serialization.JavaScriptSerializer().Serialize(new {
                    line.Artist, line.Title, line.Album, line.Duration, line.Source, Id = "8", line.Synced, Plain = "", Instrumental = false }));
                var shownCache = Library.Load("Test Artist", "Test Song", "Record", 150, true, CancellationToken.None, directory);
                Check(shownCache.Source == "LRCLIB (cache)" && shownCache.Cues.Count == 1 && Library.WordCheckDue(shownCache, "Test Artist", "Test Song", "Record", 150, directory),
                    "a cached line-synced entry is due for one word-timing check");
                var outage = Library.UpgradeWords("Test Artist", "Test Song", "Record", 150, CancellationToken.None, directory, false,
                    (w, c) => new LyricLookup { Unavailable = true });
                Check(outage == null && Library.WordCheckDue(shownCache, "Test Artist", "Test Song", "Record", 150, directory), "an unanswered check is tried again next time");
                var worded = new LyricHit { Artist = "Test Artist", Title = "Test Song", Album = "Record", Duration = 150, Source = "NetEase",
                    Synced = "[00:11.250]<00:11.250>fixture <00:11.900>line" };
                var upgraded = Library.UpgradeWords("Test Artist", "Test Song", "Record", 150, CancellationToken.None, directory, false,
                    (w, c) => new LyricLookup { Hit = worded, Answered = true });
                Check(upgraded != null && upgraded.Cues[0].Marks != null && !Library.WordCheckDue(shownCache, "Test Artist", "Test Song", "Record", 150, directory),
                    "word timing replaces cached line timing once");
                var replay = Library.Load("Test Artist", "Test Song", "Record", 150, false, CancellationToken.None, directory);
                Check(replay.Source == "NetEase (cache)" && replay.Cues[0].Marks != null, "the upgraded entry is served from the cache");

                var state = new Dictionary<string,object>();
                var words = Lyrics.Parse(LyricWordTiming.LrclibLyricsfile("lines:\n- text: fixture line\n  start_ms: 11250\n  words:\n  - text: 'fixture '\n    start_ms: 11250\n  - text: line\n    start_ms: 11900\n"), "LRCLIB");
                SessionFeed.FillLyrics(state, words, "", true, true, true, 11.5, true);
                Check((string)state["lyricTiming"] == "word" && (string)state["lyricStatus"] == "Word-synced lyrics" && ((double[])state["cueMarks"]).Length == 4,
                    "word timing is published as cue marks");
                var lines = Lyrics.Parse("[00:11.25]fixture line\n[00:13.00]next", "LRCLIB");
                state.Clear();
                SessionFeed.FillLyrics(state, lines, "", true, true, true, 11.5, true);
                // No cue marks: the runtime fills the whole line at a singing pace (runtime main.cpp lyricSungCharacters).
                Check((string)state["lyricTiming"] == "line" && ((double[])state["cueMarks"]).Length == 0 && (string)state["current"] == "fixture line",
                    "line timing publishes no word marks");
                state.Clear();
                SessionFeed.FillLyrics(state, new Lyrics { Plain = "fixture line", Source = "lyrics.ovh" }, "fixture line", true, true, false, 0, true);
                Check((string)state["lyricMode"] == "plain" && (string)state["lyricTiming"] == "none" && (string)state["plainLyrics"] == "fixture line",
                    "plain text is shown, not 'no lyrics'");
            }
            finally { try { if (Directory.Exists(directory)) Directory.Delete(directory, true); } catch (IOException) { } }
        }
    }
}
