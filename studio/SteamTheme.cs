using System;
using System.Collections.Generic;
using System.Globalization;
using System.IO;
using System.Linq;
using System.Text;
using System.Text.RegularExpressions;
using System.Web.Script.Serialization;
using Json=System.Collections.Generic.Dictionary<string,object>;

namespace DesktopStudio
{
    // The Steam client theme, written as a Millennium skin (github.com/SteamClientHomebrew/Millennium).
    //
    //  <Steam>\millennium\themes\DesktopStudio\   (or <Steam>\steamui\skins\DesktopStudio\ on earlier Millennium)
    //    skin.json                  UseDefaultPatches, RootColors = colors.css, generator marker
    //    colors.css                 the only file that depends on the palette: :root { --ds-*: … }
    //    *.custom.css               fixed rules that @import colors.css and use only var(--ds-*)
    //    *.custom.js                re-reads colors.css every two seconds and swaps it in, so an open
    //                               Steam follows a palette change without a restart or theme re-select
    //
    // AppThemes.Sync writes it while {"appThemes":{"steam":true}}; turning it off or
    // Studio.exe --app-themes-revert-all deletes the folder (only when skin.json carries our marker).
    internal static class SteamTheme
    {
        internal const string ColorsFile="colors.css";
        // Millennium's default patches (UseDefaultPatches) load these files into the matching Steam windows.
        internal static readonly string[] Targets={"libraryroot","bigpicture","friends"};

        static System.Windows.Media.Color Color(string hex)
        {
            try{return (System.Windows.Media.Color)System.Windows.Media.ColorConverter.ConvertFromString(hex);}
            catch(FormatException){return System.Windows.Media.Colors.Gray;}
        }
        static string Hex(System.Windows.Media.Color c){return String.Format("#{0:X2}{1:X2}{2:X2}",c.R,c.G,c.B);}
        static string Mix(string a,string b,double t)
        {
            var x=Color(a);var y=Color(b);
            Func<byte,byte,byte> m=(p,q)=>(byte)Math.Round(p+(q-p)*t);
            return Hex(System.Windows.Media.Color.FromRgb(m(x.R,y.R),m(x.G,y.G),m(x.B,y.B)));
        }
        static string Rgba(string hex,double alpha)
        {
            var c=Color(hex);
            return String.Format(CultureInfo.InvariantCulture,"rgba({0}, {1}, {2}, {3:0.###})",c.R,c.G,c.B,alpha);
        }
        internal static double Luminance(string hex)
        {
            var c=Color(hex);
            Func<byte,double> ch=v=>{double s=v/255.0;return s<=.03928?s/12.92:Math.Pow((s+.055)/1.055,2.4);};
            return .2126*ch(c.R)+.7152*ch(c.G)+.0722*ch(c.B);
        }
        internal static bool IsLight(Json theme){return Luminance(Format.S(theme,"background","#161616"))>.4;}
        // A font family safe to put inside CSS quotes.
        static string SafeFont(string font)
        {
            string clean=Regex.Replace(font??"","[^\\p{L}\\p{M}\\p{N} ._-]","").Trim();
            return clean.Length==0?"Segoe UI":clean;
        }

