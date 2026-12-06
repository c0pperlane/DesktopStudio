using System;
using System.Collections;
using System.Collections.Generic;
using System.Globalization;
using System.IO;
using System.Linq;
using System.Net;
using System.Text;
using System.Threading;
using System.Web.Script.Serialization;

namespace DesktopStudio.Media
{
    sealed class LyricHit
    {
        public string Artist = "", Title = "", Album = "", Source = "", Id = "", Synced = "", Plain = "";
        public double Duration;
        public bool Instrumental;
        public LyricHit SpotifyRelease;
        public LyricTrack Track { get { return new LyricTrack(Artist, Title, Album, Duration); } }
    }

    sealed class LyricLookup
    {
        public LyricHit Hit;
        public bool Unavailable, Ambiguous;
        // Answered: at least one service replied, so "no lyrics" is the honest result even if another failed.
        public bool Answered;
        public int Requests;
        // One line per attempted path: provider, query, outcome and HTTP requests spent.
        public readonly List<string> Trace = new List<string>();
    }

    // Coverage inventory. Independent sources are separate databases. Alternate queries and
    // storefront retries reach the same database again and are counted separately.
    static class LyricCoverage
    {
        internal static readonly string[] LocalSources = {
            "Imported file bound to the recording", "Legacy artist/title LRC import", "Sidecar folder (LRC, SRT, WebVTT)",
            "Verified result cache", "Legacy LRCLIB cache"
        };
        internal static readonly string[] OnlineSources = {
            "LRCLIB", "NetEase Cloud Music (direct)", "QQ Music (direct)", "Kugou (direct)", "LiriQo gateway", "AMLL TTML database via Apple catalog",
            "lyrics.ovh (plain text, last resort)", "OpenSubsonic server (optional)"
        };
        internal static readonly string[] GatewayUpstreams = {
            "NetEase", "Musixmatch", "Apple Music", "QQ Music", "YouTube Music", "and further LiriQo catalogs"
        };
        internal static readonly string[] AlternatePaths = {
            "LRCLIB exact get (album + duration)", "LRCLIB search with album", "LRCLIB search", "LRCLIB cleaned search",
            "LRCLIB cleaned exact get", "LRCLIB cleaned album search", "LRCLIB cleaned search (second pass)", "LRCLIB free-text search",
            "LRCLIB title-only search", "LiriQo fast", "LiriQo full", "LiriQo explicit metadata", "AMLL regional storefront",
            "AMLL US storefront", "Spotify release: LRCLIB exact get", "Spotify release: AMLL document", "Spotify release: LiriQo full",
            "LRCLIB release consensus (text only)", "LRCLIB studio text for a live or acoustic recording (text only)"
        };
    }

    // Which online lyric services may receive the playing track's artist, title, album and length.
    // The profile's "lyricProviders" array (forwarded by the runtime in demand.json) chooses them and an
    // explicit list is always kept, even an empty one. A profile without the key asks every service.
    static class LyricProviderChoice
    {
        internal static readonly string[] Ids = { "lrclib", "netease", "qqmusic", "kugou", "amll", "lyricsovh", "liriqo" };
        internal static readonly string[] Defaults = Ids;
        // The services that existed before "lyricProvidersKnown" was stored with the choice.
        internal static readonly string[] OriginalIds = { "lrclib", "netease", "kugou", "amll", "liriqo" };
        // Hosts each choice contacts; a request to a host of a service that is off is never sent.
        internal static string For(string host)
        {
            switch ((host ?? "").ToLowerInvariant())
            {
                case "lrclib.net": return "lrclib";
                case "music.163.com": return "netease";
                case "lyrics.kugou.com": return "kugou";
                case "c.y.qq.com": return "qqmusic";
                case "api.lyrics.ovh": return "lyricsovh";
                case "itunes.apple.com": case "raw.githubusercontent.com": return "amll";
                case "api.liriqo-alfarrizi.my.id": return "liriqo";
                default: return null;
            }
        }
        // A list from the profile: known ids only. Anything that is not a list means the defaults.
        // knownRaw is the profile's "lyricProvidersKnown": the services that existed when the list was saved
        // (missing: OriginalIds). A service added since then is switched on (one-time migration, applied on
        // read; Studio persists it with its next save of the list). One the user turned off later stays off.
        internal static HashSet<string> Parse(object raw, object knownRaw = null)
        {
            var list = raw as IEnumerable;
            if (list == null || raw is string) return new HashSet<string>(Defaults, StringComparer.Ordinal);
            var chosen = KnownIds(list);
            var knownList = knownRaw as IEnumerable;
            var known = knownList == null || knownRaw is string ? new HashSet<string>(OriginalIds, StringComparer.Ordinal) : KnownIds(knownList);
            foreach (var id in Ids.Where(id => !known.Contains(id))) chosen.Add(id);
            return chosen;
        }
        static HashSet<string> KnownIds(IEnumerable list)
        {
            var chosen = new HashSet<string>(StringComparer.Ordinal);
            foreach (var item in list)
            {
                string id = Convert.ToString(item, CultureInfo.InvariantCulture);
                if (Ids.Contains(id)) chosen.Add(id);
            }
            return chosen;
        }
        static HashSet<string> current = new HashSet<string>(Defaults, StringComparer.Ordinal);
        internal static HashSet<string> Current { get { lock (Ids) return new HashSet<string>(current, StringComparer.Ordinal); } }
        // Returns true when the choice changed.
        internal static bool Set(HashSet<string> chosen)
        {
            lock (Ids)
            {
                if (current.SetEquals(chosen)) return false;
                current = new HashSet<string>(chosen, StringComparer.Ordinal);
                return true;
            }
        }
    }

