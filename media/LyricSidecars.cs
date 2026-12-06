using System;
using System.Collections.Generic;
using System.Globalization;
using System.IO;
using System.Linq;
using System.Net;
using System.Text;
using System.Text.RegularExpressions;

namespace DesktopStudio.Media
{
    internal static class LyricSidecars
    {
        const int Limit = 1024*1024;
        static readonly string[] Extensions = {".lrc",".srt",".vtt"};
        static readonly Regex Blocks = new Regex(@"\n[ \t]*\n+");
        static readonly Regex Range = new Regex(@"^(\S+)\s+-->\s+(\S+)(?:\s+.*)?$");
        static readonly Regex Timestamp = new Regex(@"^(?:([0-9]{1,3}):)?([0-9]{1,3}):([0-5][0-9])(?:[.,]([0-9]{1,3}))?$");
        static readonly Regex Tag = new Regex(@"\[(ar|ti|al|artist|title|album|length|duration):([^\]]*)\]",RegexOptions.IgnoreCase | RegexOptions.CultureInvariant);
        static readonly Regex Header = new Regex(@"^(artist|title|album|length|duration)\s*:\s*(.+)$",RegexOptions.IgnoreCase | RegexOptions.CultureInvariant);
        static readonly Regex CaptionMarkup = new Regex(@"</?(?:b|i|u|ruby|rt|font|v|lang|c)(?:[.\s][^>]*)?>|<(?:\d+:)?\d+:\d{2}[.]\d{3}>",RegexOptions.IgnoreCase | RegexOptions.CultureInvariant);

        static long Milliseconds(string value)
        {
            Match match = Timestamp.Match(value);
            if (!match.Success) return -1;
            long hours = match.Groups[1].Success ? Int64.Parse(match.Groups[1].Value) : 0;
            long minutes = Int64.Parse(match.Groups[2].Value);
            if (match.Groups[1].Success && minutes >= 60) return -1;
            return ((hours*60+minutes)*60+Int64.Parse(match.Groups[3].Value))*1000 +
                Int64.Parse(match.Groups[4].Value.PadRight(3,'0'));
        }

        static bool AddTag(Dictionary<string,string> tags,string key,string value)
        {
            key=key.ToLowerInvariant();
            if (key=="ar") key="artist";
            if (key=="ti") key="title";
            if (key=="al") key="album";
            if (key=="length") key="duration";
            string old;
            value=value.Trim();
            if (value.Length==0) return true;
            if (tags.TryGetValue(key,out old) && !String.Equals(old,value,StringComparison.OrdinalIgnoreCase)) return false;
            tags[key]=value;
            return true;
        }

        static bool ReadTags(string line,Dictionary<string,string> tags)
        {
            line=line.Trim();
            if (line.StartsWith("[",StringComparison.Ordinal) && (line.Length==1 || !Char.IsDigit(line[1])))
                foreach (Match m in Tag.Matches(line))
                    if (!AddTag(tags,m.Groups[1].Value,m.Groups[2].Value)) return false;
            var header=Header.Match(line);
            return !header.Success || AddTag(tags,header.Groups[1].Value,header.Groups[2].Value);
        }

