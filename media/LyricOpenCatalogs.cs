using System;
using System.Collections.Generic;
using System.Globalization;
using System.Linq;
using System.Text;
using System.Text.RegularExpressions;

namespace DesktopStudio.Media
{
    // Direct catalog lookups. They keep timed lyrics available when the federated gateway is
    // down, and each result passes the same recording check as every other provider.
    static class LyricOpenCatalogs
    {
        static readonly Regex Stamp = new Regex(@"^(\s*\[[0-9]{1,4}:[0-5][0-9](?:[.:][0-9]{1,3})?\])+", RegexOptions.Compiled);
        static readonly Regex Credit = new Regex(
            @"^\s*(?:作词|作詞|作曲|词|詞|曲|编曲|編曲|制作人|製作人|监制|監製|混音|母带|和声|录音|錄音|出品|发行|發行|OP|SP|" +
            @"lyricist|lyrics by|written by|composer|composed by|producer|produced by|arranger|arranged by|mixed by|mastered by)\s*[:：]",
            RegexOptions.IgnoreCase | RegexOptions.CultureInvariant | RegexOptions.Compiled);
        static readonly Regex WordStamp = new Regex(@"<[0-9]{1,4}:[0-5][0-9](?:[.:][0-9]{1,3})?>", RegexOptions.Compiled);
        static readonly char[] ArtistSeparators = { '、', '/', ',' };

        static string S(IDictionary<string,object> d, string k) { return LyricProviders.Str(d,k); }

        // Catalogs list every participant. A player usually reports the lead artist or the same list.
        static IEnumerable<LyricHit> Editions(LyricHit row, IList<string> artists)
        {
            var names = artists.Select(a => a.Trim()).Where(a => a.Length > 0).Distinct().ToList();
            if (names.Count == 0) yield break;
            var forms = new List<string> { String.Join(", ", names) };
            if (names.Count > 1) { forms.Add(String.Join(" & ", names)); forms.Add(names[0]); }
            foreach (string artist in forms)
                yield return new LyricHit { Artist = artist, Title = row.Title, Album = row.Album, Duration = row.Duration, Id = row.Id, Source = row.Source };
        }

        // Remove credit rows, serialized metadata rows and a leading "Title - Artist" banner.
        internal static string CleanTimed(string lrc, LyricTrack wanted)
        {
            if (String.IsNullOrWhiteSpace(lrc)) return "";
            var output = new StringBuilder();
            int timedRows = 0;
            foreach (string raw in lrc.Replace("\r","").Split('\n'))
            {
                var stamp = Stamp.Match(raw);
                if (!stamp.Success) continue;
                string text = raw.Substring(stamp.Length).Trim();
                // Enhanced LRC word stamps are kept, but credits and banners are recognised without them.
                string bare = WordStamp.Replace(text, "").Trim();
                if (bare.StartsWith("{") && bare.EndsWith("}")) continue;
                if (Credit.IsMatch(bare)) continue;
                if (timedRows < 2 && Banner(bare, wanted)) continue;
                output.Append(stamp.Value.Trim()).AppendLine(bare.Length == 0 ? "" : text);
                if (bare.Length > 0) timedRows++;
            }
            return timedRows > 0 ? output.ToString() : "";
        }

        static bool Banner(string text, LyricTrack wanted)
        {
            int dash = text.IndexOf(" - ", StringComparison.Ordinal);
            if (dash <= 0) return false;
            string a = LyricTrack.Key(text.Substring(0, dash)), b = LyricTrack.Key(text.Substring(dash + 3));
            Func<string,string,bool> starts = (value, key) => key.Length > 0 && value.StartsWith(key, StringComparison.Ordinal);
            return (starts(a, wanted.TitleKey) && starts(b, wanted.ArtistKey)) || (starts(a, wanted.ArtistKey) && starts(b, wanted.TitleKey));
        }

