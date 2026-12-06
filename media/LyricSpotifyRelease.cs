using System;
using System.Collections.Generic;
using System.Linq;
using System.Text.RegularExpressions;

namespace DesktopStudio.Media
{
    // Some Spotify sessions report a shorter seekable window than the released recording.
    // Keep the player clock intact. Only a corroborated release can identify lyrics on this path.
    static class LyricSpotifyRelease
    {
        static string Album(string name)
        {
            return Regex.Replace(name,@"\s+-\s+(Single|EP)$","",RegexOptions.IgnoreCase|RegexOptions.CultureInvariant).Trim();
        }

        static string[] Credits(string artists)
        {
            return Regex.Split(artists,@"\s+&\s+|,\s+|;\s+").Select(LyricTrack.Key).ToArray();
        }

        static bool SameRelease(LyricTrack wanted,LyricHit entry)
        {
            long id;
            if(entry==null || !Int64.TryParse(entry.Id,out id) || id<=0 || wanted.InferredArtist ||
                wanted.ArtistKey.Length==0 || wanted.AlbumKey.Length==0 || entry.Duration<=0)return false;
            var apple=entry.Track;
            if(wanted.TitleKey!=apple.TitleKey || wanted.Features!=apple.Features ||
                LyricTrack.Key(Album(wanted.Album))!=LyricTrack.Key(Album(entry.Album)))return false;
            var participant=Credits(wanted.CleanArtist);
            var catalog=Credits(apple.CleanArtist);
            return participant.SequenceEqual(catalog) || (participant.Length==1 && participant[0]==catalog[0]);
        }

        static bool CorroboratesDuration(double reported,double catalog)
        {
            // Whole-second catalog lengths cannot supply this fingerprint. Both durations must
            // agree at millisecond precision after removing a whole number of seconds.
            double ms=reported*1000;
            if(reported<=0 || Math.Abs(ms-Math.Round(ms/1000)*1000)<3)return false;
            double delta=catalog-reported,trim=Math.Round(delta);
            return trim>=1 && trim<=18 && Math.Abs(delta-trim)<=.0011;
        }

        internal static LyricHit Find(LyricTrack wanted,IEnumerable<LyricHit> rows)
        {
            var releases=rows.Where(h=>SameRelease(wanted,h)).ToList();
            if(releases.Count==0)return null;
            var anchor=releases.FirstOrDefault(h=>CorroboratesDuration(wanted.Duration,h.Duration));
            if(anchor==null)return null;
            // Regional encodes of the same recording can differ by a few milliseconds.
            // The anchor itself must still match the fractional window at millisecond precision.
            return releases.All(h=>Math.Abs(anchor.Duration-h.Duration)<=.05 &&
                Credits(anchor.Artist).SequenceEqual(Credits(h.Artist)))?anchor:null;
        }

        // When no catalog release can corroborate a shortened Spotify window (the public Apple search
        // does not list every song), accept timed lyrics for the same named release whose catalog
        // length is up to 18 s longer, provided every timed line falls inside the window Spotify plays.
        internal static bool Window(LyricTrack wanted,LyricHit hit)
        {
            if(hit==null || wanted.Duration<=0 || String.IsNullOrWhiteSpace(hit.Synced))return false;
            // Only a millisecond-precise player length is Spotify's own timeline; whole seconds are not.
            double ms=wanted.Duration*1000;
            if(Math.Abs(ms-Math.Round(ms/1000)*1000)<3)return false;
            if(hit.Duration>0){
                double extra=hit.Duration-wanted.Duration;
                if(extra<-4 || extra>18.5)return false;
            }
            var song=hit.Track;
            if(wanted.AlbumKey.Length==0 || song.AlbumKey.Length==0 ||
                LyricMatch.Score(new LyricTrack(wanted.Artist,wanted.Title,wanted.Album,0),song)<0)return false;
            var cues=Lyrics.Parse(hit.Synced,hit.Source).Cues.Where(c=>!String.IsNullOrWhiteSpace(c.Line)).ToList();
            return cues.Count>0 && cues[cues.Count-1].At<=wanted.Duration+.5;
        }

        internal static LyricTrack Identity(LyricHit release)
        {
            return new LyricTrack(String.Join(" & ",Credits(release.Artist)),release.Title,Album(release.Album),release.Duration);
        }

        internal static bool Matches(LyricTrack wanted,LyricHit release,LyricHit lyrics)
        {
            if(!SameRelease(wanted,release) || !CorroboratesDuration(wanted.Duration,release.Duration) ||
                lyrics.Duration<=0 || String.IsNullOrWhiteSpace(lyrics.Album))return false;
            var song=Identity(release);
            var candidate=Identity(lyrics);
            return song.AlbumKey==candidate.AlbumKey && song.ArtistKey==candidate.ArtistKey && LyricMatch.Score(song,candidate)>=0;
        }
    }
}
