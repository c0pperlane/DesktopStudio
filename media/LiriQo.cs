using System;
using System.Collections;
using System.Collections.Generic;
using System.Globalization;
using System.Linq;
using System.Text;
using System.Web.Script.Serialization;
using Row = System.Collections.Generic.Dictionary<string,object>;

namespace DesktopStudio.Media
{
    internal static class LiriQo
    {
        static string Text(Row row,string key)
        {
            object value;
            return row!=null && row.TryGetValue(key,out value) ? value as string ?? "" : "";
        }
        static double Number(Row row,string key)
        {
            object value;
            double n;
            return row!=null && row.TryGetValue(key,out value) &&
                Double.TryParse(Convert.ToString(value,CultureInfo.InvariantCulture),NumberStyles.Float,
                    CultureInfo.InvariantCulture,out n) && !Double.IsNaN(n) && !Double.IsInfinity(n) ? n : -1;
        }
        static IEnumerable<Row> Rows(Row row,string key)
        {
            object value;
            var list=row.TryGetValue(key,out value)?value as IList:null;
            return list==null?Enumerable.Empty<Row>():list.OfType<Row>();
        }
        static LyricTrack Identity(Row row)
        {
            double seconds=Number(row,"duration");
            if(seconds<0){
                TimeSpan duration;
                if(TimeSpan.TryParseExact(Text(row,"duration"),new[]{@"m\:ss",@"mm\:ss",@"h\:mm\:ss"},CultureInfo.InvariantCulture,out duration))seconds=duration.TotalSeconds;
            }
            return new LyricTrack(Text(row,"artist"),Text(row,"title"),Text(row,"album"),Math.Max(0,seconds));
        }
        static string TimedText(Row candidate,double seconds)
        {
            string level=Text(candidate,"syncLevel");
            if(level!="word" && level!="line" && level!="syllable" && level!="character")return "";
            var text=new StringBuilder();
            long previous=-1;
            bool hasWords=false;
            foreach(var line in Rows(candidate,"timed")){
                double ms=Number(line,"start");
                if(ms<0 || ms>86400000 || (seconds>0 && ms>(seconds+3)*1000))return "";
                long start=(long)Math.Round(ms);
                if(start<previous)return "";
                previous=start;
                text.AppendFormat(CultureInfo.InvariantCulture,"[{0:00}:{1:00}.{2:000}]",start/60000,start/1000%60,start%1000);
                string words=Text(line,"text").Replace('\r',' ').Replace('\n',' ');
                if(!String.IsNullOrWhiteSpace(words))hasWords=true;
                text.AppendLine(words);
            }
            return hasWords?text.ToString():"";
        }
        internal static string PlainText(string value)
        {
            // NetEase sometimes sends its serialized credit rows as plain lyrics, including
            // a single composer credit for recordings that have no transcript.
            var rows=value.Replace("\r","").Split('\n');
            return String.Join("\n",rows.Where(line=>{
                var trimmed=line.Trim();
                if(!trimmed.StartsWith("{") || !trimmed.EndsWith("}"))return true;
                try {
                    var metadata=LyricProviders.Map(LyricProviders.Json(trimmed));
                    return metadata==null || !metadata.ContainsKey("t") || !metadata.ContainsKey("c");
                } catch(ArgumentException){return true;} catch(InvalidOperationException){return true;}
            })).Trim();
        }
        internal static LyricHit Find(LyricTrack wanted,Func<string,string> get,bool full=false,bool explicitMetadata=false,
            Func<LyricHit,bool> verifyRelease=null,Action unresolvedQuery=null)
        {
            string input=explicitMetadata?"title="+LyricProviders.E(wanted.CleanTitle)+"&artist="+LyricProviders.E(wanted.CleanArtist)
                +"&album="+LyricProviders.E(wanted.Album)+"&duration="+Math.Round(wanted.Duration).ToString(CultureInfo.InvariantCulture)
                :"Q="+LyricProviders.E(wanted.CleanArtist+" "+wanted.CleanTitle);
            string body=get("https://api.liriqo-alfarrizi.my.id/v1/lyrics?"+(full?"full":"fast")+"=1&"+input);
            if(String.IsNullOrWhiteSpace(body))return null;
            Row data;
            try{data=new JavaScriptSerializer().Deserialize<Row>(body);}
            catch(ArgumentException){throw new FormatException("Unreadable LiriQo response.");}
            catch(InvalidOperationException){throw new FormatException("Unreadable LiriQo response.");}
            object meta;
            if(data!=null && data.ContainsKey("error") && data["error"]!=null){
                if(Text(data,"error").StartsWith("Could not resolve videoId",StringComparison.OrdinalIgnoreCase)){
                    if(unresolvedQuery!=null)unresolvedQuery();
                    return null;
                }
                throw new InvalidOperationException("Lyrics service returned an error.");
            }
            if(data==null || !data.TryGetValue("metadata",out meta) || !(meta is Row))return null;
            var resolved=Identity((Row)meta);
            if(LyricMatch.Score(wanted,resolved)<0)return null;
            object primary;
            var rows=Rows(data,"tracks").ToList();
            if(data.TryGetValue("primary",out primary) && primary is Row)rows.Add((Row)primary);
            var hits=new List<LyricHit>();
            foreach(var row in rows){
                string recordingId=Text((Row)meta,"isrc"),rowId=Text(row,"isrc");
                if(recordingId.Length>0 && rowId.Length>0 && !String.Equals(recordingId,rowId,StringComparison.OrdinalIgnoreCase))continue;
                var identity=Identity(row);
                // Explicit inputs can be echoed in metadata; require independent upstream row data.
                if(explicitMetadata && (identity.Title.Length==0 || identity.Artist.Length==0 ||
                    (wanted.Duration>0 && identity.Duration<=0) ||
                    (wanted.Duration<=0 && (wanted.AlbumKey.Length==0 || wanted.AlbumKey!=identity.AlbumKey))))continue;
                // Skip partially attributed or conflicting provider records. Older responses expose only
                // the verified catalog identity for all the tracks in the envelope.
                if(identity.Artist.Length==0 && identity.Title.Length==0)
                    identity=new LyricTrack(resolved.Artist,resolved.Title,identity.Album.Length>0?identity.Album:resolved.Album,
                        identity.Duration>0?identity.Duration:resolved.Duration);
                if(verifyRelease==null && (LyricMatch.Score(wanted,identity)<0 || LyricMatch.Score(resolved,identity)<0))continue;
                string source=Text(row,"upstreamProvider");
                if(source.Length==0)source=Text(row,"provider");
                string timed=TimedText(row,identity.Duration);
                string plain=PlainText(Text(row,"plain"));
                if(timed.Length==0 && String.IsNullOrWhiteSpace(plain))continue;
                var hit=new LyricHit{Artist=identity.Artist,Title=identity.Title,Album=identity.Album,
                    Duration=identity.Duration,Id=Text(data,"videoId"),Source=source.Length==0?"LiriQo":"LiriQo · "+source,
                    Synced=timed,Plain=plain};
                if(verifyRelease==null || verifyRelease(hit))hits.Add(hit);
            }
            Func<LyricHit,LyricTrack> recording=h=>verifyRelease==null?h.Track:LyricSpotifyRelease.Identity(h);
            var best=LyricMatch.Best(wanted,hits,recording);
            if(best==null)return null;
            return hits.Where(h=>h==best || LyricMatch.EquivalentRecording(recording(best),recording(h)))
                .OrderByDescending(h=>!String.IsNullOrEmpty(h.Synced)).ThenByDescending(h=>LyricMatch.Score(wanted,recording(h))).First();
        }
    }
}