    static class LyricProviders
    {
        internal const int MaxBytes = 1024 * 1024;
        internal const int MaxRequests = 28;
        const string Lrc = "https://lrclib.net/api/";
        static readonly Dictionary<string,DateTime> Backoff = new Dictionary<string,DateTime>(StringComparer.OrdinalIgnoreCase);
        static LyricProviders()
        {
            // The standalone Framework compiler targets an older runtime profile by default.
            // That profile enables only SSL3/TLS1.0. Keep modern runtime settings when present.
            var policy = ServicePointManager.SecurityProtocol;
            if (policy != SecurityProtocolType.SystemDefault && (policy & SecurityProtocolType.Tls12) == 0)
                ServicePointManager.SecurityProtocol = SecurityProtocolType.Tls12;
        }
        internal static string E(string value) { return Uri.EscapeDataString(value ?? ""); }

        internal static IDictionary<string,object> Map(object data) { return data as IDictionary<string,object>; }
        internal static object Value(IDictionary<string,object> data, string name)
        {
            object value;
            return data != null && data.TryGetValue(name, out value) ? value : null;
        }
        internal static string Str(IDictionary<string,object> data, string name)
        {
            return Convert.ToString(Value(data, name), CultureInfo.InvariantCulture) ?? "";
        }
        internal static double Num(IDictionary<string,object> data, string name)
        {
            double value;
            return Double.TryParse(Str(data, name), NumberStyles.Float, CultureInfo.InvariantCulture, out value)
                && !Double.IsNaN(value) && !Double.IsInfinity(value) ? value : 0;
        }
        internal static IEnumerable<IDictionary<string,object>> Rows(object value)
        {
            var list = value as IList;
            return list == null ? Enumerable.Empty<IDictionary<string,object>>() : list.Cast<object>().Select(Map).Where(x => x != null);
        }
        internal static object Json(string body)
        {
            if (String.IsNullOrWhiteSpace(body)) return null;
            return new JavaScriptSerializer { MaxJsonLength = MaxBytes, RecursionLimit = 32 }.DeserializeObject(body);
        }