        // "此歌曲为没有填词的纯音乐，请您欣赏" (an instrumental, please enjoy) stands in for lyrics on Chinese catalogs.
        internal static bool Placeholder(string lrc)
        {
            var lines = Lyrics.Parse(lrc, "").Cues.Where(c => !String.IsNullOrWhiteSpace(c.Line)).ToList();
            return lines.Count > 0 && lines.Count <= 3 && lines.Any(c => c.Line.Contains("纯音乐") || c.Line.Contains("純音樂"));
        }

        static LyricHit Choose(LyricTrack track, List<LyricHit> rows)
        {
            var best = LyricMatch.Best(track, rows, h => h.Track);
            return best;
        }

        public static LyricHit NetEase(LyricTrack track, Func<string,string> get)
        {
            var body = LyricProviders.Map(LyricProviders.Json(get("https://music.163.com/api/search/get?type=1&limit=12&s="
                + LyricProviders.E(track.CleanArtist + " " + track.CleanTitle))));
            var listing = LyricProviders.Map(LyricProviders.Value(body, "result"));
            var rows = new List<LyricHit>();
            foreach (var song in LyricProviders.Rows(LyricProviders.Value(listing, "songs")))
            {
                var row = new LyricHit {
                    Title = S(song, "name"), Album = S(LyricProviders.Map(LyricProviders.Value(song, "album")), "name"),
                    Duration = LyricProviders.Num(song, "duration") / 1000, Id = S(song, "id"), Source = "NetEase"
                };
                long id;
                if (row.Title.Length == 0 || !Int64.TryParse(row.Id, NumberStyles.None, CultureInfo.InvariantCulture, out id) || id < 1) continue;
                rows.AddRange(Editions(row, LyricProviders.Rows(LyricProviders.Value(song, "artists")).Select(a => S(a, "name")).ToList()));
            }
            var best = Choose(track, rows);
            if (best == null) return null;
            // yv=1 adds the word-timed YRC transcript when NetEase has one; lrc stays the line-timed fallback.
            var lyric = LyricProviders.Map(LyricProviders.Json(get("https://music.163.com/api/song/lyric?lv=1&yv=1&kv=0&tv=0&id=" + best.Id)));
            if (lyric == null) return null;
            if (LyricProviders.Value(lyric, "pureMusic") as bool? == true) { best.Instrumental = true; return best; }
            string text = S(LyricProviders.Map(LyricProviders.Value(lyric, "lrc")), "lyric");
            string words = CleanTimed(LyricWordTiming.NetEaseYrc(S(LyricProviders.Map(LyricProviders.Value(lyric, "yrc")), "lyric")), track);
            best.Synced = LyricWordTiming.Level(words) == LyricTiming.Word ? words : CleanTimed(text, track);
            if (Placeholder(best.Synced)) { best.Synced = ""; best.Instrumental = true; return best; }
            if (best.Synced.Length == 0) best.Plain = LiriQo.PlainText(text.Replace("\r", ""));
            return best.Synced.Length > 0 || best.Plain.Length > 0 ? best : null;
        }

