using System;
using System.Collections.Generic;
using System.Globalization;
using System.Linq;
using System.Text;
using System.Text.RegularExpressions;

namespace DesktopStudio.Media
{
    // Keep the original session/catalog strings for cache identity and provenance. Clean strings
    // are lookup aliases. Comparison still takes featured artists and recording versions into account.
    sealed class LyricTrack
    {
        public readonly string Artist, Title, Album, CleanArtist, CleanTitle, CleanAlbum;
        public readonly double Duration;
        internal readonly string ArtistKey, TitleKey, AlbumKey, Features, AlbumVersion;
        internal readonly bool InferredArtist, ChannelAlias;
        // Individual artist credits, in catalog order ("Day 21, Damn Yury" → day 21 | damn yury).
        internal readonly string[] Credits;

        static readonly Regex ReleaseKind = new Regex(@"\s+[-–—]\s+(?:single|ep)$", RegexOptions.IgnoreCase | RegexOptions.CultureInvariant);
        static readonly Regex CreditSplit = new Regex(@"\s+&\s+|,\s+|;\s+");

        static readonly Regex Separator = new Regex(@"\s+[-–—]\s+");
        static readonly Regex OfficialChannel = new Regex(@"\s+[-–—]\s*(?:topic|official artist channel)$", RegexOptions.IgnoreCase | RegexOptions.CultureInvariant);
        static readonly Regex VideoSuffix = new Regex(
            @"(?:\s*[\[(]\s*(?:official\s+)?(?:music video|audio|video|lyric video|lyrics video|visuali[sz]er|lyrics)\s*[\])]"+
            @"|\s+[-–—|]\s*(?:official\s+(?:music video|audio|video|lyric video|visuali[sz]er)|lyrics))\s*$",
            RegexOptions.IgnoreCase | RegexOptions.CultureInvariant);
        static readonly Regex BracketCredit = new Regex(@"\s*[\[(]\s*(?:feat(?:uring)?|ft)\.?\s+([^()\[\]]+)[\])]", RegexOptions.IgnoreCase | RegexOptions.CultureInvariant);
        static readonly Regex EndCredit = new Regex(@"\s+(?:feat(?:uring)?|ft)\.?\s+([^()\[\]]+)$", RegexOptions.IgnoreCase | RegexOptions.CultureInvariant);
        // A remaster is the same performance and words, so "Song - Remastered 2011", "Song (2009 Remaster)" and
        // "Album (Remastered Version)" name the original. The duration check still applies.
        const string RemasterLabel = @"(?:\d{4}\s+)?(?:digital(?:ly)?\s+)?re-?master(?:ed)?(?:\s+(?:in\s+)?\d{4})?(?:\s+(?:version|edition|mix))?";
        static readonly Regex Remaster = new Regex(@"(?:\s*[\[(]\s*" + RemasterLabel + @"\s*[\])]|\s+[-–—]\s+" + RemasterLabel + @")\s*$",
            RegexOptions.IgnoreCase | RegexOptions.CultureInvariant);
        // A live or acoustic edition ("Song - Live", "Song (Live at Wembley)", "Song (Acoustic Version)").
        static readonly Regex StudioLabel = new Regex(@"(?:\s+[-–—]\s*(?:live|acoustic)(?:\s+(?:at|in|from|on)\s+.+|\s+version|\s+session)?" +
            @"|\s*[\[(]\s*(?:live|acoustic)(?:\s+(?:at|in|from|on)\s+[^\])]+|\s+version|\s+session)?\s*[\])])\s*$",
            RegexOptions.IgnoreCase | RegexOptions.CultureInvariant);
        static readonly Regex ReleaseVersion = new Regex(@"\b(?:live (?:at|in|from|on)|mtv unplugged|acoustic sessions?|instrumental version|karaoke version|clean version|explicit version|nightcore|sped up|slowed down)\b");