        static LyricTrack Metadata(LyricTrack wanted,Dictionary<string,string> tags)
        {
            string artist,title,album,length;
            tags.TryGetValue("artist",out artist); tags.TryGetValue("title",out title);
            tags.TryGetValue("album",out album); tags.TryGetValue("duration",out length);
            double seconds=0;
            if (length!=null)
            {
                long ms=Milliseconds(length);
                if (ms>=0) seconds=ms/1000.0;
                else if (!Double.TryParse(length,NumberStyles.AllowDecimalPoint,CultureInfo.InvariantCulture,out seconds))
                    return null;
                if (seconds<=0 || Double.IsNaN(seconds) || Double.IsInfinity(seconds)) return null;
                if (wanted.Duration>0 && Math.Abs(wanted.Duration-seconds)>4) return null;
            }
            if (album!=null && wanted.AlbumKey.Length>0 && !String.Equals(wanted.AlbumKey,LyricTrack.Key(album),StringComparison.Ordinal))
                return null;
            // Untagged files are bound by an explicit import or an exact artist/title filename.
            // Only test evidence supplied in the file; never let a missing tag invent corroboration.
            if (artist!=null || title!=null)
            {
                var request=new LyricTrack(wanted.Artist,wanted.Title,album==null ? "" : wanted.Album,seconds==0 ? 0 : wanted.Duration);
                var file=new LyricTrack(artist ?? wanted.Artist,title ?? wanted.Title,album,seconds);
                if (LyricMatch.Score(request,file)<0) return null;
            }
            return new LyricTrack(artist ?? wanted.Artist,title ?? wanted.Title,album ?? wanted.Album,
                                  seconds>0 ? seconds : wanted.Duration);
        }

        sealed class Interval
        {
            internal long Start,End;
            internal string Text;
        }

        static string SubtitleLrc(string body,bool webVtt,Dictionary<string,string> tags)
        {
            var blocks=Blocks.Split(body.Trim());
            if (webVtt && (blocks.Length==0 || !Regex.IsMatch(blocks[0],@"^WEBVTT(?:[ \t\n]|$)"))) return null;
            var cues=new List<Interval>();
            foreach (string block in blocks)
            {
                var lines=block.Split('\n');
                string first=lines[0].Trim();
                bool note=first=="NOTE" || first.StartsWith("NOTE ",StringComparison.Ordinal);
                bool header=webVtt && (first=="WEBVTT" || first.StartsWith("WEBVTT ",StringComparison.Ordinal) || first.StartsWith("WEBVTT\t",StringComparison.Ordinal));
                if (header || note)
                {
                    if (note && !ReadTags(first.Substring(4),tags)) return null;
                    foreach (string line in lines.Skip(1)) if (!ReadTags(line,tags)) return null;
                    continue;
                }
                if (webVtt && (first=="STYLE" || first=="REGION")) continue;
                int time=Array.FindIndex(lines,line=>line.Contains("-->"));
                if (time<0)
                {
                    foreach (string line in lines) if (!ReadTags(line,tags)) return null;
                    continue;
                }
                var range=Range.Match(lines[time].Trim());
                if (!range.Success) return null;
                long start=Milliseconds(range.Groups[1].Value),end=Milliseconds(range.Groups[2].Value);
                if (start<0 || end<=start || end>=600000000L) return null;
                string lineText=String.Join(" ",lines.Skip(time+1).Select(line=>WebUtility.HtmlDecode(CaptionMarkup.Replace(line,"")).Trim())
                    .Where(line=>line.Length>0)).Trim();
                if (lineText.Length==0) continue;
                // A timestamp printed as part of a subtitle must remain text in the converted LRC.
                lineText=Regex.Replace(lineText,@"\[(?=\d{1,4}:[0-5]\d(?:[.:]\d{1,3})?\])","［");
                cues.Add(new Interval{Start=start,End=end,Text=lineText});
                if (cues.Count>16000) return null;
            }
            // An end timestamp clears only the associated caption. For overlapping cues preserve
            // any other active text; touching intervals transition directly without a blank cue.
            var events=cues.SelectMany((c,index)=>new[]{new {Time=c.Start,Index=index,Start=true},new {Time=c.End,Index=index,Start=false}})
                           .OrderBy(e=>e.Time).ThenBy(e=>e.Start).GroupBy(e=>e.Time);
            var active=new SortedDictionary<int,string>();
            var result=new StringBuilder();
            string previous="";
            foreach (var eventsAtTime in events)
            {
                foreach (var e in eventsAtTime)
                    if (e.Start) active[e.Index]=cues[e.Index].Text; else active.Remove(e.Index);
                if (active.Count>16) return null;
                string line=String.Join(" / ",active.Values.Distinct());
                if (line==previous) continue;
                long t=eventsAtTime.Key;
                result.AppendFormat(CultureInfo.InvariantCulture,"[{0:00}:{1:00}.{2:000}]",t/60000,t/1000%60,t%1000)
                      .AppendLine(line);
                previous=line;
                if (result.Length>Limit) return null;
            }
            return result.ToString();
        }

