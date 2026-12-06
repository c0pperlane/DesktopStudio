using System;
using System.Collections.Generic;
using System.Globalization;
using System.IO;
using System.Linq;
using System.Security.Cryptography;
using System.Text;
using System.Text.RegularExpressions;
using System.Threading;
using System.Web.Script.Serialization;

namespace DesktopStudio.Media
{
    sealed class Cue
    {
        public double At;
        public string Line;
        // Enhanced LRC word timing: the UTF-16 offset in Line where each timed word starts,
        // paired with its time in seconds. Null when the line has no word stamps.
        public List<KeyValuePair<int,double>> Marks;
    }

    sealed class Lyrics
    {
        public readonly List<Cue> Cues = new List<Cue>();
        public string Plain = "", Source = "", Status = "";
        public double Offset;
        // True when the cue times were estimated from untimed lyrics and the track length.
        public bool Estimated;

        // Spreads untimed lines over the sung part of a track, in proportion to their length, so
        // they still advance line by line (and word by word at a singing pace). Blank lines mark
        // verse breaks and get a short pause. Returns lyrics without cues when timing is unknown.
        public static Lyrics Estimate(string plain, double duration, string source)
        {
            var result = new Lyrics { Source = source, Plain = plain ?? "", Estimated = true };
            if (String.IsNullOrWhiteSpace(plain) || !(duration > 20)) return result;
            var lines = plain.Replace("\r", "").Split('\n').Select(l => l.Trim()).ToList();
            while (lines.Count > 0 && lines[0].Length == 0) lines.RemoveAt(0);
            while (lines.Count > 0 && lines[lines.Count - 1].Length == 0) lines.RemoveAt(lines.Count - 1);
            if (lines.Count == 0) return result;
            double start = Math.Max(3, Math.Min(18, duration * .07));
            double end = duration - Math.Max(3, Math.Min(14, duration * .06));
            if (end - start < 10) { start = 0; end = duration; }
            Func<string, double> weight = l => l.Length == 0 ? 10 : l.Length + 6;
            double total = lines.Sum(weight), at = start;
            foreach (var line in lines)
            {
                if (line.Length > 0) result.Cues.Add(new Cue { At = Math.Round(at, 3), Line = line });
                at += (end - start) * weight(line) / total;
            }
            return result;
        }
        static readonly Regex Stamp = new Regex(@"\[([0-9]{1,4}):([0-5][0-9])(?:[.:]([0-9]{1,3}))?\]", RegexOptions.Compiled);
        static readonly Regex OffsetTag = new Regex(@"\[offset:([+-]?\d+)\]", RegexOptions.IgnoreCase);
        static readonly Regex Metadata = new Regex(@"^\s*\[[A-Za-z]+:.*\]\s*$");

        public static Lyrics Parse(string text, string source)
        {
            var result = new Lyrics { Source = source };
            if (String.IsNullOrWhiteSpace(text)) return result;
            var offset = OffsetTag.Match(text);
            int milliseconds;
            if (offset.Success && Int32.TryParse(offset.Groups[1].Value, out milliseconds))
                result.Offset = Math.Max(-600, Math.Min(600, milliseconds / 1000.0));
            var plain = new List<string>();
            foreach (string raw in text.TrimStart('\uFEFF').Replace("\r","").Split('\n'))
            {
                var stamps = Stamp.Matches(raw);
                if (stamps.Count == 0)
                {
                    if (!Metadata.IsMatch(raw) && raw.Trim().Length > 0) plain.Add(raw.Trim());
                    continue;
                }
                List<KeyValuePair<int,double>> marks;
                string line = WordText(Stamp.Replace(raw, ""), out marks);
                foreach (Match stamp in stamps)
                {
                    // Word stamps are absolute times, so they belong to a line sung once.
                    result.Cues.Add(new Cue { At = Seconds(stamp), Line = line, Marks = stamps.Count == 1 ? marks : null });
                }
            }
            var sorted = result.Cues.OrderBy(x => x.At).ToList();
            result.Cues.Clear(); result.Cues.AddRange(sorted);
            result.Plain = String.Join("\n", plain);
            return result;
        }