        internal static string Stamp(double milliseconds)
        {
            long ms = (long)Math.Round(milliseconds);
            return String.Format(CultureInfo.InvariantCulture, "[{0:00}:{1:00}.{2:000}]", ms / 60000, ms / 1000 % 60, ms % 1000);
        }
        static bool Timed(LyricHit hit)
        {
            return !String.IsNullOrWhiteSpace(hit.Synced) && Lyrics.Parse(hit.Synced, hit.Source).Cues.Any(x => !String.IsNullOrWhiteSpace(x.Line));
        }
        static LyricHit LrcRecord(IDictionary<string,object> d)
        {
            string synced = Str(d,"syncedLyrics");
            // Records with hasWordSync carry a YAML "lyricsfile" with per-word start times.
            if (Value(d,"hasWordSync") as bool? == true)
            {
                string words = LyricWordTiming.LrclibLyricsfile(Str(d,"lyricsfile"));
                if (LyricWordTiming.Level(words) == LyricTiming.Word) synced = words;
            }
            return new LyricHit {
                Artist = Str(d,"artistName"), Title = Str(d,"trackName"), Album = Str(d,"albumName"),
                Duration = Num(d,"duration"), Id = Str(d,"id"), Source = "LRCLIB",
                Synced = synced, Plain = Str(d,"plainLyrics"), Instrumental = Value(d,"instrumental") as bool? == true
            };
        }
        internal static LyricTiming Quality(LyricHit hit)
        {
            return hit == null || !Timed(hit) ? LyricTiming.None : LyricWordTiming.Level(hit.Synced);
        }

        // When the player's clock cannot identify the edit, use release-specific text if
        // independent album entries support the same duration. A shorter player timeline
        // does not authorize projecting the longer recording's timestamps onto it.
        static LyricHit ReleaseConsensus(LyricTrack track,List<LyricHit> candidates)
        {
            if(track.AlbumKey.Length==0 || track.InferredArtist)return null;
            var identities=candidates.Where(h=>h.Duration>0 && h.Track.ArtistKey==track.ArtistKey &&
                h.Track.TitleKey==track.TitleKey && h.Track.Features==track.Features && h.Track.AlbumVersion==track.AlbumVersion).ToArray();
            var releases=identities.Where(h=>h.Track.AlbumKey==track.AlbumKey &&
                (track.Duration<=0 || h.Duration>=track.Duration && h.Duration-track.Duration<=18)).ToArray();
            var ranked=releases.Select(h=>new{Hit=h,Votes=identities.Where(x=>Math.Abs(x.Duration-h.Duration)<=1.5)
                .Select(x=>x.Track.AlbumKey).Where(k=>k.Length>0).Distinct().Count()})
                .OrderByDescending(x=>x.Votes).ThenByDescending(x=>Timed(x.Hit)).ThenBy(x=>x.Hit.Id,StringComparer.Ordinal).ToArray();
            if(ranked.Length==0 || ranked[0].Votes<3 || ranked.Any(x=>Math.Abs(x.Hit.Duration-ranked[0].Hit.Duration)>4 && x.Votes*2>=ranked[0].Votes))return null;
            var hit=ranked[0].Hit;
            if(track.Duration<=0)return hit;
            string plain=hit.Plain;
            if(String.IsNullOrWhiteSpace(plain))plain=String.Join("\n",Lyrics.Parse(hit.Synced,hit.Source).Cues.Select(c=>c.Line));
            if(String.IsNullOrWhiteSpace(plain))return null;
            return new LyricHit{Title=hit.Title,Artist=hit.Artist,Album=hit.Album,Source=hit.Source,Id=hit.Id,Plain=plain};
        }

        static LyricHit ReadLrc(LyricTrack track, string body, LyricLookup result,LyricHit spotifyRelease=null,bool spotify=false)
        {
            var parsed = Json(body);
            var one = Map(parsed);
            var candidates = (one == null ? Rows(parsed) : new[] { one }).Select(LrcRecord)
                .Where(h=>spotifyRelease==null || LyricSpotifyRelease.Matches(track,spotifyRelease,h)).ToList();
            Func<LyricHit,LyricTrack> recording=h=>spotifyRelease==null?h.Track:LyricSpotifyRelease.Identity(h);
            if(spotifyRelease!=null)track=LyricSpotifyRelease.Identity(spotifyRelease);
            var best = LyricMatch.Best(track, candidates, recording);
            if (best == null)
            {
                result.Ambiguous |= candidates.Any(h => LyricMatch.Score(track,recording(h)) >= 0);
                return spotify?ReleaseConsensus(track,candidates):null;
            }
            // First establish which recording the provider returned. Only then prefer a better payload for that recording.
            var hit=candidates.Where(h => LyricMatch.Score(track,recording(h)) >= 0 && (h == best || LyricMatch.EquivalentRecording(recording(best),recording(h))))
                .OrderByDescending(h => (int)Quality(h)).ThenByDescending(h => !String.IsNullOrWhiteSpace(h.Plain))
                .ThenByDescending(h => h.Instrumental).ThenByDescending(h => LyricMatch.Score(track,recording(h))).First();
            hit.SpotifyRelease=spotifyRelease;
            return hit;
        }