        static string BoundedText(string path)
        {
            using (var stream=File.Open(path,FileMode.Open,FileAccess.Read,FileShare.Read))
            {
                if (stream.Length==0 || stream.Length>Limit) return null;
                using (var reader=new StreamReader(stream,new UTF8Encoding(false,true),true))
                    return reader.ReadToEnd().TrimStart('\uFEFF').Replace("\r\n","\n").Replace('\r','\n');
            }
        }

        public static LyricHit Read(LyricTrack wanted,string path)
        {
            if (wanted==null || String.IsNullOrWhiteSpace(path)) return null;
            try
            {
                string ext=Path.GetExtension(path).ToLowerInvariant();
                if (!Extensions.Contains(ext)) return null;
                string body=BoundedText(path);
                if (String.IsNullOrWhiteSpace(body)) return null;
                var tags=new Dictionary<string,string>();
                string source,synced;
                if (ext==".lrc")
                {
                    foreach (string line in body.Split('\n')) if (!ReadTags(line,tags)) return null;
                    source="local LRC"; synced=body;
                }
                else
                {
                    source=ext==".vtt" ? "local WebVTT" : "local SRT";
                    synced=SubtitleLrc(body,ext==".vtt",tags);
                }
                if (String.IsNullOrWhiteSpace(synced)) return null;
                var parsed=Lyrics.Parse(synced,source);
                if (!parsed.Cues.Any(c=>!String.IsNullOrWhiteSpace(c.Line))) return null;
                var track=Metadata(wanted,tags);
                if (track==null || (wanted.Duration>0 && parsed.Cues.Last().At-parsed.Offset>wanted.Duration+4))
                    return null;
                return new LyricHit { Artist=track.Artist,Title=track.Title,Album=track.Album,Duration=track.Duration,
                                      Source=source,Synced=synced };
            }
            catch (IOException) { return null; }
            catch (UnauthorizedAccessException) { return null; }
            catch (ArgumentException) { return null; }
            catch (NotSupportedException) { return null; }
            catch (FormatException) { return null; }
        }

        public static LyricHit Find(LyricTrack wanted,string root)
        {
            if (wanted==null || wanted.CleanArtist.Length==0 || wanted.CleanTitle.Length==0 || wanted.InferredArtist) return null;
            string folder=Path.Combine(root,"Sidecars");
            try
            {
                if (!Directory.Exists(folder) || (File.GetAttributes(folder)&FileAttributes.ReparsePoint)!=0) return null;
                var stems=new List<string>{wanted.Artist+" - "+wanted.Title};
                if (wanted.Features.Length==0) stems.Add(wanted.CleanArtist+" - "+wanted.CleanTitle);
                foreach (string stem in stems.Distinct(StringComparer.OrdinalIgnoreCase))
                {
                    if (stem.Length>246 || stem.IndexOfAny(Path.GetInvalidFileNameChars())>=0 || Path.IsPathRooted(stem)) continue;
                    foreach (string ext in Extensions)
                    {
                        string path=Path.Combine(folder,stem+ext);
                        if (!File.Exists(path) || (File.GetAttributes(path)&FileAttributes.ReparsePoint)!=0) continue;
                        var hit=Read(wanted,path);
                        if (hit!=null) return hit;
                    }
                }
            }
            catch (IOException) { }
            catch (UnauthorizedAccessException) { }
            return null;
        }

        public static void SelfTest() { LyricSidecarTests.Run(); }
    }
}