        static double Seconds(Match stamp)
        {
            int ms = stamp.Groups[3].Success ? Int32.Parse(stamp.Groups[3].Value.PadRight(3,'0')) : 0;
            return 60 * Int32.Parse(stamp.Groups[1].Value) + Int32.Parse(stamp.Groups[2].Value) + ms / 1000.0;
        }
        static readonly Regex TimedWord = new Regex(@"<([0-9]{1,4}):([0-5][0-9])(?:[.:]([0-9]{1,3}))?>", RegexOptions.Compiled);
        // Removes <mm:ss.xx> word stamps and records where each timed word starts in the trimmed text.
        internal static string WordText(string text, out List<KeyValuePair<int,double>> marks)
        {
            marks = null;
            var stamps = TimedWord.Matches(text);
            if (stamps.Count == 0) return text.Trim();
            var plain = new StringBuilder();
            var found = new List<KeyValuePair<int,double>>();
            int at = 0;
            foreach (Match stamp in stamps)
            {
                plain.Append(text, at, stamp.Index - at);
                found.Add(new KeyValuePair<int,double>(plain.Length, Seconds(stamp)));
                at = stamp.Index + stamp.Length;
            }
            plain.Append(text, at, text.Length - at);
            string whole = plain.ToString(), line = whole.TrimStart();
            int lead = whole.Length - line.Length;
            line = line.TrimEnd();
            marks = found.Select(m => new KeyValuePair<int,double>(Math.Max(0, Math.Min(line.Length, m.Key - lead)), m.Value))
                         .Where(m => m.Key < line.Length).ToList();
            if (marks.Count == 0) marks = null;
            return line;
        }

        public int Index(double elapsed)
        {
            int lo = 0, hi = Cues.Count;
            while (lo < hi)
            {
                int mid = lo + (hi - lo) / 2;
                if (Cues[mid].At <= elapsed + Offset) lo = mid + 1;
                else hi = mid;
            }
            return lo - 1;
        }
    }