        static string Pair(string title, string artist) { return "track_name=" + E(title) + "&artist_name=" + E(artist); }
        static IEnumerable<string> StandardQueries(LyricTrack t)
        {
            if (t.Artist.Length == 0)
            {
                yield return Lrc + "search?" + Pair(t.CleanTitle,t.CleanArtist);
                yield break;
            }
            string full = Pair(t.Title, t.Artist);
            if (t.Album.Length > 0 && t.Duration > 0)
                yield return Lrc + "get?" + full + "&album_name=" + E(t.Album) + "&duration=" + Math.Round(t.Duration).ToString(CultureInfo.InvariantCulture);
            if (t.Album.Length > 0) yield return Lrc + "search?" + full + "&album_name=" + E(t.Album);
            yield return Lrc + "search?" + full;
            if (t.Artist != t.CleanArtist || t.Title != t.CleanTitle)
                yield return Lrc + "search?" + Pair(t.CleanTitle,t.CleanArtist);
        }
        static IEnumerable<string> AlternateQueries(LyricTrack t)
        {
            string cleaned = Pair(t.CleanTitle, t.CleanArtist);
            if (t.CleanAlbum.Length > 0 && t.Duration > 0)
                yield return Lrc + "get?" + cleaned + "&album_name=" + E(t.CleanAlbum) + "&duration=" + Math.Round(t.Duration).ToString(CultureInfo.InvariantCulture);
            if (t.CleanAlbum.Length > 0) yield return Lrc + "search?" + cleaned + "&album_name=" + E(t.CleanAlbum);
            yield return Lrc + "search?" + cleaned;
            yield return Lrc + "search?q=" + E(t.CleanArtist + " " + t.CleanTitle);
            yield return Lrc + "search?track_name=" + E(t.CleanTitle);
        }

        public static LyricLookup Find(LyricTrack track, CancellationToken cancel,bool spotifyTimeline=false)
        {
            return Find(track, cancel, Download, Environment.GetEnvironmentVariable("DESKTOPSTUDIO_SUBSONIC_URL"),
                Environment.GetEnvironmentVariable("DESKTOPSTUDIO_SUBSONIC_API_KEY"),spotifyTimeline,race:true,providers:LyricProviderChoice.Current);
        }

