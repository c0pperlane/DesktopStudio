using System;
using System.Collections.Concurrent;
using System.Collections.Generic;
using System.Globalization;
using System.IO;
using System.Linq;
using System.Net;
using System.Threading;

namespace DesktopStudio.Media
{
    // Media.exe --survey <tracks.tsv> [--delay=ms] [--chain-only]
    // Live coverage check: for each "artist<TAB>title<TAB>album<TAB>seconds<TAB>expect" row (expect is
    // "lyrics" or "instrumental"), asks every provider on its own, then the whole fallback chain, and
    // prints the timing level each one found. Responses are memoised for the run, so the chain reuses
    // what the single-provider passes fetched, and a pause separates lookups so no service is hammered.
    // Only artist, title, album and duration are sent, as in the widget.
    static class LyricSurvey
    {
        sealed class Row { public string Artist, Title, Album, Expect; public double Seconds; }

        static string Level(LyricLookup found)
        {
            var hit = found.Hit;
            if (hit == null) return found.Ambiguous ? "ambiguous" : found.Unavailable && !found.Answered ? "unavailable" : "none";
            if (hit.Instrumental && String.IsNullOrWhiteSpace(hit.Synced) && String.IsNullOrWhiteSpace(hit.Plain)) return "instrumental";
            switch (LyricProviders.Quality(hit))
            {
                case LyricTiming.Word: return "word";
                case LyricTiming.Line: return "line";
                default: return String.IsNullOrWhiteSpace(hit.Plain) ? "none" : "plain";
            }
        }
        static bool Lyrical(string level) { return level == "word" || level == "line" || level == "plain"; }

        public static void Run(string list, int delay, bool chainOnly = false)
        {
            var rows = File.ReadAllLines(list).Select(l => l.Split('\t')).Where(p => p.Length >= 5 && !p[0].StartsWith("#"))
                .Select(p => new Row { Artist = p[0], Title = p[1], Album = p[2], Seconds = Double.Parse(p[3], CultureInfo.InvariantCulture), Expect = p[4].Trim() }).ToList();
            var ids = LyricProviderChoice.Ids;
            var memo = new ConcurrentDictionary<string,string>(StringComparer.Ordinal);
            int network = 0;
            Func<string,CancellationToken,string> fetch = (url, token) => {
                string body;
                if (memo.TryGetValue(url, out body)) return body;
                Interlocked.Increment(ref network);
                body = LyricProviders.Download(url, token); // throws on outages; those are not memoised
                memo[url] = body;
                return body;
            };
            var hits = ids.ToDictionary(id => id, id => 0);
            int chainHits = 0, lyricTracks = 0, instrumentalTracks = 0, instrumentalCorrect = 0;
            var chainLevels = new Dictionary<string,int>();
            Console.WriteLine("track\t" + String.Join("\t", ids) + "\tchain\tchain source");
            foreach (var row in rows)
            {
                var track = new LyricTrack(row.Artist, row.Title, row.Album, row.Seconds);
                var cells = new List<string>();
                foreach (var id in chainOnly ? new string[0] : ids)
                {
                    string level;
                    try { level = Level(LyricProviders.Find(track, CancellationToken.None, fetch, null, null, false, true, new[] { id })); }
                    catch (Exception ex) { level = "error:" + ex.GetType().Name; }
                    cells.Add(level);
                    if (row.Expect == "lyrics" && Lyrical(level)) hits[id]++;
                    Thread.Sleep(delay);
                }
                LyricLookup chain = null; string chainLevel;
                try { chain = LyricProviders.Find(track, CancellationToken.None, fetch, null, null, false, true, ids); chainLevel = Level(chain); }
                catch (Exception ex) { chainLevel = "error:" + ex.GetType().Name; }
                if (row.Expect == "lyrics") { lyricTracks++; if (Lyrical(chainLevel)) chainHits++; }
                else { instrumentalTracks++; if (!Lyrical(chainLevel)) instrumentalCorrect++; }
                int count; chainLevels.TryGetValue(chainLevel, out count); chainLevels[chainLevel] = count + 1;
                Console.WriteLine(row.Artist + " - " + row.Title + " [" + row.Expect + "]\t" + String.Join("\t", cells) + "\t" + chainLevel + "\t" +
                    (chain != null && chain.Hit != null ? chain.Hit.Source : ""));
                Thread.Sleep(delay);
            }
            Console.WriteLine();
            Console.WriteLine("Hit rate on " + lyricTracks + " tracks with lyrics (word, line or plain counts as a hit):");
            foreach (var id in ids) Console.WriteLine("  " + id.PadRight(10) + hits[id] + "/" + lyricTracks);
            Console.WriteLine("  " + "chain".PadRight(10) + chainHits + "/" + lyricTracks);
            Console.WriteLine("Instrumentals correctly without lyrics: " + instrumentalCorrect + "/" + instrumentalTracks);
            Console.WriteLine("Chain timing levels: " + String.Join(", ", chainLevels.OrderBy(k => k.Key).Select(k => k.Key + "=" + k.Value)));
            Console.WriteLine("HTTP requests sent: " + network);
        }
    }
}