        // The palette as CSS variables. This is the file rewritten on every appearance change.
        internal static string Colors(Json theme)
        {
            string back=Format.S(theme,"background","#161616"),panel=Format.S(theme,"panel","#202020"),text=Format.S(theme,"text","#F2F2F2"),
                muted=Format.S(theme,"muted","#B7B7B7"),border=Format.S(theme,"border","#454545"),accent=Format.S(theme,"accent","#CECECE"),
                accent2=Format.S(theme,"accent2",accent),finish=Format.S(theme,"finish","soft");
            bool light=IsLight(theme);
            string edge=light?"#FFFFFF":"#000000";
            int radius=Math.Max(0,Math.Min(24,Format.N(theme,"radius",15)));
            int opacity=Math.Max(0,Math.Min(100,Format.N(theme,"backgroundOpacity",100)));
            bool glass=finish=="glass",blur=Format.B(theme,"backdropBlur",false) || glass;
            // Steam windows are opaque, so the backdrop only shows on popups and overlays; keep them readable.
            double alpha=Math.Max(.55,Math.Min(1,(glass && opacity==100?82:opacity)/100.0));
            Func<int,string> px=n=>n.ToString(CultureInfo.InvariantCulture)+"px";
            var vars=new List<KeyValuePair<string,string>>();
            Action<string,string> v=(k,x)=>vars.Add(new KeyValuePair<string,string>(k,x));
            v("ds-scheme",light?"light":"dark");
            v("ds-background",back);v("ds-panel",panel);v("ds-text",text);v("ds-muted",muted);v("ds-border",border);
            v("ds-accent",accent);v("ds-accent2",accent2);
            v("ds-deep",Mix(back,edge,.25));v("ds-mid",Mix(back,panel,.5));v("ds-raised",Mix(panel,text,.06));
            v("ds-text-soft",Mix(text,back,.2));v("ds-faint",Mix(muted,back,.45));
            v("ds-accent-hover",Mix(accent,text,.2));v("ds-accent-pressed",Mix(accent,back,.2));
            v("ds-on-accent",Luminance(accent)>.4?"#111111":"#FFFFFF");
            v("ds-hover",Rgba(text,.07));v("ds-selected",Rgba(text,.12));v("ds-border-soft",Rgba(border,.6));
            v("ds-surface",Rgba(panel,alpha));v("ds-surface-deep",Rgba(Mix(back,edge,.25),alpha));
            v("ds-backdrop",blur?"blur(24px) saturate(1.3)":"none");
            v("ds-radius",px(radius));v("ds-radius-small",px(Math.Min(8,(radius+2)/3)));v("ds-radius-large",px(Math.Min(32,radius+radius/2)));
            v("ds-font","\""+SafeFont(Format.S(theme,"font","Segoe UI"))+"\", \"Segoe UI Variable Text\", \"Segoe UI\", \"Motiva Sans\", sans-serif");
            var css=new StringBuilder();
            css.AppendLine("/* Desktop Studio · generated from your appearance and rewritten when it changes. Do not edit. */");
            css.AppendLine(":root {");
            foreach(var item in vars)css.AppendLine("  --"+item.Key+": "+item.Value+";");
            css.AppendLine("}");
            return css.ToString();
        }