        // providers: the online services that may be asked (null asks all of them, for fixtures). The
        // user's own OpenSubsonic server (DESKTOPSTUDIO_SUBSONIC_URL) is always allowed.
        internal static LyricLookup Find(LyricTrack track, CancellationToken cancel,
            Func<string,CancellationToken,string> fetch, string subsonicUrl, string subsonicKey,bool spotifyTimeline=false,bool race=false,ICollection<string> providers=null)
        {
            Func<string,bool> on = id => providers == null || providers.Contains(id);
            var result = new LyricLookup();
            cancel.ThrowIfCancellationRequested();
            if (track.CleanArtist.Length == 0 || track.CleanTitle.Length == 0 || track.Artist.Length > 512 || track.Title.Length > 512 || track.Album.Length > 512)
                return result;
            // Each provider sees the same song-change token, time limit and request budget. When racing,
            // `won` stops every other provider once the best available timing level is settled.
            using (var deadline = CancellationTokenSource.CreateLinkedTokenSource(cancel))
            using (var won = CancellationTokenSource.CreateLinkedTokenSource(deadline.Token))
            {
                deadline.CancelAfter(TimeSpan.FromSeconds(race ? 24 : 18));
                var gate = new object();
                var requested = new HashSet<string>(StringComparer.Ordinal);
                var failedHosts = new HashSet<string>(StringComparer.OrdinalIgnoreCase);
                int failures = 0;
                bool finished = false;
                // Fallback chain by timing quality: a word-timed result ends the lookup at once. A line-synced
                // result is kept while the other first-round services get a short grace period to offer word
                // timing; plain text never replaces a timed result.
                var best = LyricTiming.None;
                var firstTimed = System.Diagnostics.Stopwatch.StartNew();
                bool haveTimed = false;
                // Kugou and QQ Music transcripts are user-contributed and sometimes attach invented text to an
                // instrumental; an instrumental flag from a curated catalog (LRCLIB, NetEase) outranks them.
                LyricHit instrumentalVote = null;
                Action failed = () => { lock (gate) { result.Unavailable = true; failures++; } };
                Func<string,string> get = url => {
                    cancel.ThrowIfCancellationRequested();
                    var uri = new Uri(url);
                    // Never send track details to a service that is turned off, whichever path asked.
                    string service = LyricProviderChoice.For(uri.Host);
                    if (service != null && !on(service)) return null;
                    lock (gate)
                    {
                        if (finished) return null;
                        if (deadline.IsCancellationRequested || result.Requests >= MaxRequests) { result.Unavailable = true; failures++; return null; }
                        if (failedHosts.Contains(uri.Host) || !requested.Add(url)) return null;
                        if (fetch == (Func<string,CancellationToken,string>)Download && CoolingDown(uri.Host))
                        { result.Unavailable = true; failures++; return null; }
                        result.Requests++;
                    }
                    try { string body = fetch(url,won.Token); if (body != null) lock (gate) result.Answered = true; return body; }
                    catch (WebException ex)
                    {
                        cancel.ThrowIfCancellationRequested();
                        if (finished) return null;
                        failed();
                        // Move on to another service after a connection failure, quota response or timeout.
                        var response = ex.Response as HttpWebResponse;
                        bool slowFederatedLookup = response == null && uri.Host == "api.liriqo-alfarrizi.my.id" &&
                            (ex.Status == WebExceptionStatus.Timeout || ex.Status == WebExceptionStatus.RequestCanceled);
                        if (!slowFederatedLookup && (response == null || (int)response.StatusCode >= 500 || (int)response.StatusCode == 429 || (int)response.StatusCode == 403))
                            lock (gate) failedHosts.Add(uri.Host);
                        if (response != null) response.Close();
                        return null;
                    }
                    catch (OperationCanceledException) { cancel.ThrowIfCancellationRequested(); if (!finished) failed(); return null; }
                    catch (InvalidDataException) { failed(); return null; }
                    catch (IOException) { failed(); lock (gate) failedHosts.Add(uri.Host); return null; }
                };
                Func<Func<LyricHit>,string[],bool> attempt = (probe,outcome) => {
                    cancel.ThrowIfCancellationRequested();
                    if (deadline.IsCancellationRequested) { result.Unavailable = true; outcome[0] = "time limit reached"; return false; }
                    if (finished) { outcome[0] = "another service answered first"; return false; }
                    LyricHit hit;
                    try { hit = probe(); }
                    catch (ArgumentException) { result.Unavailable = true; outcome[0] = "unreadable response"; return false; }
                    catch (InvalidOperationException) { result.Unavailable = true; outcome[0] = "service error"; return false; }
                    catch (FormatException) { result.Unavailable = true; outcome[0] = "unreadable response"; return false; }
                    catch (System.Xml.XmlException) { result.Unavailable = true; outcome[0] = "unreadable response"; return false; }
                    cancel.ThrowIfCancellationRequested();
                    if (hit == null || (LyricMatch.Score(track,hit.Track) < 0 &&
                        !(spotifyTimeline && (LyricSpotifyRelease.Matches(track,hit.SpotifyRelease,hit) ||
                            LyricSpotifyRelease.Window(track,hit))))) return false;
                    lock (gate)
                    {
                        if (finished) { outcome[0] = "another service answered first"; return false; }
                        var level = Quality(hit);
                        if (level != LyricTiming.None)
                        {
                            string kind = level == LyricTiming.Word ? "word-timed" : "line-timed";
                            // At the same level a curated catalog replaces a user-contributed Kugou/QQ transcript.
                            if (level > best || (level == best && Curated(hit) && !Curated(result.Hit)))
                            {
                                result.Hit = hit; result.Ambiguous = false; best = level;
                                outcome[0] = kind + " lyrics from " + hit.Source;
                            }
                            else outcome[0] = kind + " lyrics from " + hit.Source + " (an earlier result is as good)";
                            if (!haveTimed) { haveTimed = true; firstTimed.Restart(); }
                            if (best == LyricTiming.Word && Curated(result.Hit)) { finished = race; if (race) won.Cancel(); }
                            return true;
                        }
                        hit.Synced = "";
                        if (hit.Instrumental && Curated(hit) && instrumentalVote == null) instrumentalVote = hit;
                        if (String.IsNullOrWhiteSpace(hit.Plain) && !hit.Instrumental) return false;
                        outcome[0] = hit.Instrumental ? "instrumental" : "text only from " + hit.Source;
                        if (best == LyricTiming.None && (result.Hit == null || LyricMatch.Score(track,hit.Track) > LyricMatch.Score(track,result.Hit.Track)))
                            result.Hit = hit;
                        return false;
                    }
                };
                Func<string,Func<LyricHit>,bool> tryFind = (path,probe) => {
                    int requests, failedBefore; bool ambiguous;
                    lock (gate) { requests = result.Requests; failedBefore = failures; ambiguous = result.Ambiguous; }
                    var outcome = new[] { "" };
                    try { return attempt(probe,outcome); }
                    finally {
                        lock (gate)
                        {
                            if (outcome[0].Length == 0)
                                outcome[0] = race ? (result.Requests == requests ? "skipped" : "no verified match")
                                    : failures > failedBefore ? "unavailable" : result.Ambiguous && !ambiguous ? "multiple recordings match"
                                    : result.Requests == requests ? "skipped" : "no verified match";
                            result.Trace.Add(path + ": " + outcome[0] + " (" + (result.Requests - requests) + " HTTP)");
                        }
                    }
                };
                if (subsonicUrl != null && tryFind("OpenSubsonic", () => LyricCatalog.Subsonic(track,get,subsonicUrl,subsonicKey))) return result;
                bool unresolvedQuery=false;
                var apple=new List<LyricHit>();
                Action<List<LyricHit>> observe=spotifyTimeline?(Action<List<LyricHit>>)(found=>{lock(apple)apple.AddRange(found);}):null;
                // The independent catalogues. Racing, they are asked together (at most six at a time); the first
                // word-timed result is used at once, a line-timed one after the upgrade grace period. Otherwise
                // (fixtures) they are asked in order with the same ranking.
                var first = new List<Func<bool>>();
                if (on("lrclib")) first.Add(() => { int standard = 0;
                        foreach (string url in StandardQueries(track))
                            if (tryFind("LRCLIB query " + (++standard), () => ReadLrc(track,get(url),result,spotify:spotifyTimeline))) return true;
                        return false; });
                if (on("netease")) first.Add(() => tryFind("NetEase", () => LyricOpenCatalogs.NetEase(track,get)));
                if (on("qqmusic")) first.Add(() => tryFind("QQ Music", () => LyricOpenCatalogs.QQMusic(track,get)));
                if (on("liriqo")) first.Add(() => tryFind("LiriQo fast", () => LiriQo.Find(track,get,unresolvedQuery:()=>unresolvedQuery=true)));
                if (on("amll")) first.Add(() => tryFind("AMLL", () => LyricCatalog.Amll(track,get,observe)));
                // Kugou transcripts sometimes drop accented letters, so it follows the curated sources.
                if (on("kugou")) first.Add(() => tryFind("Kugou", () => LyricOpenCatalogs.Kugou(track,get)));
                if (providers != null)
                    foreach (var id in LyricProviderChoice.Ids.Where(id => !on(id))) result.Trace.Add(id + ": turned off in Desktop Studio");
                if (race)
                {
                    using (var slots = new SemaphoreSlim(6))
                    {
                        var running = first.Select(provider => System.Threading.Tasks.Task.Run(() => {
                            slots.Wait(cancel);
                            try { return !finished && provider(); } finally { slots.Release(); }
                        })).ToArray();
                        var all = System.Threading.Tasks.Task.WhenAll(running);
                        try
                        {
                            // Once a line-synced result is in hand, wait at most UpgradeGrace for word timing.
                            while (!all.Wait(100))
                                lock (gate)
                                    if (haveTimed && !finished && firstTimed.Elapsed >= UpgradeGrace) { finished = true; won.Cancel(); }
                        }
                        catch (AggregateException) { cancel.ThrowIfCancellationRequested(); }
                        cancel.ThrowIfCancellationRequested();
                    }
                }
                else foreach (var provider in first) if (provider() && best == LyricTiming.Word && Curated(result.Hit)) break;
                lock (gate)
                {
                    if (best != LyricTiming.None && instrumentalVote != null && !Curated(result.Hit))
                    {
                        result.Trace.Add(instrumentalVote.Source + " lists an instrumental: " + result.Hit.Source + " transcript not used");
                        result.Hit = instrumentalVote; best = LyricTiming.None;
                    }
                    if (best != LyricTiming.None || instrumentalVote != null) return result;
                }
                var release=spotifyTimeline?LyricSpotifyRelease.Find(track,apple):null;
                int alternate = 0;
                if (on("lrclib")) foreach (string url in AlternateQueries(track))
                {
                    if (result.Requests >= MaxRequests-(release==null?1:3)) break;
                    if (tryFind("LRCLIB alternate " + (++alternate), () => ReadLrc(track,get(url),result,spotify:spotifyTimeline))) return result;
                }
                if(release!=null){
                    var canonical=LyricSpotifyRelease.Identity(release);
                    string url=Lrc+"get?"+Pair(release.Title,release.Artist)+"&album_name="+E(canonical.Album)
                        +"&duration="+Math.Round(release.Duration).ToString(CultureInfo.InvariantCulture);
                    if(on("lrclib") && tryFind("Spotify release: LRCLIB",()=>ReadLrc(track,get(url),result,release)))return result;
                    if(on("amll") && tryFind("Spotify release: AMLL",()=>{
                        var doc=new LyricHit{Artist=release.Artist,Title=release.Title,Album=release.Album,
                            Duration=release.Duration,Id=release.Id,Source="AMLL",SpotifyRelease=release};
                        return LyricCatalog.Document(canonical,doc,get);
                    }))return result;
                    if(on("liriqo") && tryFind("Spotify release: LiriQo full",()=>{
                        var hit=LiriQo.Find(canonical,get,true,true,h=>LyricSpotifyRelease.Matches(track,release,h));
                        if(hit!=null)hit.SpotifyRelease=release;
                        return hit;
                    }))return result;
                }else if (on("liriqo") && tryFind(unresolvedQuery ? "LiriQo explicit metadata" : "LiriQo full", () => {
                    if (!spotifyTimeline || track.Duration <= 0 || unresolvedQuery) return LiriQo.Find(track,get,true,explicitMetadata:unresolvedQuery);
                    // The catalog length may exceed Spotify's shortened window; identify the song without
                    // it, then require the lyrics to fit the window (or the length to match after all).
                    var hit = LiriQo.Find(new LyricTrack(track.Artist,track.Title,track.Album,0),get,true);
                    return hit != null && (LyricMatch.Score(track,hit.Track) >= 0 || LyricSpotifyRelease.Window(track,hit)) ? hit : null;
                })) return result;
                cancel.ThrowIfCancellationRequested();
                // Last resorts, text only: the studio transcript of a live or acoustic recording, then lyrics.ovh.
                var studio = track.StudioVersion;
                if (result.Hit == null && studio != null && on("lrclib") && tryFind("LRCLIB studio text", () => {
                    var hit = StudioText(studio, get(Lrc + "search?" + Pair(studio.CleanTitle, studio.CleanArtist)));
                    return hit == null ? null : new LyricHit { Artist = track.Artist, Title = track.Title, Album = track.Album,
                        Duration = track.Duration, Source = "LRCLIB · studio text", Id = hit.Id, Plain = hit.Plain };
                })) return result;
                if (result.Hit == null && !result.Ambiguous && on("lyricsovh"))
                    tryFind("lyrics.ovh", () => LyricOpenCatalogs.LyricsOvh(track,get));
                if(result.Hit!=null)result.Ambiguous=false;
                return result;
            }
        }