        public LyricTrack(string artist, string title, string album, double duration)
        {
            Artist = (artist ?? "").Trim();
            Title = (title ?? "").Trim();
            Album = (album ?? "").Trim();
            Duration = !Double.IsNaN(duration) && !Double.IsInfinity(duration) && duration > 0 ? duration : 0;

            var credits = new SortedSet<string>(StringComparer.Ordinal);
            string name = OfficialChannel.Replace(Artist,"").Trim();
            if (name.EndsWith("VEVO",StringComparison.Ordinal) && name.Length >= 7)
            {
                name = name.Substring(0,name.Length-4).TrimEnd(' ', '-');
                ChannelAlias = true;
            }
            name = ExtractCredits(name,credits);
            string artistName = Key(name);
            if (artistName == "unknown artist" || artistName == "various artists" || artistName == "unknown") name = "";
            string song = Title;
            string stripped;
            while ((stripped = Remaster.Replace(VideoSuffix.Replace(song,""),"").TrimEnd()) != song) song = stripped;
            var split = Separator.Match(song);
            if (split.Success)
            {
                string prefix = song.Substring(0,split.Index).Trim();
                if (name.Length == 0)
                {
                    name = prefix;
                    InferredArtist = true;
                    song = song.Substring(split.Index+split.Length);
                }
                else if (SameArtist(Key(name),Key(prefix),ChannelAlias))
                {
                    name = prefix;
                    song = song.Substring(split.Index+split.Length);
                }
            }
            CleanArtist = name.Trim();
            CleanTitle = ExtractCredits(song,credits).Trim();
            // "Silhouette - Single" and "Silhouette" name the same release.
            CleanAlbum = ReleaseKind.Replace(Remaster.Replace(Album,"").Trim(),"").Trim();
            Features = String.Join("|",credits);
            ArtistKey = Key(CleanArtist);
            Credits = CreditSplit.Split(CleanArtist).Select(Key).Where(c => c.Length > 0).ToArray();
            TitleKey = Key(CleanTitle);
            AlbumKey = Key(CleanAlbum);
            var version = ReleaseVersion.Match(AlbumKey);
            AlbumVersion = version.Success ? AlbumKey.Substring(version.Index) : "";
        }

        // The studio recording behind a live or acoustic edition, whose text (not timing) may stand in
        // when no service has the edition itself. Null for an ordinary studio recording.
        internal LyricTrack StudioVersion
        {
            get
            {
                string studio = StudioLabel.Replace(Title,"").Trim();
                if (studio.Length > 0 && studio != Title) return new LyricTrack(Artist,studio,"",0);
                return AlbumVersion.Length > 0 && (AlbumVersion.StartsWith("live") || AlbumVersion.StartsWith("mtv") || AlbumVersion.StartsWith("acoustic"))
                    ? new LyricTrack(Artist,Title,"",0) : null;
            }
        }

        static string ExtractCredits(string text, SortedSet<string> credits)
        {
            MatchEvaluator take = delegate(Match m) {
                string credit = Key(m.Groups[1].Value);
                if (credit.Length > 0) credits.Add(credit);
                return " ";
            };
            return EndCredit.Replace(BracketCredit.Replace(text,take),take).Trim();
        }

        internal static bool SameArtist(string a, string b, bool vevo)
        {
            if (a.Length == 0 || b.Length == 0) return false;
            return a == b || (vevo && a.Replace(" ","") == b.Replace(" ",""));
        }

        internal static string Key(string value)
        {
            // Fold typography, but keep numbers, word boundaries and symbols such as + and #.
            // In particular, "Part 2" must not match "Part 20", and "A B" must not match "AB".
            try { value = value.Normalize(NormalizationForm.FormKC).ToLowerInvariant(); }
            catch (ArgumentException) { return ""; } // Invalid UTF-16 from one catalog entry.
            var result = new StringBuilder();
            bool separator = false;
            for (int i = 0; i < value.Length; i++)
            {
                char ch = value[i];
                if (ch == '\'' || ch == '\u2019' || ch == '\u2018') continue;
                if (ch == '&')
                {
                    if (result.Length > 0) result.Append(' ');
                    result.Append("and");
                    separator = true;
                }
                else if (Char.IsLetterOrDigit(ch) || Char.IsSymbol(ch) || Char.IsSurrogate(ch) || ch == '#'
                         || Char.GetUnicodeCategory(ch) == UnicodeCategory.NonSpacingMark)
                {
                    if (separator && result.Length > 0) result.Append(' ');
                    result.Append(ch);
                    separator = false;
                }
                else separator = true;
            }
            return result.Length == 0 ? value.Trim() : result.ToString();
        }

        internal static string FoldAccents(string key)
        {
            var folded = new StringBuilder();
            bool latin = false;
            foreach (char c in key.Normalize(NormalizationForm.FormD))
            {
                if (Char.GetUnicodeCategory(c) == UnicodeCategory.NonSpacingMark)
                {
                    // Voicing marks in Japanese and vowels in other scripts can change the name.
                    if (!latin) folded.Append(c);
                }
                else
                {
                    latin = (c >= 'a' && c <= 'z') || (c >= '\u00c0' && c <= '\u024f')
                         || (c >= '\u1e00' && c <= '\u1eff');
                    folded.Append(c);
                }
            }
            return folded.ToString().Normalize(NormalizationForm.FormC);
        }
    }