        public static LyricHit Kugou(LyricTrack track, Func<string,string> get)
        {
            string query = "https://lyrics.kugou.com/search?ver=1&man=yes&client=pc&keyword=" + LyricProviders.E(track.CleanArtist + " - " + track.CleanTitle);
            if (track.Duration > 0) query += "&duration=" + Math.Round(track.Duration * 1000).ToString(CultureInfo.InvariantCulture);
            var body = LyricProviders.Map(LyricProviders.Json(get(query)));
            var rows = new List<LyricHit>();
            var keys = new Dictionary<string,string>(StringComparer.Ordinal);
            foreach (var entry in LyricProviders.Rows(LyricProviders.Value(body, "candidates")))
            {
                string id = S(entry, "id"), key = S(entry, "accesskey");
                long n;
                if (!Int64.TryParse(id, NumberStyles.None, CultureInfo.InvariantCulture, out n) || n < 1 ||
                    key.Length == 0 || key.Length > 128 || !key.All(Char.IsLetterOrDigit)) continue;
                keys[id] = key;
                var row = new LyricHit { Title = S(entry, "song"), Duration = LyricProviders.Num(entry, "duration") / 1000, Id = id, Source = "Kugou" };
                if (row.Title.Length == 0) continue;
                rows.AddRange(Editions(row, S(entry, "singer").Split(ArtistSeparators)));
            }
            var best = Choose(track, rows);
            if (best == null) return null;
            // KRC carries word timing. Should it fail to decode, ask once more for the line-timed LRC.
            string root = "https://lyrics.kugou.com/download?ver=1&client=pc&charset=utf8&id=" + best.Id + "&accesskey=" + keys[best.Id];
            byte[] krc = Content(get(root + "&fmt=krc"));
            string words = CleanTimed(LyricWordTiming.KrcToLrc(LyricWordTiming.DecodeKrc(krc)), track);
            if (Placeholder(words)) { best.Instrumental = true; return best; }
            if (LyricWordTiming.Level(words) == LyricTiming.Word) { best.Synced = words; return best; }
            byte[] lrc = Content(get(root + "&fmt=lrc"));
            if (lrc == null) return null;
            best.Synced = CleanTimed(Encoding.UTF8.GetString(lrc), track);
            if (Placeholder(best.Synced)) { best.Synced = ""; best.Instrumental = true; return best; }
            return best.Synced.Length > 0 ? best : null;
        }
        static byte[] Content(string body)
        {
            string content = S(LyricProviders.Map(LyricProviders.Json(body)), "content");
            if (content.Length == 0) return null;
            try { return Convert.FromBase64String(content); }
            catch (FormatException) { return null; }
        }

        // QQ Music: public search, then the LRC by song mid. The lyric endpoint answers only with the
        // site's own Referer (set in LyricProviders.Download); nothing about the user is sent.
        public static LyricHit QQMusic(LyricTrack track, Func<string,string> get)
        {
            var body = LyricProviders.Map(LyricProviders.Json(get("https://c.y.qq.com/soso/fcgi-bin/client_search_cp?format=json&new_json=1&cr=1&p=1&n=10&w="
                + LyricProviders.E(track.CleanArtist + " " + track.CleanTitle))));
            var song = LyricProviders.Map(LyricProviders.Value(LyricProviders.Map(LyricProviders.Value(body, "data")), "song"));
            var rows = new List<LyricHit>();
            foreach (var entry in LyricProviders.Rows(LyricProviders.Value(song, "list")))
            {
                string mid = S(entry, "mid");
                if (mid.Length == 0 || mid.Length > 32 || !mid.All(Char.IsLetterOrDigit)) continue;
                var row = new LyricHit {
                    Title = S(entry, "name"), Album = S(LyricProviders.Map(LyricProviders.Value(entry, "album")), "name"),
                    Duration = LyricProviders.Num(entry, "interval"), Id = mid, Source = "QQ Music"
                };
                if (row.Title.Length == 0) continue;
                rows.AddRange(Editions(row, LyricProviders.Rows(LyricProviders.Value(entry, "singer")).Select(a => S(a, "name")).ToList()));
            }
            var best = Choose(track, rows);
            if (best == null) return null;
            var lyric = LyricProviders.Map(LyricProviders.Json(get("https://c.y.qq.com/lyric/fcgi-bin/fcg_query_lyric_new.fcg?format=json&nobase64=1&songmid=" + best.Id)));
            string text = System.Net.WebUtility.HtmlDecode(S(lyric, "lyric"));
            if (text.Length == 0) return null;
            best.Synced = CleanTimed(text, track);
            if (Placeholder(best.Synced)) { best.Synced = ""; best.Instrumental = true; return best; }
            if (best.Synced.Length == 0) best.Plain = LiriQo.PlainText(text.Replace("\r", ""));
            if (best.Synced.Length == 0 && best.Plain.Contains("纯音乐")) { best.Plain = ""; best.Instrumental = true; return best; }
            return best.Synced.Length > 0 || best.Plain.Length > 0 ? best : null;
        }