        static readonly TimeSpan UpgradeGrace = TimeSpan.FromSeconds(2.5);
        static bool Curated(LyricHit hit) { return hit != null && (hit.Source == "LRCLIB" || hit.Source == "NetEase" || hit.Source == "AMLL" || hit.Source == "OpenSubsonic"); }

        // Text of the studio recording, for a live or acoustic edition no service has timed. The
        // timing of another recording would be wrong, so only its plain text is used.
        static LyricHit StudioText(LyricTrack studio, string body)
        {
            var rows = Rows(Json(body)).Select(LrcRecord).Where(h => !h.Instrumental && h.Track.AlbumVersion.Length == 0 &&
                LyricMatch.Score(studio, new LyricTrack(h.Artist, h.Title, "", 0)) >= 0).ToList();
            var hit = rows.FirstOrDefault(h => !String.IsNullOrWhiteSpace(h.Plain));
            if (hit == null)
            {
                hit = rows.FirstOrDefault(Timed);
                if (hit == null) return null;
                hit.Plain = String.Join("\n", Lyrics.Parse(hit.Synced, hit.Source).Cues.Select(c => c.Line));
            }
            hit.Synced = "";
            return hit;
        }

        static bool CoolingDown(string host)
        {
            DateTime until;
            lock (Backoff) return Backoff.TryGetValue(host,out until) && until > DateTime.UtcNow;
        }
        static void SetBackoff(HttpWebResponse response)
        {
            if (response == null || ((int)response.StatusCode != 429 && (int)response.StatusCode != 503)) return;
            string retry = response.Headers["Retry-After"];
            int seconds; DateTime at;
            if (!Int32.TryParse(retry,NumberStyles.None,CultureInfo.InvariantCulture,out seconds))
                seconds = DateTime.TryParse(retry,CultureInfo.InvariantCulture,DateTimeStyles.AdjustToUniversal,out at)
                    ? (int)Math.Min(86400,(at.ToUniversalTime()-DateTime.UtcNow).TotalSeconds) : 60;
            lock (Backoff) Backoff[response.ResponseUri.Host] = DateTime.UtcNow.AddSeconds(Math.Max(1,Math.Min(86400,seconds)));
        }