    static class LyricMatch
    {
        static bool SameName(string a, string b)
        {
            return a.Length > 0 && b.Length > 0 &&
                (a == b || LyricTrack.FoldAccents(a) == LyricTrack.FoldAccents(b));
        }

        static bool ArtistMatches(LyricTrack a, LyricTrack b)
        {
            return LyricTrack.SameArtist(a.ArtistKey,b.ArtistKey,a.ChannelAlias || b.ChannelAlias) ||
                SameName(a.ArtistKey,b.ArtistKey) ||
                (a.Credits.Length > 1 && a.Credits.Length == b.Credits.Length && a.Credits.Zip(b.Credits,SameName).All(x => x));
        }

        // Players such as Spotify report only the lead artist of a collaboration that catalogs
        // credit in full ("DAY 21" for "Day 21, Damn Yury"). The lead credit must come first.
        static bool LeadArtistMatches(LyricTrack a, LyricTrack b)
        {
            if (a.Credits.Length == 0 || b.Credits.Length == 0 || a.Credits.Length == b.Credits.Length) return false;
            if (a.Credits.Length != 1 && b.Credits.Length != 1) return false;
            return SameName(a.Credits[0],b.Credits[0]);
        }

        // Catalog durations are in seconds and often rounded. A different length is meaningful
        // for a synchronized transcript even if the title, artist and album are identical.
        const double DurationTolerance = 4;
        public static int Score(LyricTrack wanted, LyricTrack candidate)
        {
            if (wanted == null || candidate == null || candidate.InferredArtist ||
                !SameName(wanted.TitleKey,candidate.TitleKey)) return -1;
            bool fullArtist = ArtistMatches(wanted,candidate);
            if (!fullArtist && !LeadArtistMatches(wanted,candidate)) return -1;
            bool hasTime = wanted.Duration > 0 && candidate.Duration > 0;
            double delta = Math.Abs(wanted.Duration - candidate.Duration);
            if (hasTime && delta > DurationTolerance) return -1;
            bool sameAlbum = SameName(wanted.AlbumKey,candidate.AlbumKey);
            // A lead-artist-only match needs a second piece of evidence: the release or the length.
            if (!fullArtist && !sameAlbum && !hasTime) return -1;
            bool bothAlbums = wanted.AlbumKey.Length > 0 && candidate.AlbumKey.Length > 0;
            if (bothAlbums && !sameAlbum && !hasTime) return -1;
            if (wanted.AlbumVersion != candidate.AlbumVersion && !sameAlbum) return -1;
            if (wanted.InferredArtist && !sameAlbum && !hasTime) return -1;
            if (wanted.Features != candidate.Features)
            {
                if (wanted.Features.Length > 0 && candidate.Features.Length > 0) return -1;
                if (!sameAlbum || !hasTime || delta > 2) return -1;
            }
            int score = 100;
            if (wanted.TitleKey == candidate.TitleKey) score += 8;
            if (wanted.ArtistKey == candidate.ArtistKey) score += 5;
            if (wanted.Features == candidate.Features) score += 3;
            if (sameAlbum) score += 24;
            if (hasTime) score += 18 - (int)Math.Round(2*delta);
            return score;
        }

        public static bool EquivalentRecording(LyricTrack a, LyricTrack b)
        {
            if (a == null || b == null || !SameName(a.TitleKey,b.TitleKey) || !(ArtistMatches(a,b) || LeadArtistMatches(a,b)) ||
                a.Features != b.Features || a.AlbumVersion != b.AlbumVersion) return false;
            if (a.Duration > 0 && b.Duration > 0)
                return Math.Abs(a.Duration - b.Duration) <= DurationTolerance;
            return a.AlbumKey.Length == 0 || b.AlbumKey.Length == 0 || SameName(a.AlbumKey,b.AlbumKey);
        }

        public static T Best<T>(LyricTrack wanted, IEnumerable<T> candidates, Func<T,LyricTrack> metadata) where T : class
        {
            T best = null;
            int bestScore = -1;
            var matches = new List<KeyValuePair<LyricTrack,int>>();
            foreach (T item in candidates)
            {
                if (item == null) continue;
                var track = metadata(item);
                int score = Score(wanted,track);
                if (score < 0) continue;
                matches.Add(new KeyValuePair<LyricTrack,int>(track,score));
                if (score > bestScore) { best = item; bestScore = score; }
            }
            // Compare all close matches. One row with missing duration must not hide conflicting
            // lengths on two more complete rows; response order must never decide the recording.
            var contenders = matches.FindAll(m => bestScore-m.Value < 12);
            for (int i=0; i<contenders.Count; i++)
                for (int j=0; j<i; j++)
                    if (!EquivalentRecording(contenders[i].Key,contenders[j].Key)) return null;
            return best;
        }
    }
}