        // Fixed rules: Steam's own design tokens and a few stable class names, all pointing at --ds-*.
        static string Rules(string target)
        {
            var css=new StringBuilder();
            css.AppendLine("/* Desktop Studio · Steam theme. Colours come from colors.css, which Desktop Studio rewrites. */");
            css.AppendLine("@import url(\""+ColorsFile+"\");");
            css.AppendLine(@":root {
  color-scheme: var(--ds-scheme);
  --gpColor-Blue: var(--ds-accent);
  --gpColor-BlueHi: var(--ds-accent-hover);
  --gpColor-Green: var(--ds-accent2);
  --gpColor-GreenHi: var(--ds-accent2);
  --gpSystemLightestGrey: var(--ds-text);
  --gpSystemLighterGrey: var(--ds-text-soft);
  --gpSystemLightGrey: var(--ds-muted);
  --gpSystemGrey: var(--ds-faint);
  --gpSystemDarkGrey: var(--ds-raised);
  --gpSystemDarkerGrey: var(--ds-panel);
  --gpSystemDarkestGrey: var(--ds-background);
  --gpStoreLightGrey: var(--ds-muted);
  --gpStoreGrey: var(--ds-raised);
  --gpStoreDarkGrey: var(--ds-panel);
  --gpStoreDarkerGrey: var(--ds-mid);
  --gpStoreDarkestGrey: var(--ds-deep);
  --gpBackground-LightSofter: var(--ds-hover);
  --gpBackground-Neutral-LightSoft: var(--ds-hover);
  --gpCorner-Small: var(--ds-radius-small);
  --gpCorner-Medium: var(--ds-radius);
  --gpCorner-Large: var(--ds-radius-large);
}
html, body { font-family: var(--ds-font) !important; }
body { background-color: var(--ds-background); color: var(--ds-text); }
::selection { background: var(--ds-accent); color: var(--ds-on-accent); }
::-webkit-scrollbar-thumb { background-color: var(--ds-border) !important; border-radius: var(--ds-radius-small) !important; }
::-webkit-scrollbar-track { background-color: transparent !important; }
.DialogButton { border-radius: var(--ds-radius-small) !important; }
.DialogButton.Primary, .DialogButton.Focusable.Primary { background: var(--ds-accent) !important; color: var(--ds-on-accent) !important; }
.DialogButton.Primary:hover { background: var(--ds-accent-hover) !important; }
.DialogInput, .DialogDropDown, .DialogTextInputBase { border-radius: var(--ds-radius-small) !important; background-color: var(--ds-mid) !important; color: var(--ds-text) !important; border-color: var(--ds-border-soft) !important; }
.ModalPosition_Content, .DialogContent, .ModalDialogPopup .DialogContent_InnerWidth { border-radius: var(--ds-radius) !important; }
.ModalDialogPopup .DialogContent, [class*=""contextmenu_contextMenu_""], [class*=""dropdowncontextmenu_""] {
  background: var(--ds-surface) !important; color: var(--ds-text) !important;
  backdrop-filter: var(--ds-backdrop); -webkit-backdrop-filter: var(--ds-backdrop);
  border-radius: var(--ds-radius) !important; border: 1px solid var(--ds-border-soft) !important;
}
[class*=""contextmenu_contextMenuItem_""]:hover, [class*=""contextmenu_active_""] { background: var(--ds-hover) !important; }
.FullModalOverlay { backdrop-filter: var(--ds-backdrop); -webkit-backdrop-filter: var(--ds-backdrop); }");
            if(target=="friends")
                css.AppendLine(@".friendsui-container, .friendsui-container .friendlist, .chat_main { background-color: var(--ds-background) !important; color: var(--ds-text) !important; }
.friendsui-container .ChatMessageEntry textarea { border-radius: var(--ds-radius-small) !important; background-color: var(--ds-mid) !important; }");
            return css.ToString();
        }

        // Re-reads colors.css next to this theme's own files and swaps it in when it changed.
        internal const string LiveScript=@"/* Desktop Studio · follows colors.css so Steam restyles as soon as your appearance changes. */
(function () {
  if (window.__desktopStudioSteamLive) return;
  window.__desktopStudioSteamLive = true;
  var folder = '/DesktopStudio/', last = null;
  function base() {
    var nodes = document.querySelectorAll('link[href], script[src]');
    for (var i = 0; i < nodes.length; i++) {
      var url = nodes[i].href || nodes[i].src || '', at = url.indexOf(folder);
      if (at >= 0) return url.substring(0, at + folder.length);
    }
    return null;
  }
  function tick() {
    var root = base();
    if (!root || typeof fetch !== 'function') return;
    fetch(root + 'colors.css?t=' + Date.now(), { cache: 'no-store' })
      .then(function (r) { return r.ok ? r.text() : null; })
      .then(function (text) {
        if (!text || text === last || text.indexOf(':root') < 0) return;
        last = text;
        var style = document.getElementById('desktop-studio-live-colors');
        if (!style) {
          style = document.createElement('style');
          style.id = 'desktop-studio-live-colors';
          (document.head || document.documentElement).appendChild(style);
        }
        style.textContent = text;
      })
      .catch(function () {});
  }
  tick();
  setInterval(tick, 2000);
})();
";

        internal static string SkinJson()
        {
            var skin=new Json{
                {"name","Desktop Studio"},
                {"author","Desktop Studio"},
                {"description","Follows your Desktop Studio appearance: colours, accent, font, corners, light or dark, and backdrop. Desktop Studio rewrites it when your appearance changes."},
                {"version","1.0.0"},
                {"tags",new[]{"Desktop Studio","Generated"}},
                {"header_image",""},
                {"splash_image",""},
                {"github",new Json{{"owner",""},{"repo_name",""}}},
                {"RootColors",ColorsFile},
                {"UseDefaultPatches",true},
                {"generator",AppThemeConsent.SteamMarker}};
            return new JavaScriptSerializer().Serialize(skin);
        }

        // Every file of the skin, the palette file last so a watcher never sees new colours with old rules.
        internal static List<KeyValuePair<string,string>> Files(Json theme)
        {
            var files=new List<KeyValuePair<string,string>>();
            files.Add(new KeyValuePair<string,string>("skin.json",SkinJson()));
            foreach(var t in Targets){
                files.Add(new KeyValuePair<string,string>(t+".custom.css",Rules(t)));
                files.Add(new KeyValuePair<string,string>(t+".custom.js",LiveScript));
            }
            files.Add(new KeyValuePair<string,string>(ColorsFile,Colors(theme)));
            return files;
        }

        // A DesktopStudio folder that Desktop Studio wrote (skin.json carries the marker), or none yet.
        internal static bool Owned(string folder)
        {
            try{
                if(!Directory.Exists(folder))return true;
                string skin=Path.Combine(folder,"skin.json");
                return !File.Exists(skin) ? !Directory.EnumerateFileSystemEntries(folder).Any() : File.ReadAllText(skin).Contains(AppThemeConsent.SteamMarker);
            }catch(IOException){return false;}catch(UnauthorizedAccessException){return false;}
        }
        // Writes (on) or removes (off) the skin in every Millennium themes folder. Returns a note or null.
        internal static string Sync(Json layout,bool on,Func<string,string,bool> write)
        {
            string steam=AppThemeConsent.SteamRoot();
            if(steam==null)return null;
            var theme=Format.EffectiveTheme(layout,null);
            bool any=false;
            foreach(var root in AppThemeConsent.SteamSkinFolders(steam)){
                string folder=Path.Combine(root,AppThemeConsent.SteamSkinName);
                try{
                    if(!Owned(folder))continue;
                    if(on){
                        if(!AppThemeConsent.Millennium(steam))continue;
                        foreach(var f in Files(theme))write(Path.Combine(folder,f.Key),f.Value);
                        any=true;
                    }else if(Directory.Exists(folder))Directory.Delete(folder,true);
                }catch(IOException){}catch(UnauthorizedAccessException){}
            }
            return any?"Steam (Millennium)":null;
        }
        internal static List<string> Remove()
        {
            var notes=new List<string>();
            string steam=AppThemeConsent.SteamRoot();
            foreach(var root in AppThemeConsent.SteamSkinFolders(steam)){
                string folder=Path.Combine(root,AppThemeConsent.SteamSkinName);
                try{
                    if(Directory.Exists(folder) && Owned(folder)){Directory.Delete(folder,true);notes.Add("removed the Steam theme from "+root);}
                }catch(IOException){}catch(UnauthorizedAccessException){}
            }
            return notes;
        }

        internal static void Test()
        {
            string root=Path.Combine(Path.GetTempPath(),"DesktopStudio-SteamTheme-"+Guid.NewGuid().ToString("N"));
            var saved=AppThemeConsent.SteamLocator;
            try{
                string steam=Path.Combine(root,"Steam"),appData=Path.Combine(root,"Roaming"),local=Path.Combine(root,"Local"),home=Path.Combine(root,"Home");
                Directory.CreateDirectory(steam);Directory.CreateDirectory(appData);Directory.CreateDirectory(local);Directory.CreateDirectory(home);
                File.WriteAllText(Path.Combine(steam,"steam.exe"),"");
                AppThemeConsent.SteamLocator=()=>steam;
                var layout=Format.Preset(Format.Presets[0]);
                string folder=Path.Combine(steam,"millennium","themes",AppThemeConsent.SteamSkinName);
                // Off by default, never "already in place", and Validate accepts the setting.
                if(AppThemeConsent.Enabled(layout,"steam",appData,home))throw new Exception("The Steam theme must be off for a new profile.");
                layout["appThemes"]=new Json{{"steam",true}};
                AppThemes.Validate(layout);
                // Steam without Millennium: nothing is written and the reason is given.
                if(AppThemeConsent.SteamUnavailable()!="Needs Millennium")throw new Exception("Steam without Millennium must say Millennium is needed.");
                AppThemes.Sync(layout,appData,local,home,false);
                if(Directory.Exists(Path.Combine(steam,"millennium")) || Directory.Exists(Path.Combine(steam,"steamui","skins",AppThemeConsent.SteamSkinName)))
                    throw new Exception("Without Millennium, nothing may be written into Steam.");
                // Current Millennium layout.
                Directory.CreateDirectory(Path.Combine(steam,"millennium","themes"));
                File.WriteAllText(Path.Combine(steam,"wsock32.dll"),"");
                if(AppThemeConsent.SteamUnavailable()!=null)throw new Exception("Steam with Millennium must be available.");
                AppThemes.Sync(layout,appData,local,home,false);
                var theme=Format.EffectiveTheme(layout,null);
                string colors=File.ReadAllText(Path.Combine(folder,ColorsFile));
                if(!colors.Contains("--ds-accent: "+Format.S(theme,"accent")+";") || !colors.Contains("--ds-font: \""+SafeFont(Format.S(theme,"font"))+"\"") ||
                   !colors.Contains("--ds-radius: ") || !colors.Contains("--ds-scheme: "+(IsLight(theme)?"light":"dark")))
                    throw new Exception("colors.css must carry the accent, font, radius and scheme.");
                var skin=new JavaScriptSerializer().Deserialize<Json>(File.ReadAllText(Path.Combine(folder,"skin.json")));
                if((string)skin["name"]!="Desktop Studio" || (string)skin["RootColors"]!=ColorsFile || !(bool)skin["UseDefaultPatches"] || (string)skin["generator"]!=AppThemeConsent.SteamMarker)
                    throw new Exception("skin.json must name the theme, its colours file and the default patches.");
                foreach(var t in Targets){
                    string css=File.ReadAllText(Path.Combine(folder,t+".custom.css"));
                    if(!css.StartsWith("/*") || !css.Contains("@import url(\""+ColorsFile+"\");") || Regex.IsMatch(css,"#[0-9A-Fa-f]{6}"))
                        throw new Exception(t+".custom.css must import colors.css and hold no colours of its own.");
                    if(!File.ReadAllText(Path.Combine(folder,t+".custom.js")).Contains("colors.css?t="))throw new Exception(t+".custom.js must follow colors.css.");
                }
                // A theme change rewrites colors.css and only colors.css.
                var stamps=Directory.GetFiles(folder).Where(f=>!f.EndsWith(ColorsFile)).ToDictionary(f=>f,f=>File.GetLastWriteTimeUtc(f));
                foreach(var f in stamps.Keys)File.SetLastWriteTimeUtc(f,new DateTime(2000,1,1));
                Format.Theme(layout)["accent"]="#12AB34";Format.Theme(layout)["radius"]=4;Format.Theme(layout)["font"]="Bahnschrift";
                Format.Theme(layout)["background"]="#F4F4F4";Format.Theme(layout)["backdropBlur"]=true;
                AppThemes.Sync(layout,appData,local,home,false);
                colors=File.ReadAllText(Path.Combine(folder,ColorsFile));
                if(!colors.Contains("--ds-accent: #12AB34;") || !colors.Contains("--ds-radius: 4px;") || !colors.Contains("\"Bahnschrift\"") ||
                   !colors.Contains("--ds-scheme: light;") || !colors.Contains("--ds-backdrop: blur("))
                    throw new Exception("colors.css must follow theme and appearance changes.");
                if(stamps.Keys.Any(f=>File.GetLastWriteTimeUtc(f)!=new DateTime(2000,1,1)))throw new Exception("Only colors.css may be rewritten when the palette changes.");
                // A hostile font name cannot break out of the CSS string.
                Format.Theme(layout)["font"]="Evil\"; } body { display:none";
                if(Colors(Format.EffectiveTheme(layout,null)).Contains("display:none") || Colors(Format.EffectiveTheme(layout,null)).Contains("Evil\""))
                    throw new Exception("Font names must be sanitised.");
                Format.Theme(layout)["font"]="Bahnschrift";
                // Earlier Millennium layout is kept up to date too.
                Directory.CreateDirectory(Path.Combine(steam,"steamui","skins"));
                AppThemes.Sync(layout,appData,local,home,false);
                if(!File.Exists(Path.Combine(steam,"steamui","skins",AppThemeConsent.SteamSkinName,ColorsFile)))throw new Exception("steamui\\skins must get the theme too.");
                // A folder of the same name that Desktop Studio did not write is left alone.
                string foreign=Path.Combine(steam,"steamui","skins",AppThemeConsent.SteamSkinName);
                Directory.Delete(foreign,true);Directory.CreateDirectory(foreign);File.WriteAllText(Path.Combine(foreign,"skin.json"),"{\"name\":\"Someone else\"}");
                AppThemes.Sync(layout,appData,local,home,false);
                if(File.Exists(Path.Combine(foreign,ColorsFile)))throw new Exception("Another theme's folder must not be overwritten.");
                // Turning it off removes our folder and keeps the other one.
                ((Json)layout["appThemes"])["steam"]=false;
                AppThemes.Sync(layout,appData,local,home,false);
                if(Directory.Exists(folder) || !File.Exists(Path.Combine(foreign,"skin.json")))throw new Exception("Turning the Steam theme off must remove only its own folder.");
                // Uninstall removes it whatever the profile says.
                ((Json)layout["appThemes"])["steam"]=true;
                AppThemes.Sync(layout,appData,local,home,false);
                AppThemes.RevertAll(appData,local,home,false);
                if(Directory.Exists(folder) || !File.Exists(Path.Combine(foreign,"skin.json")))throw new Exception("Reverting must remove the Steam theme and nothing else.");
                if(AppThemeConsent.Describe("steam").IndexOf("Millennium",StringComparison.Ordinal)<0)throw new Exception("The opt-in text must name Millennium.");
                // No Steam at all.
                AppThemeConsent.SteamLocator=()=>null;
                if(AppThemeConsent.SteamUnavailable()!="Steam not found")throw new Exception("A PC without Steam must say so.");
                AppThemes.Sync(layout,appData,local,home,false);
            }finally{
                AppThemeConsent.SteamLocator=saved;
                try{Directory.Delete(root,true);}catch(IOException){}catch(UnauthorizedAccessException){}
            }
        }
    }
}