        internal static string Download(string url, CancellationToken cancel)
        {
            var req = (HttpWebRequest)WebRequest.Create(url);
            req.Method = "GET";
            // A generic client name only; no cookies or anything about the user.
            req.UserAgent = "DesktopStudio-Lyrics";
            // QQ Music's lyric endpoint answers only requests that name its own site as the referrer.
            if (req.RequestUri.Host == "c.y.qq.com") req.Referer = "https://y.qq.com/";
            req.Accept = "application/json, application/xml, text/plain, */*";
            req.AutomaticDecompression = DecompressionMethods.GZip | DecompressionMethods.Deflate;
            req.AllowAutoRedirect = false;
            int requestLimit = 3500;
            if (req.RequestUri.Host == "api.liriqo-alfarrizi.my.id")
                requestLimit = req.RequestUri.Query.Contains("full=1") ? 12000 : 6000;
            else if (req.RequestUri.Host == "api.lyrics.ovh") requestLimit = 6000; // It scrapes upstream pages on demand.
            req.Timeout = req.ReadWriteTimeout = requestLimit;
            using (var limit = CancellationTokenSource.CreateLinkedTokenSource(cancel))
            {
                limit.CancelAfter(requestLimit);
                using (limit.Token.Register(req.Abort))
                {
                    HttpWebResponse response;
                    try { response = (HttpWebResponse)req.GetResponse(); }
                    catch (WebException ex)
                    {
                        var error = ex.Response as HttpWebResponse;
                        if (error != null && (error.StatusCode == HttpStatusCode.NotFound || error.StatusCode == HttpStatusCode.Gone))
                        { error.Close(); return null; }
                        SetBackoff(error);
                        throw;
                    }
                    using (response)
                    {
                        if ((int)response.StatusCode < 200 || (int)response.StatusCode > 299 || response.ContentLength > MaxBytes)
                            throw new InvalidDataException("Unusable lyrics response.");
                        using (var stream = response.GetResponseStream())
                        using (var buffer = new MemoryStream())
                        {
                            var chunk = new byte[8192]; int bytes;
                            while ((bytes = stream.Read(chunk,0,chunk.Length)) > 0)
                            {
                                if (buffer.Length + bytes > MaxBytes) throw new InvalidDataException("Lyrics response limit exceeded.");
                                buffer.Write(chunk,0,bytes);
                            }
                            return Encoding.UTF8.GetString(buffer.GetBuffer(),0,(int)buffer.Length).TrimStart('\uFEFF');
                        }
                    }
                }
            }
        }

        public static void SelfTest() { LyricProviderChecks.Run(); }
    }
}
