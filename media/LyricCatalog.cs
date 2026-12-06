using System;
using System.Collections.Generic;
using System.Globalization;
using System.IO;
using System.Linq;
using System.Text;
using System.Xml;

namespace DesktopStudio.Media
{
    static class LyricCatalog
    {
        static string S(IDictionary<string,object> data, string name) { return LyricProviders.Str(data,name); }
        static double N(IDictionary<string,object> data, string name) { return LyricProviders.Num(data,name); }

        public static LyricHit Amll(LyricTrack track, Func<string,string> get,Action<List<LyricHit>> observeReleases=null)
        {
            string country;
            try { country = RegionInfo.CurrentRegion.TwoLetterISORegionName; }
            catch (ArgumentException) { country = "US"; }
            var tried = new HashSet<string>(StringComparer.Ordinal);
            foreach (string storefront in new[] { country, "US" }.Distinct(StringComparer.OrdinalIgnoreCase))
            {
                var body = LyricProviders.Map(LyricProviders.Json(get("https://itunes.apple.com/search?media=music&entity=song&limit=20&country="
                    + LyricProviders.E(storefront) + "&term=" + LyricProviders.E(track.CleanArtist + " " + track.CleanTitle))));
                var candidates = LyricProviders.Rows(LyricProviders.Value(body,"results")).Where(x => S(x,"kind") == "song")
                    .Select(x => new LyricHit { Title=S(x,"trackName"), Artist=S(x,"artistName"), Album=S(x,"collectionName"),
                        Duration=N(x,"trackTimeMillis")/1000, Id=S(x,"trackId"), Source="AMLL" }).ToList();
                if(observeReleases!=null)observeReleases(candidates);
                var best = LyricMatch.Best(track,candidates,x => x.Track);
                if (best == null) continue;
                var editions = candidates.Where(h => LyricMatch.Score(track,h.Track) >= 0 && LyricMatch.EquivalentRecording(best.Track,h.Track))
                    .OrderByDescending(h => LyricMatch.Score(track,h.Track));
                int fetched = 0;
                foreach (var edition in editions)
                {
                    long id;
                    if (!Int64.TryParse(edition.Id, NumberStyles.None, CultureInfo.InvariantCulture,out id) || id < 1 || !tried.Add(edition.Id)) continue;
                    if (Document(track,edition,get)!=null) return edition;
                    if (++fetched >= 2) break;
                }
            }
            return null;
        }

        internal static LyricHit Document(LyricTrack wanted,LyricHit edition,Func<string,string> get)
        {
            string ttml=get("https://raw.githubusercontent.com/amll-dev/amll-ttml-db/main/am-lyrics/"+edition.Id+".ttml");
            return !String.IsNullOrWhiteSpace(ttml) && ReadAmll(ttml,wanted,edition)?edition:null;
        }

        static bool ReadAmll(string xml, LyricTrack wanted, LyricHit edition)
        {
            var document = new XmlDocument { PreserveWhitespace = true, XmlResolver = null };
            var settings = new XmlReaderSettings {
                DtdProcessing = DtdProcessing.Prohibit, XmlResolver = null, MaxCharactersInDocument = LyricProviders.MaxBytes
            };
            using (var reader = XmlReader.Create(new StringReader(xml), settings)) document.Load(reader);
            var tags = document.SelectNodes("//*[local-name()='head']//*[local-name()='meta']").OfType<XmlElement>().ToLookup(
                x => x.GetAttribute("key"),x => x.GetAttribute("value"),StringComparer.Ordinal);
            if (!tags["appleMusicId"].Contains(edition.Id)) return false;
            // The database lists alternate scripts/credits for a single recording.
            // Both its embedded identity and the Apple search record must agree with this session.
            bool verified = tags["musicName"].Distinct().Take(16).Any(title => tags["artists"].Distinct().Take(16).Any(artist =>
                LyricMatch.Score(wanted,new LyricTrack(artist,title,edition.Album,edition.Duration)) >= 0));
            if (!verified) return false;
            var lrc = new StringBuilder();
            foreach (XmlElement p in document.SelectNodes("//*[local-name()='body']//*[local-name()='p']"))
            {
                double ms;
                if (!Milliseconds(p.GetAttribute("begin"),out ms)) continue;
                var line = new StringBuilder();
                XmlElement stamped = null;
                foreach (XmlNode text in p.SelectNodes(".//text()"))
                {
                    bool skip = false;
                    for (XmlElement el = text.ParentNode as XmlElement; el != null && el != p; el = el.ParentNode as XmlElement)
                    {
                        var role = el.GetAttribute("role","http://www.w3.org/ns/ttml#metadata");
                        if (role == "x-translation" || role == "x-roman" || role == "x-bg") { skip = true; break; }
                    }
                    if (skip) continue;
                    // Word-timed TTML gives each syllable or word its own <span begin=…>: emit an enhanced LRC word stamp.
                    var span = text.ParentNode as XmlElement;
                    double wordMs;
                    if (span != null && span != p && span != stamped && span.LocalName == "span" && text.Value.Trim().Length > 0 &&
                        Milliseconds(span.GetAttribute("begin"),out wordMs))
                    {
                        line.Append(LyricWordTiming.WordStamp(wordMs));
                        stamped = span;
                    }
                    line.Append(text.Value);
                }
                var value = line.ToString().Trim().Replace("\r"," ").Replace("\n"," ");
                if (value.Length != 0) lrc.Append(LyricProviders.Stamp(ms)).AppendLine(value);
            }
            edition.Synced = lrc.ToString();
            return lrc.Length > 0;
        }