    static class Library
    {
        internal static string Root { get { return Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData), "DesktopStudio", "Lyrics"); } }
        public static string Key(string artist, string title)
        {
            using (var sha = SHA256.Create())
                return BitConverter.ToString(sha.ComputeHash(Encoding.UTF8.GetBytes((artist ?? "").Trim().ToUpperInvariant() + "\n" + (title ?? "").Trim().ToUpperInvariant()))).Replace("-","").ToLowerInvariant();
        }
        // The previous release used this recording key for raw LRCLIB responses.
        static string RecordingKey(LyricTrack track)
        {
            return Key(Key(track.Artist,track.Title),track.Album+"|"+Math.Round(track.Duration).ToString(CultureInfo.InvariantCulture));
        }
        public static void Write(string file,string value)
        {
            Directory.CreateDirectory(Path.GetDirectoryName(file));
            string temp=file+"."+Guid.NewGuid().ToString("N")+".tmp";
            try
            {
                File.WriteAllText(temp,value,new UTF8Encoding(false));
                try { File.Move(temp,file); }
                catch(IOException) { if (!File.Exists(file)) throw; File.Replace(temp,file,null); }
            }
            finally { if (File.Exists(temp)) File.Delete(temp); }
        }
        static string ReadSmall(string path)
        {
            try
            {
                if (!File.Exists(path)) return null;
                using (var stream=new FileStream(path,FileMode.Open,FileAccess.Read,FileShare.ReadWrite|FileShare.Delete))
                using (var reader=new StreamReader(stream))
                    return stream.Length<=2*1024*1024 ? reader.ReadToEnd() : null;
            }
            catch(IOException) { return null; }
            catch(UnauthorizedAccessException) { return null; }
        }
        static Lyrics Decode(LyricHit hit,string suffix)
        {
            if (hit==null) return null;
            string source=hit.Source+suffix;
            var lyrics=Lyrics.Parse(hit.Synced,source);
            if (lyrics.Cues.Any(c=>!String.IsNullOrWhiteSpace(c.Line))) return lyrics;
            string plain=hit.Source=="LiriQo" || hit.Source.StartsWith("LiriQo · ",StringComparison.Ordinal)?LiriQo.PlainText(hit.Plain):hit.Plain;
            if (!String.IsNullOrWhiteSpace(plain)) return new Lyrics { Plain=plain.Trim(), Source=source };
            return hit.Instrumental ? new Lyrics { Status="instrumental", Source=source } : null;
        }
        static string Serialize(LyricHit hit)
        {
            var catalog=hit.SpotifyRelease;
            var evidence=catalog==null?null:new { catalog.Artist,catalog.Title,catalog.Album,catalog.Duration,catalog.Id };
            return new JavaScriptSerializer().Serialize(new { hit.Artist,hit.Title,hit.Album,hit.Duration,hit.Source,hit.Id,hit.Synced,hit.Plain,hit.Instrumental,SpotifyRelease=evidence });
        }
        static LyricHit ReadSaved(string file,LyricTrack wanted,bool legacy,bool imported=false,bool spotifyTimeline=false)
        {
            string body=ReadSmall(file);
            if (String.IsNullOrWhiteSpace(body)) return null;
            try
            {
                var data=LyricProviders.Map(new JavaScriptSerializer().DeserializeObject(body));
                if (data==null) return null;
                var hit=new LyricHit {
                    Artist=LyricProviders.Str(data,legacy?"artistName":"Artist"), Title=LyricProviders.Str(data,legacy?"trackName":"Title"),
                    Album=LyricProviders.Str(data,legacy?"albumName":"Album"), Duration=LyricProviders.Num(data,legacy?"duration":"Duration"),
                    Synced=LyricProviders.Str(data,legacy?"syncedLyrics":"Synced"), Plain=LyricProviders.Str(data,legacy?"plainLyrics":"Plain"),
                    Source=legacy?"LRCLIB":LyricProviders.Str(data,"Source"), Id=LyricProviders.Str(data,legacy?"id":"Id"),
                    Instrumental=Object.Equals(LyricProviders.Value(data,legacy?"instrumental":"Instrumental"),true)
                };
                // An old single-result lookup never checked whether another edition shared this title.
                if (legacy && (wanted.Duration<=0 || hit.Duration<=0)) return null;
                if (imported && wanted.Title.Length>0 && RecordingKey(wanted)==RecordingKey(hit.Track)) return hit;
                var evidence=LyricProviders.Map(LyricProviders.Value(data,"SpotifyRelease"));
                if(spotifyTimeline && !legacy && evidence!=null && hit.Source.Length>0){
                    var release=new LyricHit{Artist=LyricProviders.Str(evidence,"Artist"),Title=LyricProviders.Str(evidence,"Title"),
                        Album=LyricProviders.Str(evidence,"Album"),Id=LyricProviders.Str(evidence,"Id"),Duration=LyricProviders.Num(evidence,"Duration")};
                    if(LyricSpotifyRelease.Matches(wanted,release,hit))return hit;
                }
                return !String.IsNullOrWhiteSpace(hit.Source) && (LyricMatch.Score(wanted,hit.Track)>=0 ||
                    (spotifyTimeline && !legacy && LyricSpotifyRelease.Window(wanted,hit))) ? hit : null;
            }
            catch(ArgumentException) { return null; }
            catch(InvalidOperationException) { return null; }
        }
        public static void Import(string artist,string title,string album,double duration,string file,string directory=null)
        {
            var track=new LyricTrack(artist,title,album,duration);
            var hit=LyricSidecars.Read(track,file);
            if (Decode(hit,"")==null) throw new InvalidDataException("Choose timed lyrics for this recording with matching song details.");
            // Save the user's explicit binding even for players that omit the artist.
            hit.Artist=track.Artist; hit.Title=track.Title; hit.Album=track.Album; hit.Duration=track.Duration;
            Write(Path.Combine(directory ?? Root,RecordingKey(track)+".import.json"),Serialize(hit));
        }
        public static void Import(string artist,string title,string file,string directory=null)
        {
            // Legacy callers bound an LRC to the artist and title alone.
            var hit=LyricSidecars.Read(new LyricTrack(artist,title,"",0),file);
            if (Decode(hit,"")==null) throw new InvalidDataException("Choose timed lyrics for this song.");
            Write(Path.Combine(directory ?? Root,Key(artist,title)+".lrc"),hit.Synced);
        }
        public static double GetOffset(string artist,string title,string album,double duration,string directory=null)
        {
            var root=directory ?? Root;
            string value=ReadSmall(Path.Combine(root,RecordingKey(new LyricTrack(artist,title,album,duration))+".offset"));
            if (value==null) value=ReadSmall(Path.Combine(root,Key(artist,title)+".offset"));
            int ms;
            return Int32.TryParse(value,NumberStyles.Integer,CultureInfo.InvariantCulture,out ms) ? Math.Max(-600,Math.Min(600,ms/1000.0)) : 0;
        }
        public static void SaveOffset(string artist,string title,string album,double duration,int ms,string directory=null)
        {
            Write(Path.Combine(directory ?? Root,RecordingKey(new LyricTrack(artist,title,album,duration))+".offset"),
                Math.Max(-600000,Math.Min(600000,ms)).ToString(CultureInfo.InvariantCulture));
        }
        // A cached line-synced result is checked once for word timing, in the background, the next time the
        // recording plays: Session shows the cached lines first, then calls UpgradeWords. A ".wordcheck"
        // marker records that the check was answered, so it is not repeated.
        public static bool WordCheckDue(Lyrics shown,string artist,string title,string album,double duration,string directory=null)
        {
            if (shown==null || shown.Cues.Count==0 || shown.Estimated || !shown.Source.EndsWith(" (cache)",StringComparison.Ordinal) ||
                shown.Cues.Any(c=>c.Marks!=null)) return false;
            var stem=Path.Combine(directory ?? Root,RecordingKey(new LyricTrack(artist,title,album,duration)));
            return File.Exists(stem+".verified.json") && !File.Exists(stem+".wordcheck");
        }
        // Returns word-timed lyrics (and replaces the cache entry) when a service now has them, else null.
        public static Lyrics UpgradeWords(string artist,string title,string album,double duration,CancellationToken cancel,string directory=null,bool spotifyTimeline=false,
            Func<LyricTrack,CancellationToken,LyricLookup> find=null)
        {
            var wanted=new LyricTrack(artist,title,album,duration);
            var stem=Path.Combine(directory ?? Root,RecordingKey(wanted));
            var found=find!=null?find(wanted,cancel):LyricProviders.Find(wanted,cancel,spotifyTimeline);
            cancel.ThrowIfCancellationRequested();
            // Nobody answered (offline, outage): try again the next time the recording plays.
            if (found.Hit==null && found.Unavailable && !found.Answered) return null;
            try { Write(stem+".wordcheck",DateTime.UtcNow.ToString("o",CultureInfo.InvariantCulture)); }
            catch(IOException) { } catch(UnauthorizedAccessException) { }
            if (found.Hit==null || LyricProviders.Quality(found.Hit)!=LyricTiming.Word ||
                !(LyricMatch.Score(wanted,found.Hit.Track)>=0 || (spotifyTimeline && LyricSpotifyRelease.Matches(wanted,found.Hit.SpotifyRelease,found.Hit)))) return null;
            var fresh=Decode(found.Hit,"");
            if (fresh==null || !fresh.Cues.Any(c=>c.Marks!=null)) return null;
            try { Write(stem+".verified.json",Serialize(found.Hit)); }
            catch(IOException) { } catch(UnauthorizedAccessException) { }
            return fresh;
        }
        public static Lyrics Load(string artist,string title,string album,double duration,bool online,CancellationToken cancel,string directory=null,bool forceRefresh=false,bool spotifyTimeline=false)
        {
            var wanted=new LyricTrack(artist,title,album,duration);
            string root=directory ?? Root, stem=Path.Combine(root,RecordingKey(wanted));
            cancel.ThrowIfCancellationRequested();
            var imported=Decode(ReadSaved(stem+".import.json",wanted,false,true),"")
                ?? Decode(LyricSidecars.Read(wanted,Path.Combine(root,Key(artist,title)+".lrc")),"")
                ?? Decode(LyricSidecars.Find(wanted,root),"");
            if (imported!=null) return imported;

            string cache=stem+".verified.json";
            var cached=Decode(ReadSaved(cache,wanted,false,spotifyTimeline:spotifyTimeline)," (cache)")
                ?? Decode(ReadSaved(stem+".json",wanted,true)," (cache)");
            if (!online) return cached ?? new Lyrics { Status="offline" };
            if (cached!=null && !forceRefresh && (cached.Cues.Count>0 || File.GetLastWriteTimeUtc(cache)>DateTime.UtcNow.AddDays(-1))) return cached;

            var found=LyricProviders.Find(wanted,cancel,spotifyTimeline);
            cancel.ThrowIfCancellationRequested();
            var fresh=found.Hit!=null && (LyricMatch.Score(wanted,found.Hit.Track)>=0 ||
                (spotifyTimeline && (LyricSpotifyRelease.Matches(wanted,found.Hit.SpotifyRelease,found.Hit) ||
                    LyricSpotifyRelease.Window(wanted,found.Hit)))) ? Decode(found.Hit,"") : null;
            if (found.Ambiguous && fresh==null) return cached ?? new Lyrics { Status="ambiguous" };
            if (fresh==null) return cached ?? new Lyrics { Status=found.Unavailable && !found.Answered?"unavailable":"no-match" };
            if (cached!=null && cached.Cues.Count>0 && fresh.Cues.Count==0) return cached;
            // A read-only or temporarily locked cache must not discard an already verified result.
            try { Write(cache,Serialize(found.Hit)); }
            catch(IOException) { }
            catch(UnauthorizedAccessException) { }
            return fresh;
        }
    }
}