        // lyrics.ovh: plain text by artist and title only, the last resort. It returns no album or
        // duration, so the hit carries the player's own identity and is shown untimed.
        public static LyricHit LyricsOvh(LyricTrack track, Func<string,string> get)
        {
            var body = LyricProviders.Map(LyricProviders.Json(get("https://api.lyrics.ovh/v1/" + LyricProviders.E(track.CleanArtist) + "/" + LyricProviders.E(track.CleanTitle))));
            string text = S(body, "lyrics").Replace("\r", "");
            // Some answers begin with a French banner line ("Paroles de la chanson … par …").
            if (text.StartsWith("Paroles de la chanson", StringComparison.OrdinalIgnoreCase))
            {
                int end = text.IndexOf('\n');
                text = end < 0 ? "" : text.Substring(end + 1);
            }
            text = Regex.Replace(text, @"\n{3,}", "\n\n").Trim();
            if (text.Length < 20) return null;
            return new LyricHit { Artist = track.Artist, Title = track.Title, Album = track.Album, Source = "lyrics.ovh", Plain = text };
        }

        internal static void SelfTest()
        {
            var track = new LyricTrack("ThxSoMch", "Hate.", "Sleez", 135);
            Func<string,string> netease = url =>
                url.Contains("/search/get") ? "{\"result\":{\"songs\":[{\"id\":2048099090,\"name\":\"Hate.\",\"artists\":[{\"name\":\"ThxSoMch\"}],\"album\":{\"name\":\"Sleez\"},\"duration\":134769}," +
                    "{\"id\":7,\"name\":\"Hate.\",\"artists\":[{\"name\":\"Cover Band\"}],\"album\":{\"name\":\"Covers\"},\"duration\":134000}]}}" :
                url.Contains("id=2048099090") ? "{\"lrc\":{\"lyric\":\"[00:00.00] 作词 : Somebody\\n[00:00.95] 作曲 : Somebody\\n{\\\"t\\\":0,\\\"c\\\":[{\\\"tx\\\":\\\"credit\\\"}]}\\n[00:01.91]I always hate\\n[00:03.35]When you running around\\n\"}}" : null;
            var hit = NetEase(track, netease);
            Check(hit != null && hit.Source == "NetEase" && hit.Synced.StartsWith("[00:01.91]I always hate") && !hit.Synced.Contains("作词"), "NetEase timed lyrics without credit rows");
            Check(NetEase(new LyricTrack("Cover Band 2", "Hate.", "", 0), netease) == null, "NetEase rejects another artist");
            Check(NetEase(track, url => url.Contains("/search/get") ? "{\"artistName\":\"x\"}" : null) == null, "NetEase ignores an unrelated document");

            string encoded = Convert.ToBase64String(Encoding.UTF8.GetBytes("[ti:Hate. (Explicit)]\n[00:00.17]Hate. (Explicit) - ThxSoMch\n[00:02.39]I always hate hate hate\n[00:03.60]When you running around\n"));
            Func<string,string> kugou = url =>
                url.Contains("/search?") ? "{\"candidates\":[{\"id\":\"362932967\",\"accesskey\":\"809DA5AE5BC44AC9\",\"song\":\"Hate.\",\"singer\":\"ThxSoMch\",\"duration\":134817}]}" :
                url.Contains("/download?") && url.Contains("accesskey=809DA5AE5BC44AC9") ? "{\"content\":\"" + encoded + "\"}" : null;
            hit = Kugou(new LyricTrack("ThxSoMch", "Hate.", "", 135), kugou);
            Check(hit != null && hit.Source == "Kugou" && hit.Synced.StartsWith("[00:02.39]I always hate") && !hit.Synced.Contains("(Explicit) - ThxSoMch"), "Kugou timed lyrics without title banner");
            Check(Kugou(new LyricTrack("ThxSoMch", "Hate.", "", 210), kugou) == null, "Kugou rejects another recording length");
            Check(Kugou(track, url => url.Contains("/search?") ? "{\"candidates\":[{\"id\":\"1\",\"accesskey\":\"../x\",\"song\":\"Hate.\",\"singer\":\"ThxSoMch\",\"duration\":134817}]}" : null) == null,
                "Kugou refuses an unsafe access key");
        }
        static void Check(bool condition, string detail) { if (!condition) throw new InvalidOperationException("Open catalog check failed: " + detail); }
    }
}