        static bool Milliseconds(string value, out double ms)
        {
            ms = 0;
            if (String.IsNullOrWhiteSpace(value)) return false;
            string[] parts = value.Split(':');
            if (parts.Length > 3) return false;
            if (parts.Length == 1 && value.EndsWith("ms",StringComparison.Ordinal))
                return Double.TryParse(value.Substring(0,value.Length-2),NumberStyles.AllowDecimalPoint,CultureInfo.InvariantCulture,out ms)
                    && ms >= 0 && ms < 86400000;
            if (parts.Length == 1 && value.EndsWith("s",StringComparison.Ordinal)) parts[0] = value.Substring(0,value.Length-1);
            for (int i=0; i<parts.Length; i++)
            {
                double number;
                var style = i == parts.Length-1 ? NumberStyles.AllowDecimalPoint : NumberStyles.None;
                if (!Double.TryParse(parts[i],style,CultureInfo.InvariantCulture,out number) || number < 0 || (i > 0 && number >= 60)) return false;
                ms = ms*60 + number;
            }
            ms *= 1000;
            return ms >= 0 && ms < 86400000;
        }

        public static LyricHit Subsonic(LyricTrack track, Func<string,string> get, string server, string key)
        {
            Uri baseUri;
            if (String.IsNullOrWhiteSpace(key) || key.Length > 2048 || !Uri.TryCreate(server,UriKind.Absolute,out baseUri)
                || baseUri.Scheme != Uri.UriSchemeHttps || baseUri.UserInfo.Length != 0 || baseUri.Query.Length != 0 || baseUri.Fragment.Length != 0)
                return null;
            string root = baseUri.AbsoluteUri.TrimEnd('/') + "/rest/";
            string auth = "?v=1.16.1&c=DesktopStudio&f=json&apiKey=" + LyricProviders.E(key);
            var search = Response(get(root + "search3.view" + auth + "&artistCount=0&albumCount=0&songCount=24&query="
                + LyricProviders.E(track.CleanArtist + " " + track.CleanTitle)));
            var catalog = LyricProviders.Map(LyricProviders.Value(search,"searchResult3"));
            var songs = LyricProviders.Rows(LyricProviders.Value(catalog,"song")).Select(s => new LyricHit {
                Artist=S(s,"artist"),Title=S(s,"title"),Album=S(s,"album"),Duration=N(s,"duration"),Id=S(s,"id"),Source="OpenSubsonic"
            }).ToList();
            var match = LyricMatch.Best(track,songs,h => h.Track);
            if (match == null || match.Id.Length == 0 || match.Id.Length > 512) return null;
            var lookup = Response(get(root + "getLyricsBySongId.view" + auth + "&id=" + LyricProviders.E(match.Id)));
            var list = LyricProviders.Map(LyricProviders.Value(lookup,"lyricsList"));
            var transcripts = LyricProviders.Rows(LyricProviders.Value(list,"structuredLyrics"))
                .OrderByDescending(row => LyricProviders.Value(row,"synced") as bool? == true);
            foreach (var transcript in transcripts)
            {
                // The specific song endpoint binds the lyrics to the verified search ID.
                // If the file also supplies identity tags, reject contradictions.
                string artist = S(transcript,"displayArtist"), title = S(transcript,"displayTitle"), kind = S(transcript,"kind");
                if (kind.Length > 0 && kind != "main") continue;
                if (LyricMatch.Score(track,new LyricTrack(artist.Length > 0 ? artist : match.Artist,
                    title.Length > 0 ? title : match.Title,match.Album,match.Duration)) < 0) continue;
                bool synced = LyricProviders.Value(transcript,"synced") as bool? == true;
                var lines = new StringBuilder();
                if (synced && LyricProviders.Value(transcript,"offset") != null)
                    lines.Append("[offset:").Append(Math.Round(N(transcript,"offset")).ToString(CultureInfo.InvariantCulture)).AppendLine("]");
                int count = 0;
                foreach (var entry in LyricProviders.Rows(LyricProviders.Value(transcript,"line")))
                {
                    var value = S(entry,"value").Trim().Replace("\r"," ").Replace("\n"," ");
                    if (value.Length == 0) continue;
                    if (synced)
                    {
                        var ms = N(entry,"start");
                        if (LyricProviders.Value(entry,"start") == null || ms < 0 || ms >= 86400000) continue;
                        lines.Append(LyricProviders.Stamp(ms));
                    }
                    lines.AppendLine(value);
                    count++;
                }
                if (count == 0) continue;
                if (synced) match.Synced = lines.ToString(); else match.Plain = lines.ToString().TrimEnd();
                return match;
            }
            return null;
        }

        static IDictionary<string,object> Response(string json)
        {
            var root = LyricProviders.Map(LyricProviders.Json(json));
            var content = LyricProviders.Map(LyricProviders.Value(root,"subsonic-response"));
            if (content != null && S(content,"status") != "ok") throw new InvalidOperationException("The music server rejected the request.");
            return content;
        }
    }
}
