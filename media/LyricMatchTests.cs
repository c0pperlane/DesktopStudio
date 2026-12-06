using System;

namespace DesktopStudio.Media
{
    internal static class LyricMatchTests
    {
        static void Check(bool condition, string detail)
        {
            if (!condition) throw new InvalidOperationException("Lyric verification: "+detail);
        }

        static LyricTrack Track(string artist, string title, string album = "", double seconds = 0)
        {
            return new LyricTrack(artist,title,album,seconds);
        }

        static LyricTrack Best(LyricTrack wanted, params LyricTrack[] candidates)
        {
            return LyricMatch.Best(wanted,candidates,x=>x);
        }

        public static void Run()
        {
            var song = Track("Caramella Girls","Caramelldansen");
            var original = Track("Caramella Girls","Caramelldansen","A",175);
            var reissue = Track("Caramella Girls","Caramelldansen","B",175);
            var rounded = Track("Caramella Girls","Caramelldansen","C",177);
            var longer = Track("Caramella Girls","Caramelldansen","D",210);
            var longest = Track("Caramella Girls","Caramelldansen","E",264);
            Check(Best(song,original)==original,"unique full credit without timeline");
            Check(Best(song,reissue,original)==reissue,"equivalent release duplicates");
            Check(Best(song,song,original,longer,longest)==null,"conflicting recording lengths without a timeline");
            Check(Best(song,longest,longer,original,song)==null,"ambiguity is independent of response order");
            Check(Best(Track(song.Artist,song.Title,"",175),longest,longer,rounded,original)==original,
                "prefer exact timeline among multiple releases");
            Check(Best(Track(song.Artist,song.Title,"B"),longest,original,reissue)==reissue,
                "album identifies a release without timeline");
            Check(Best(Track(song.Artist,song.Title,"A",175),reissue,rounded,original)==original,
                "album and timeline identify a release");
            Check(Best(song,Track("Caramell","Caramelldansen"),Track("Caramella Girls","Caramelldansen 2"))==null,
                "main artist and complete title required");

            foreach (string edition in new[]{"Live","Acoustic","DJ Red Remix","Radio Edit","Sped Up","Instrumental",
                                               "English Version","Clean","Cover"})
                Check(Best(original,Track(song.Artist,song.Title+" ("+edition+")","A",175))==null,"reject "+edition);
            Check(Best(original,Track(song.Artist,"Caramelldansen","Live at Stockholm",175))==null,"conflicting live album");
            foreach (string remaster in new[]{" - Remastered 2011"," (2009 Remaster)"," [Remastered]"," - 2015 Digital Remaster"," (Remastered Version)"})
            {
                var remastered = Track(song.Artist,song.Title+remaster,"A",175);
                Check(remastered.CleanTitle==song.Title && Best(Track(song.Artist,song.Title+remaster,"A",176),original)==original &&
                      Best(original,remastered)==remastered,"remaster "+remaster);
            }
            Check(Best(Track(song.Artist,song.Title,"A (Remastered)",175),original)==original,"remastered album name");
            Check(Best(Track(song.Artist,song.Title+" - Remastered 2011","A",200),original)==null,"remaster still needs a matching duration");
            Check(Track("A","Song - Live").StudioVersion.Title=="Song" && Track("A","Song (Live at Wembley)").StudioVersion.Title=="Song" &&
                  Track("A","Song","Live at Wembley").StudioVersion.Title=="Song" && Track("A","Song").StudioVersion==null &&
                  Track("A","Song (Acoustic Version)").StudioVersion.Title=="Song","studio version of live and acoustic editions");
            Check(Best(original,Track(song.Artist,song.Title,"A",190))==null,"duration conflicts despite exact album");
            Check(Best(song,Track("Unknown artist",song.Title),Track("",song.Title))==null,"missing metadata on response");
            Check(Best(Track("",""),original)==null,"empty query cannot match");

            var video = Track("Caramella Girls - Topic","Caramella Girls – Caramelldansen (Official Music Video)");
            Check(video.CleanArtist==song.Artist && video.CleanTitle==song.Title && Best(video,original)==original,
                "authoritative channel metadata and video packaging");
            Check(Best(Track("CaramellaGirlsVEVO","Caramelldansen [Official Audio]"),original)==original,
                "concatenated VEVO channel");
            Check(Best(Track("Fan channel","Caramella Girls – Caramelldansen (Official Audio)"),original)==null,
                "uploader mismatch cannot manufacture a credit");
            Check(Best(Track("","Caramella Girls – Caramelldansen"),original)==null &&
                  Best(Track("","Caramella Girls – Caramelldansen","",175),original)==original,
                "artist inferred from a display title needs independent evidence");
            Check(Best(original,Track("","Caramella Girls – Caramelldansen","A",175))==null,
                "catalog cannot invent its own artist credit");
            Check(Best(original,Track(song.Artist,song.Title+" (Live) [Official Video]","A",175))==null,
                "video label stripping retains version qualifiers");

            var guest = Track("Performer feat. Guest","Tune","Release",132);
            var guestInTitle = Track("Performer","Tune (ft. Guest)","Release",132);
            Check(Best(guest,guestInTitle)==guestInTitle,"featured credit can move between provider fields");
            Check(Best(guest,Track("Performer","Tune (feat. Someone Else)","Release",132))==null,"contradictory guest");
            Check(Best(Track("Performer","Tune (ft. Guest)"),Track("Performer","Tune"))==null,
                "missing guest needs release and timeline evidence");
            Check(Best(guest,Track("Guest feat. Performer","Tune","Release",132))==null,"featured artist cannot replace lead");

            Check(Best(Track("Beyoncé","Déjà vu"),Track("Beyonce","Deja Vu"))!=null,"accent variants");
            Check(Best(Track("Earth, Wind & Fire","Can’t Hide Love"),Track("Earth Wind and Fire","Can't Hide Love"))!=null,
                "punctuation without discarding artist words");
            Check(Best(Track("作曲家","青い空"),Track("作曲家","青い空"))!=null,"Unicode titles");
            Check(Best(Track("作曲家","か"),Track("作曲家","が"))==null,"retain Japanese voicing marks");
            Check(Best(Track("Svevo","Track"),Track("S","Track"))==null,"ordinary artist name ending in vevo");
            Check(Best(Track("!!!","Song"),Track("!!!","Song"))!=null,"punctuation-only artist name");
            Check(Best(song,Track("bad\ud800","Caramelldansen"),original)==original,"bad catalog Unicode cannot interrupt fallbacks");
            Check(Best(Track("A B","Track"),Track("AB","Track"))==null,"word boundaries do not collapse on real artist names");
            Check(Best(Track("A","Part 2"),Track("A","Part 20"))==null,"no substring matching");
            Check(Best(Track("A","#1"),Track("A","1"))==null,"meaningful symbols are preserved");
        }
    }
}
