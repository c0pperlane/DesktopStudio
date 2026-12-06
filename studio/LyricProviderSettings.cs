using System;
using System.Collections;
using System.Collections.Generic;
using System.Linq;
using Json=System.Collections.Generic.Dictionary<string,object>;

namespace DesktopStudio
{
    // The online lyric services Media.exe may send the playing track's artist, title, album and length
    // to. Stored as the profile's "lyricProviders" array; the runtime forwards it to Media.exe in
    // demand.json (media\LyricProviders.cs, LyricProviderChoice). Without the key every service is used;
    // once the user changes a service the full explicit list is stored and kept.
    internal static class LyricProviderSettings
    {
        internal sealed class Service
        {
            internal readonly string Id,Label,Hosts;
            internal Service(string id,string label,string hosts){Id=id;Label=label;Hosts=hosts;}
        }
        internal static readonly Service[] Services={
            new Service("lrclib","LRCLIB","lrclib.net, an open community lyrics database"),
            new Service("netease","NetEase Cloud Music","music.163.com (word-timed where available)"),
            new Service("qqmusic","QQ Music","c.y.qq.com"),
            new Service("kugou","Kugou","lyrics.kugou.com (word-timed KRC)"),
            new Service("amll","Apple Music catalog and AMLL lyrics","itunes.apple.com and raw.githubusercontent.com (amll-ttml-db)"),
            new Service("lyricsovh","lyrics.ovh","api.lyrics.ovh, untimed text used only when no other service has lyrics"),
            new Service("liriqo","LiriQo gateway","api.liriqo-alfarrizi.my.id, a personally run gateway that forwards the query to further services such as Musixmatch, QQ Music and YouTube Music")};
        internal static readonly string[] Defaults=Services.Select(s=>s.Id).ToArray();
        // Before "lyricProvidersKnown" was stored next to the list, these were the only services.
        internal static readonly string[] OriginalIds={"lrclib","netease","kugou","amll","liriqo"};

        internal static List<string> Chosen(Json layout)
        {
            object raw;
            if(layout==null || !layout.TryGetValue("lyricProviders",out raw) || !(raw is IEnumerable) || raw is string)return new List<string>(Defaults);
            var ids=Services.Select(s=>s.Id).ToList();
            var chosen=((IEnumerable)raw).Cast<object>().Select(o=>Convert.ToString(o)).Where(ids.Contains).Distinct().ToList();
            // One-time migration (same rule as media\LyricProviders.cs): a service that did not exist when the list
            // was saved is on; Set then stores it with the list. One turned off after it became known stays off.
            object knownRaw;
            var known=layout.TryGetValue("lyricProvidersKnown",out knownRaw) && knownRaw is IEnumerable && !(knownRaw is string)
                ? ((IEnumerable)knownRaw).Cast<object>().Select(o=>Convert.ToString(o)).ToList() : OriginalIds.ToList();
            foreach(var id in ids)if(!known.Contains(id) && !chosen.Contains(id))chosen.Add(id);
            return Services.Select(s=>s.Id).Where(chosen.Contains).ToList();
        }
        internal static void Set(Json layout,string id,bool on)
        {
            var chosen=Chosen(layout);
            chosen.Remove(id);
            if(on)chosen.Add(id);
            // Keep the documented order so the profile stays stable.
            layout["lyricProviders"]=Services.Select(s=>s.Id).Where(chosen.Contains).Cast<object>().ToArray();
            layout["lyricProvidersKnown"]=Services.Select(s=>s.Id).Cast<object>().ToArray();
        }
        internal static string Summary(Json layout)
        {
            var on=Services.Where(s=>Chosen(layout).Contains(s.Id)).Select(s=>s.Label).ToList();
            return on.Count==0?"No online lyric service is turned on; only imported and cached lyrics are shown."
                :"Artist, title, album and length of the playing track are sent to: "+String.Join(", ",on)+".";
        }

        internal static void Test()
        {
            var layout=new Json();
            if(!Chosen(layout).SequenceEqual(Services.Select(x=>x.Id)))throw new Exception("Every lyric service is used by default.");
            if(Services.Any(x=>!Summary(layout).Contains(x.Label)))throw new Exception("The default summary must name every service that receives the track.");
            // Turning one service off stores an explicit list, which is then kept.
            Set(layout,"kugou",false);
            var parsed=Format.Parse(Format.JsonText(WithPreset(layout)));
            if(Chosen(parsed).Contains("kugou") || Chosen(parsed).Count!=Services.Length-1)throw new Exception("An explicit choice must round-trip through the profile.");
            if(Summary(parsed).Contains("Kugou") || !Summary(parsed).Contains("LRCLIB"))throw new Exception("The summary must list the services that are on.");
            foreach(var x in Services)Set(parsed,x.Id,false);
            Set(parsed,"netease",true);Set(parsed,"liriqo",true);
            parsed=Format.Parse(Format.JsonText(WithPreset(parsed)));
            if(!Chosen(parsed).SequenceEqual(new[]{"netease","liriqo"}))throw new Exception("Lyric service choices must round-trip through the profile.");
            Set(parsed,"netease",false);Set(parsed,"liriqo",false);
            // The user's list saved before QQ Music and lyrics.ovh existed gains both, once.
            var old=new Json{{"lyricProviders",new object[]{"lrclib","netease","kugou","amll","liriqo"}}};
            if(!Chosen(old).Contains("qqmusic") || !Chosen(old).Contains("lyricsovh") || Chosen(old).Count!=Services.Length)
                throw new Exception("Services added since the list was saved must be switched on.");
            Set(old,"qqmusic",false);
            old=Format.Parse(Format.JsonText(WithPreset(old)));
            if(Chosen(old).Contains("qqmusic") || !Chosen(old).Contains("lyricsovh"))throw new Exception("A service turned off after it became known must stay off.");
            if(Chosen(parsed).Count!=0 || !Summary(parsed).StartsWith("No online",StringComparison.Ordinal))throw new Exception("All services can be turned off.");
        }
        static Json WithPreset(Json extra)
        {
            var layout=Format.Preset(Format.Presets[0]);
            foreach(var item in extra)layout[item.Key]=item.Value;
            return layout;
        }
    }

    internal sealed partial class Editor
    {
        // Shown under "Look up online lyrics": which services receive the track; all are on until the user changes one.
        void LyricProviderChoices()
        {
            if(!Format.B(layout,"onlineLyrics",true))return;
            Explain(LyricProviderSettings.Summary(layout));
            var chosen=LyricProviderSettings.Chosen(layout);
            foreach(var service in LyricProviderSettings.Services){
                var s=service;
                Check(s.Label,chosen.Contains(s.Id),v=>Change(()=>LyricProviderSettings.Set(layout,s.Id,v),
                    v?"Lyrics are also looked up with "+s.Label+".":"Lyrics are no longer looked up with "+s.Label+"."));
                Explain(s.Hosts);
            }
        }
    }
}
