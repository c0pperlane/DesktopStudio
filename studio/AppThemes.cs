using System;
using System.Collections;
using System.Collections.Generic;
using System.Diagnostics;
using System.Globalization;
using System.IO;
using System.Linq;
using System.Text;
using System.Text.RegularExpressions;
using System.Web.Script.Serialization;
using System.Windows;
using Json=System.Collections.Generic.Dictionary<string,object>;

namespace DesktopStudio
{
    // Themes for other apps drawn from the profile's palette, rewritten whenever it changes:
    //  · Discord through Vencord, Equicord, Equibop, Vesktop or BetterDiscord. Each watches its theme
    //    folder, so an open Discord restyles itself as soon as the file is rewritten.
    //  · Spotify through Spicetify (a color.ini scheme and user.css).
    // Both are opt-in (see AppThemeConsent): nothing in a third-party app is written, enabled or removed
    // until the profile says {"appThemes":{"discord":true}}, except for themes an earlier version
    // already put in place. Studio.exe --app-themes-revert-all removes everything (used by uninstall).
    internal static class AppThemes
    {
        internal const string FileName=AppThemeConsent.DiscordFile;
        internal const string SpicetifyName=AppThemeConsent.SpicetifyName;

        internal static Json Setting(Json layout){object v;return layout.TryGetValue("appThemes",out v)?v as Json:null;}
        // Off unless turned on (or already in place from an earlier version).
        internal static bool Enabled(Json layout,string app){return AppThemeConsent.Enabled(layout,app);}
        internal static bool Enabled(Json layout,string app,string appData,string home){return AppThemeConsent.Enabled(layout,app,appData,home);}

        // Every writer of third-party theme files (Studio's editor, Studio.exe --apply-app-themes started
        // by Addons, and --app-themes-revert-all) runs under this machine-wide lock, one at a time.
        const string LockName=@"Local\DesktopStudio.AppThemes";
        internal static T Locked<T>(Func<T> work)
        {
            using(var gate=new System.Threading.Mutex(false,LockName)){
                bool owned;
                try{owned=gate.WaitOne(TimeSpan.FromSeconds(150));}
                catch(System.Threading.AbandonedMutexException){owned=true;}
                if(!owned)throw new TimeoutException("Another app theme update is still running. Try again shortly.");
                try{return work();}finally{gate.ReleaseMutex();}
            }
        }
        internal static void Validate(Json layout)
        {
            object raw;
            if(!layout.TryGetValue("appThemes",out raw))return;
            var s=raw as Json;
            if(s==null)throw new FormatException("App themes must be an object.");
            foreach(var item in s)
                if(!AppThemeConsent.Apps.Contains(item.Key) || !(item.Value is bool))throw new FormatException("Invalid app theme setting.");
        }

        // A Discord client mod with a theme folder. Known locations first, then any folder in
        // %APPDATA% whose name looks like a client mod and that has a themes folder (the fallback).
        internal sealed class DiscordTarget
        {
            internal string Name,Themes,Settings;bool better;
            internal bool BetterDiscord{get{return better;}}
            internal DiscordTarget(string name,string themes,string settings,bool betterDiscord){Name=name;Themes=themes;Settings=settings;better=betterDiscord;}
        }
        static readonly string[][] KnownDiscord=AppThemeConsent.KnownDiscord;
        static readonly Regex ModFolder=AppThemeConsent.ModFolder;

        internal static List<DiscordTarget> FindDiscord(string appData)
        {
            var found=new List<DiscordTarget>();
            var seen=new HashSet<string>(StringComparer.OrdinalIgnoreCase);
            foreach(var k in KnownDiscord){
                string root=Path.Combine(appData,k[1]);
                if(!Directory.Exists(root))continue;
                found.Add(new DiscordTarget(k[0],Path.Combine(root,k[2]),Path.Combine(root,k[3]),k[0]=="BetterDiscord"));
                seen.Add(root);
            }
            try{
                foreach(var dir in Directory.GetDirectories(appData)){
                    if(seen.Contains(dir) || !ModFolder.IsMatch(Path.GetFileName(dir)))continue;
                    string themes=Path.Combine(dir,"themes");
                    if(Directory.Exists(themes))found.Add(new DiscordTarget(Path.GetFileName(dir),themes,null,false));
                }
            }catch(IOException){}catch(UnauthorizedAccessException){}
            return found;
        }

        static string Hex(string hex){return hex.TrimStart('#').ToUpperInvariant();}
        static System.Windows.Media.Color Color(string hex)
        {
            try{return (System.Windows.Media.Color)System.Windows.Media.ColorConverter.ConvertFromString(hex);}
            catch(FormatException){return System.Windows.Media.Colors.Gray;}
        }
        static string Mix(string a,string b,double t)
        {
            var x=Color(a);var y=Color(b);
            Func<byte,byte,byte> m=(p,q)=>(byte)Math.Round(p+(q-p)*t);
            return String.Format("#{0:X2}{1:X2}{2:X2}",m(x.R,y.R),m(x.G,y.G),m(x.B,y.B));
        }
        static string Rgba(string hex,double alpha)
        {
            var c=Color(hex);
            return String.Format(CultureInfo.InvariantCulture,"rgba({0}, {1}, {2}, {3:0.###})",c.R,c.G,c.B,alpha);
        }

        // Discord's colour variables, both the classic names and the 2025 visual-refresh names.
        internal static string DiscordCss(Json theme)
        {
            string back=Format.S(theme,"background","#161616"),panel=Format.S(theme,"panel","#202020"),text=Format.S(theme,"text","#F2F2F2"),
                muted=Format.S(theme,"muted","#B7B7B7"),border=Format.S(theme,"border","#454545"),accent=Format.S(theme,"accent","#CECECE"),
                font=Format.S(theme,"font","Segoe UI").Replace("\"","");
            string deep=Mix(back,"#000000",.25),mid=Mix(back,panel,.5),raised=Mix(panel,text,.05);
            var css=new StringBuilder();
            css.AppendLine("/**");
            css.AppendLine(" * @name Desktop Studio");
            css.AppendLine(" * @author Desktop Studio");
            css.AppendLine(" * @description Follows your Desktop Studio appearance. Rewritten automatically when your colours change.");
            css.AppendLine(" * @version 1.0.0");
            css.AppendLine(" */");
            css.AppendLine(":root, .theme-dark, .theme-light, .theme-darker, .theme-midnight, .visual-refresh {");
            Action<string,string> v=(name,value)=>css.AppendLine("  --"+name+": "+value+" !important;");
            v("background-primary",back);v("background-secondary",mid);v("background-secondary-alt",panel);
            v("background-tertiary",deep);v("background-floating",raised);v("background-nested-floating",raised);
            v("background-mobile-primary",back);v("background-mobile-secondary",mid);
            v("background-base-lowest",deep);v("background-base-lower",back);v("background-base-low",mid);
            v("background-surface-high",panel);v("background-surface-higher",raised);v("background-surface-highest",raised);
            v("bg-base-primary",back);v("bg-base-secondary",mid);v("bg-base-tertiary",deep);
            v("bg-surface-overlay",raised);v("bg-surface-raised",panel);v("bg-overlay-chat",back);
            v("chat-background-default",back);v("channeltextarea-background",panel);v("modal-background",panel);v("modal-footer-background",mid);
            v("home-background",back);v("deprecated-card-bg",panel);
            v("text-normal",text);v("text-default",text);v("text-primary",text);v("header-primary",text);v("text-strong",text);
            v("text-muted",muted);v("text-secondary",muted);v("header-secondary",muted);v("channels-default",muted);
            v("interactive-normal",muted);v("interactive-hover",text);v("interactive-active",text);v("interactive-muted",Mix(muted,back,.45));
            v("text-link",accent);v("brand-500",accent);v("brand-560",Mix(accent,back,.15));v("brand-experiment",accent);
            v("control-brand-foreground",accent);v("control-brand-foreground-new",accent);
            v("background-modifier-hover",Rgba(text,.06));v("background-modifier-active",Rgba(text,.10));
            v("background-modifier-selected",Rgba(text,.12));v("background-modifier-accent",Rgba(border,.6));
            v("border-subtle",Rgba(border,.7));v("border-faint",Rgba(border,.45));v("border-normal",border);
            v("scrollbar-thin-thumb",border);v("scrollbar-auto-thumb",border);v("scrollbar-auto-track","transparent");
            v("font-primary","\""+font+"\", \"gg sans\", \"Segoe UI\", sans-serif");
            v("font-display","\""+font+"\", \"gg sans\", \"Segoe UI\", sans-serif");
            css.AppendLine("}");
            return css.ToString();
        }

        // Spicetify colour scheme "Base" plus a small user.css for the font and corners.
        internal static string SpicetifyColors(Json theme)
        {
            string back=Format.S(theme,"background","#161616"),panel=Format.S(theme,"panel","#202020"),text=Format.S(theme,"text","#F2F2F2"),
                muted=Format.S(theme,"muted","#B7B7B7"),accent=Format.S(theme,"accent","#CECECE"),accent2=Format.S(theme,"accent2","#989898");
            var ini=new StringBuilder();
            ini.AppendLine("; Desktop Studio · rewritten automatically when your colours change");
            ini.AppendLine("[Base]");
            Action<string,string> v=(k,c)=>ini.AppendLine(k+" = "+Hex(c));
            v("text",text);v("subtext",muted);v("main",back);v("main-elevated",Mix(back,panel,.5));v("highlight",Mix(panel,text,.06));
            v("highlight-elevated",Mix(panel,text,.1));v("sidebar",Mix(back,"#000000",.2));v("player",back);v("card",panel);
            v("shadow","#000000");v("selected-row",text);v("button",accent);v("button-active",Mix(accent,text,.25));
            v("button-secondary",muted);v("button-disabled",Mix(muted,back,.5));v("tab-active",panel);
            v("notification",accent2);v("notification-error","#E22134");v("equalizer",accent);v("misc",Mix(muted,back,.3));
            return ini.ToString();
        }
        internal static string SpicetifyCss(Json theme)
        {
            string font=Format.S(theme,"font","Segoe UI").Replace("\"","");
            int radius=Math.Max(0,Math.Min(24,Format.N(theme,"radius",15)));
            return "/* Desktop Studio · rewritten automatically when your colours change */\n"+
                   "body, .encore-text, .main-type-mesto, .main-type-canon { font-family: \""+font+"\", \"Segoe UI\", sans-serif !important; }\n"+
                   ".main-card-card, .main-cardImage-imageWrapper, .Root__nav-bar, .Root__main-view, .Root__right-sidebar > * { border-radius: "+
                   radius.ToString(CultureInfo.InvariantCulture)+"px !important; }\n";
        }

        static bool WriteIfChanged(string file,string text)
        {
            try{if(File.Exists(file) && File.ReadAllText(file)==text)return false;}catch(IOException){}
            Directory.CreateDirectory(Path.GetDirectoryName(file));
            // A unique name per write: two writers never share (or delete) each other's temp file.
            string temp=file+"."+Guid.NewGuid().ToString("N")+".tmp";
            try{
                File.WriteAllText(temp,text,new UTF8Encoding(false));
                if(File.Exists(file))File.Replace(temp,file,null);else File.Move(temp,file);
            }finally{try{if(File.Exists(temp))File.Delete(temp);}catch(IOException){}catch(UnauthorizedAccessException){}}
            return true;
        }

        // Turns the theme on (or off) in the mod's own settings so it applies without a visit to its
        // settings. The mod may save its settings at the same time, so the file is re-read when it
        // changed while the new text was being prepared.
        static void EnableInSettings(DiscordTarget target,bool on)
        {
            if(String.IsNullOrEmpty(target.Settings))return;
            var json=new JavaScriptSerializer();
            for(int attempt=0;attempt<3;attempt++){
                Json settings=null;string before=null;
                try{if(File.Exists(target.Settings)){before=File.ReadAllText(target.Settings);settings=json.Deserialize<Json>(before);}}
                catch(ArgumentException){return;}catch(InvalidOperationException){return;}
                if(settings==null){if(!on)return;settings=new Json();}
                if(target.BetterDiscord){
                    // BetterDiscord keys enabled themes by their @name.
                    object current;bool already=settings.TryGetValue("Desktop Studio",out current) && current is bool && (bool)current;
                    if(on==already)return;
                    if(on)settings["Desktop Studio"]=true;else settings.Remove("Desktop Studio");
                }else{
                    object raw;
                    var list=settings.TryGetValue("enabledThemes",out raw) && raw is IEnumerable && !(raw is string)
                        ?((IEnumerable)raw).OfType<object>().Select(o=>Convert.ToString(o)).ToList():new List<string>();
                    if(list.Contains(FileName)==on)return;
                    if(on)list.Add(FileName);else list.RemoveAll(x=>x==FileName);
                    settings["enabledThemes"]=list.ToArray();
                }
                string now=null;
                try{if(File.Exists(target.Settings))now=File.ReadAllText(target.Settings);}catch(IOException){continue;}
                if(now!=before)continue;
                WriteIfChanged(target.Settings,json.Serialize(settings));
                return;
            }
        }

        internal static string SpicetifyRoot(string appData,string profile){return AppThemeConsent.SpicetifyRoot(appData,profile);}
        internal static string SpicetifyCli(string localAppData)
        {
            string installed=Path.Combine(localAppData,"spicetify","spicetify.exe");
            if(File.Exists(installed))return installed;
            foreach(var dir in (Environment.GetEnvironmentVariable("PATH")??"").Split(';')){
                try{string candidate=Path.Combine(dir.Trim(),"spicetify.exe");if(File.Exists(candidate))return candidate;}
                catch(ArgumentException){}
            }
            return null;
        }

        // Writes or removes the app themes for the current palette. Returns a short summary.
        // On: write and enable. Explicitly off: remove what Desktop Studio wrote. Not set (and not in
        // place from an earlier version): leave the third-party app completely alone.
        internal static string Sync(Json layout,string appData,string localAppData,string profile,bool runCli)
        {
            return Locked(()=>SyncUnlocked(layout,appData,localAppData,profile,runCli));
        }
        static string SyncUnlocked(Json layout,string appData,string localAppData,string profile,bool runCli)
        {
            var theme=Format.EffectiveTheme(layout,null);
            var notes=new List<string>();
            bool discord=Enabled(layout,"discord",appData,profile);
            bool? discordSet=AppThemeConsent.Explicit(layout,"discord");
            if(discord || discordSet==false)
                foreach(var target in FindDiscord(appData)){
                    string file=Path.Combine(target.Themes,FileName);
                    try{
                        if(discord){
                            WriteIfChanged(file,DiscordCss(theme));
                            EnableInSettings(target,true);
                            notes.Add(target.Name);
                        }else if(File.Exists(file)){
                            File.Delete(file);
                            EnableInSettings(target,false);
                        }
                    }catch(IOException){}catch(UnauthorizedAccessException){}
                }
            string spice=SpicetifyRoot(appData,profile);
            bool spotify=Enabled(layout,"spotify",appData,profile);
            if(spice!=null && (spotify || AppThemeConsent.Explicit(layout,"spotify")==false)){
                string folder=Path.Combine(spice,"Themes",SpicetifyName);
                try{
                    if(spotify){
                        bool changed=WriteIfChanged(Path.Combine(folder,"color.ini"),SpicetifyColors(theme));
                        changed|=WriteIfChanged(Path.Combine(folder,"user.css"),SpicetifyCss(theme));
                        notes.Add("Spicetify");
                        // Spotify picks up the new colours with a refresh when this theme is already active.
                        string cli=SpicetifyCli(localAppData);
                        if(changed && runCli && cli!=null && SpicetifyCurrent(spice))Run(cli,"refresh");
                    }else if(Directory.Exists(folder) && !SpicetifyCurrent(spice))Directory.Delete(folder,true);
                }catch(IOException){}catch(UnauthorizedAccessException){}
            }
            // Steam through Millennium: only colors.css changes with the palette, and the skin's script picks it up.
            bool steam=Enabled(layout,"steam",appData,profile);
            if(steam || AppThemeConsent.Explicit(layout,"steam")==false){
                string note=SteamTheme.Sync(layout,steam,WriteIfChanged);
                if(note!=null)notes.Add(note);
            }
            return String.Join(", ",notes);
        }

        // Removes every trace of the app themes, whatever the profile says: the Discord theme file and its
        // entry in each client mod's settings, and the Spicetify theme (switching Spicetify back to its
        // default theme first when ours is current and runCli allows it). Used by uninstall.
        internal static string RevertAll(string appData,string localAppData,string home,bool runCli)
        {
            return Locked(()=>{
                var notes=new List<string>();
                foreach(var target in FindDiscord(appData)){
                    try{
                        string file=Path.Combine(target.Themes,FileName);
                        bool had=File.Exists(file);
                        if(had)File.Delete(file);
                        EnableInSettings(target,false);
                        if(had)notes.Add("removed the Discord theme from "+target.Name);
                    }catch(IOException){}catch(UnauthorizedAccessException){}
                }
                string spice=SpicetifyRoot(appData,home);
                if(spice!=null){
                    string folder=Path.Combine(spice,"Themes",SpicetifyName);
                    try{
                        if(SpicetifyCurrent(spice) && runCli){ResetSpicetify(appData,localAppData,home);notes.Add("switched Spicetify to its default theme");}
                        if(Directory.Exists(folder)){
                            if(SpicetifyCurrent(spice))notes.Add("kept Spicetify's theme folder because it is still Spicetify's current theme");
                            else{Directory.Delete(folder,true);notes.Add("removed the Spicetify theme");}
                        }
                    }catch(IOException){}catch(UnauthorizedAccessException){}
                }
                notes.AddRange(SteamTheme.Remove());
                return notes.Count==0?"No app themes were installed.":String.Join("; ",notes)+".";
            });
        }
        static bool SpicetifyCurrent(string root)
        {
            try{
                string config=Path.Combine(root,"config-xpui.ini");
                return File.Exists(config) && Regex.IsMatch(File.ReadAllText(config),@"^\s*current_theme\s*=\s*"+SpicetifyName+@"\s*$",RegexOptions.Multiline|RegexOptions.IgnoreCase);
            }catch(IOException){return false;}
        }
        internal static void Run(string cli,string arguments)
        {
            using(var p=Process.Start(new ProcessStartInfo(cli,arguments){UseShellExecute=false,CreateNoWindow=true})){
                if(p!=null)p.WaitForExit(60000);
            }
        }
        // Makes the Desktop Studio scheme Spicetify's current theme and applies it (Spotify restarts).
        internal static void ApplySpicetify(string localAppData)
        {
            string cli=SpicetifyCli(localAppData);
            if(cli==null)throw new FileNotFoundException("Spicetify is not installed. Install it from spicetify.app, then try again.");
            Run(cli,"config current_theme "+SpicetifyName+" color_scheme Base inject_theme_js 0");
            Run(cli,"apply");
        }

        // Turning the Spotify theme off: when it is Spicetify's current theme, go back to Spicetify's
        // default theme (Spotify restarts). Another theme the user picked is left alone.
        internal static void ResetSpicetify(string appData,string localAppData,string profile)
        {
            string cli=SpicetifyCli(localAppData),spice=SpicetifyRoot(appData,profile);
            if(cli==null || spice==null || !SpicetifyCurrent(spice))return;
            Run(cli,"config current_theme SpicetifyDefault color_scheme green-dark");
            Run(cli,"apply");
        }
        // Studio.exe --apply-app-themes --profile <file> [--spicetify-apply|--spicetify-reset], used by
        // the Addons window: writes or removes the themes for the profile's current settings.
        internal static int ApplyFromCommandLine(string profile,bool spicetifyApply,bool spicetifyReset)
        {
            var layout=Format.Parse(File.ReadAllText(profile));
            string appData=Environment.GetFolderPath(Environment.SpecialFolder.ApplicationData);
            string local=Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData);
            string home=Environment.GetFolderPath(Environment.SpecialFolder.UserProfile);
            return Locked(()=>{
                Sync(layout,appData,local,home,true);
                if(spicetifyApply)ApplySpicetify(local);
                if(spicetifyReset){
                    ResetSpicetify(appData,local,home);
                    // Now that it is no longer current, an explicitly disabled theme's folder can go too.
                    Sync(layout,appData,local,home,false);
                }
                return 0;
            });
        }
        // Studio.exe --app-themes-revert-all: see RevertAll. Prints what was removed.
        internal static int RevertAllFromCommandLine()
        {
            string appData=Environment.GetFolderPath(Environment.SpecialFolder.ApplicationData);
            string local=Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData);
            string home=Environment.GetFolderPath(Environment.SpecialFolder.UserProfile);
            Console.WriteLine(RevertAll(appData,local,home,true));
            return 0;
        }
        internal static void Test()
        {
            string root=Path.Combine(Path.GetTempPath(),"DesktopStudio-AppThemes-"+Guid.NewGuid().ToString("N"));
            // RevertAll below must never reach this PC's real Steam folder.
            var savedSteam=AppThemeConsent.SteamLocator;AppThemeConsent.SteamLocator=()=>null;
            try{
                string appData=Path.Combine(root,"Roaming"),local=Path.Combine(root,"Local"),home=Path.Combine(root,"Home");
                Directory.CreateDirectory(Path.Combine(appData,"Vencord","themes"));
                Directory.CreateDirectory(Path.Combine(appData,"Vencord","settings"));
                File.WriteAllText(Path.Combine(appData,"Vencord","settings","settings.json"),"{\"enabledThemes\":[\"other.css\"],\"keep\":1}");
                Directory.CreateDirectory(Path.Combine(appData,"BetterDiscord","themes"));
                Directory.CreateDirectory(Path.Combine(appData,"MyDiscordModThing","themes"));
                Directory.CreateDirectory(Path.Combine(appData,"spicetify","Themes"));
                Directory.CreateDirectory(local);Directory.CreateDirectory(home);
                var layout=Format.Preset(Format.Presets[0]);
                layout["appThemes"]=new Json{{"discord",true},{"spotify",true}};
                Validate(layout);
                var targets=FindDiscord(appData);
                if(!targets.Any(t=>t.Name=="Vencord") || !targets.Any(t=>t.Name=="BetterDiscord") || !targets.Any(t=>t.Name=="MyDiscordModThing"))
                    throw new Exception("Discord mods must be found by known path and by folder pattern.");
                Sync(layout,appData,local,home,false);
                string css=File.ReadAllText(Path.Combine(appData,"Vencord","themes",FileName));
                var accent=Format.S(Format.EffectiveTheme(layout,null),"accent");
                if(!css.Contains("@name Desktop Studio") || !css.Contains("--brand-500: "+accent) || !css.Contains("--background-base-lower"))
                    throw new Exception("The Discord theme must carry the palette.");
                if(!File.Exists(Path.Combine(appData,"MyDiscordModThing","themes",FileName)))throw new Exception("The fallback theme folder was skipped.");
                var settings=new JavaScriptSerializer().Deserialize<Json>(File.ReadAllText(Path.Combine(appData,"Vencord","settings","settings.json")));
                var enabled=((IEnumerable)settings["enabledThemes"]).OfType<object>().Select(o=>Convert.ToString(o)).ToList();
                if(!enabled.Contains(FileName) || !enabled.Contains("other.css") || !settings.ContainsKey("keep"))
                    throw new Exception("Vencord must enable the theme and keep its other settings.");
                string ini=File.ReadAllText(Path.Combine(appData,"spicetify","Themes",SpicetifyName,"color.ini"));
                if(!ini.Contains("[Base]") || !ini.Contains("button = "+accent.TrimStart('#').ToUpperInvariant()))
                    throw new Exception("The Spicetify scheme must carry the palette.");
                // Changing the palette rewrites the files.
                Format.Theme(layout)["accent"]="#12AB34";
                Sync(layout,appData,local,home,false);
                if(!File.ReadAllText(Path.Combine(appData,"Vencord","themes",FileName)).Contains("#12AB34"))throw new Exception("The Discord theme must follow palette changes.");
                // Turning it off removes the theme and its switch.
                ((Json)layout["appThemes"])["discord"]=false;
                Sync(layout,appData,local,home,false);
                settings=new JavaScriptSerializer().Deserialize<Json>(File.ReadAllText(Path.Combine(appData,"Vencord","settings","settings.json")));
                if(File.Exists(Path.Combine(appData,"Vencord","themes",FileName)) ||
                   ((IEnumerable)settings["enabledThemes"]).OfType<object>().Select(o=>Convert.ToString(o)).Contains(FileName))
                    throw new Exception("Turning the Discord theme off must remove it.");
                if(Enabled(new Json{{"appThemes",new Json{{"discord",false}}}},"discord",appData,home))
                    throw new Exception("An explicit off must win.");
                bool refused=false;try{Validate(new Json{{"appThemes",new Json{{"discord","yes"}}}});}catch(FormatException){refused=true;}
                if(!refused)throw new Exception("An invalid app theme setting was accepted.");

                // Unique temp files and the cross-process lock: parallel syncs never collide or leave temp files.
                ((Json)layout["appThemes"])["discord"]=true;
                var runs=Enumerable.Range(0,8).Select(i=>System.Threading.Tasks.Task.Run(()=>{
                    var copy=Format.Parse(Format.JsonText(layout));
                    Format.Theme(copy)["accent"]=String.Format("#1{0}AB34",i);
                    Sync(copy,appData,local,home,false);
                })).ToArray();
                System.Threading.Tasks.Task.WaitAll(runs);
                if(Directory.GetFiles(appData,"*.tmp",SearchOption.AllDirectories).Length>0)throw new Exception("Parallel app theme syncs left temp files behind.");

                // Uninstall: --app-themes-revert-all removes the theme file and its settings entry everywhere,
                // keeps the mod's other settings, and removes the Spicetify theme unless it is current.
                RevertAll(appData,local,home,false);
                settings=new JavaScriptSerializer().Deserialize<Json>(File.ReadAllText(Path.Combine(appData,"Vencord","settings","settings.json")));
                enabled=((IEnumerable)settings["enabledThemes"]).OfType<object>().Select(o=>Convert.ToString(o)).ToList();
                if(FindDiscord(appData).Any(t=>File.Exists(Path.Combine(t.Themes,FileName))) || enabled.Contains(FileName) ||
                   !enabled.Contains("other.css") || !settings.ContainsKey("keep"))
                    throw new Exception("Reverting must remove the Discord theme and its switch, and nothing else.");
                if(Directory.Exists(Path.Combine(appData,"spicetify","Themes",SpicetifyName)))throw new Exception("Reverting must remove the Spicetify theme.");
                if(Enabled(new Json(),"discord",appData,home) || Enabled(new Json(),"spotify",appData,home))
                    throw new Exception("After reverting, nothing counts as already in place.");
                Sync(layout,appData,local,home,false);
                File.WriteAllText(Path.Combine(appData,"spicetify","config-xpui.ini"),"[Setting]\ncurrent_theme = "+SpicetifyName+"\n");
                RevertAll(appData,local,home,false);
                if(!Directory.Exists(Path.Combine(appData,"spicetify","Themes",SpicetifyName)))
                    throw new Exception("The current Spicetify theme must not be deleted when Spicetify cannot be switched back.");
            }finally{AppThemeConsent.SteamLocator=savedSteam;try{Directory.Delete(root,true);}catch(IOException){}catch(UnauthorizedAccessException){}}
            OptInTest();
            SteamTheme.Test();
            QueueTest();
            LyricProviderSettings.Test();
            // Studio, Addons and the runtime share one profile size limit: 1 MiB of UTF-8.
            var big=Format.Preset(Format.Presets[0]);big["note"]=new string('é',600*1024);
            bool tooBig=false;try{Format.Parse(Format.JsonText(big));}catch(FormatException){tooBig=true;}
            if(!tooBig)throw new Exception("A layout over 1 MiB of UTF-8 must be refused like the runtime refuses it.");
        }

        // New profiles: nothing in third-party apps is touched until the user turns a theme on. Profiles
        // whose theme an earlier version already put in place keep it.
        static void OptInTest()
        {
            string root=Path.Combine(Path.GetTempPath(),"DesktopStudio-AppThemeConsent-"+Guid.NewGuid().ToString("N"));
            try{
                string appData=Path.Combine(root,"Roaming"),local=Path.Combine(root,"Local"),home=Path.Combine(root,"Home");
                string vencord=Path.Combine(appData,"Vencord"),settingsFile=Path.Combine(vencord,"settings","settings.json");
                Directory.CreateDirectory(Path.Combine(vencord,"themes"));Directory.CreateDirectory(Path.Combine(vencord,"settings"));
                Directory.CreateDirectory(Path.Combine(appData,"spicetify","Themes"));Directory.CreateDirectory(local);Directory.CreateDirectory(home);
                const string original="{\"enabledThemes\":[\"other.css\"]}";
                File.WriteAllText(settingsFile,original);
                var fresh=Format.Preset(Format.Presets[0]);
                if(fresh.ContainsKey("appThemes") || Enabled(fresh,"discord",appData,home) || Enabled(fresh,"spotify",appData,home))
                    throw new Exception("App themes must be off for a new profile.");
                Sync(fresh,appData,local,home,false);
                if(File.Exists(Path.Combine(vencord,"themes",FileName)) || File.ReadAllText(settingsFile)!=original ||
                   Directory.Exists(Path.Combine(appData,"spicetify","Themes",SpicetifyName)))
                    throw new Exception("Without opt-in, Discord and Spicetify configuration must stay untouched.");
                // An earlier version's Discord theme and Spicetify scheme are still in place: keep them up to date.
                File.WriteAllText(Path.Combine(vencord,"themes",FileName),"/* old */");
                Directory.CreateDirectory(Path.Combine(appData,"spicetify","Themes",SpicetifyName));
                File.WriteAllText(Path.Combine(appData,"spicetify","Themes",SpicetifyName,"color.ini"),"[Base]");
                if(!Enabled(fresh,"discord",appData,home) || !Enabled(fresh,"spotify",appData,home))
                    throw new Exception("A theme already applied by an earlier version counts as opted in.");
                Sync(fresh,appData,local,home,false);
                if(!File.ReadAllText(Path.Combine(vencord,"themes",FileName)).Contains("@name Desktop Studio") ||
                   !File.ReadAllText(Path.Combine(appData,"spicetify","Themes",SpicetifyName,"color.ini")).Contains("button = "))
                    throw new Exception("An adopted theme must keep following the palette.");
                fresh["appThemes"]=new Json{{"discord",false},{"spotify",false}};
                if(Enabled(fresh,"discord",appData,home) || Enabled(fresh,"spotify",appData,home))throw new Exception("An explicit off overrides an earlier theme.");
                if(AppThemeConsent.Describe("discord").IndexOf(FileName,StringComparison.Ordinal)<0 || AppThemeConsent.Describe("spotify").IndexOf("spicetify",StringComparison.OrdinalIgnoreCase)<0)
                    throw new Exception("The opt-in text must say what is changed.");
            }finally{try{Directory.Delete(root,true);}catch(IOException){}catch(UnauthorizedAccessException){}}
        }
        static void QueueTest()
        {
            int active=0,peak=0,last=-1;
            var queue=new LatestOnlyQueue<object>(item=>{
                int now=System.Threading.Interlocked.Increment(ref active);
                lock(typeof(AppThemes)){if(now>peak)peak=now;}
                System.Threading.Thread.Sleep(3);
                last=(int)item;
                System.Threading.Interlocked.Decrement(ref active);
            });
            for(int i=0;i<40;i++)queue.Post(i);
            var wait=Stopwatch.StartNew();
            while(queue.Busy && wait.ElapsedMilliseconds<10000)System.Threading.Thread.Sleep(5);
            if(queue.Busy || peak!=1 || last!=39)throw new Exception("App theme syncs must run one at a time and end on the newest palette.");
        }
    }

    // Runs work for the newest posted item on one background worker at a time; items posted while a
    // run is in progress collapse into the newest one.
    internal sealed class LatestOnlyQueue<T> where T:class
    {
        readonly object gate=new object();
        readonly Action<T> work;
        T pending;bool running;
        internal LatestOnlyQueue(Action<T> work){this.work=work;}
        internal bool Busy{get{lock(gate)return running;}}
        internal void Post(T item)
        {
            lock(gate){pending=item;if(running)return;running=true;}
            System.Threading.Tasks.Task.Run(()=>Drain());
        }
        void Drain()
        {
            while(true){
                T next;
                lock(gate){next=pending;pending=null;if(next==null){running=false;return;}}
                try{work(next);}catch(Exception){}
            }
        }
    }

    internal sealed partial class Editor
    {
        static string AppData{get{return Environment.GetFolderPath(Environment.SpecialFolder.ApplicationData);}}
        static string LocalAppData{get{return Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData);}}
        static string Home{get{return Environment.GetFolderPath(Environment.SpecialFolder.UserProfile);}}

        // Palette changes arrive faster than the files can be written: one worker per process writes
        // the newest snapshot, and AppThemes' machine-wide lock keeps it apart from Addons' requests.
        static readonly LatestOnlyQueue<Json> appThemeQueue=new LatestOnlyQueue<Json>(snapshot=>AppThemes.Sync(snapshot,AppData,LocalAppData,Home,true));
        void SyncAppThemes()
        {
            if(test)return;
            appThemeQueue.Post(Format.Parse(Format.JsonText(layout)));
        }

        void AppThemesInspector()
        {
            Section("App themes");
            Explain("Style Discord, Spotify and Steam in your theme colours. Each stays off until you turn it on, because it changes files that belong to that app.");
            Button("Open Addons…",()=>StartTool("Addons.exe","--profile "+Q(path),"Opening addons in a separate window."));
            var discord=AppThemes.FindDiscord(AppData);
            AppThemeRow("discord","Discord (client mods)",v=>v?"Discord now follows your colours.":"Removed the Discord theme.",
                discord.Count==0?"Not found: no Vencord, Equicord, Equibop, Vesktop or BetterDiscord.":"Found "+String.Join(", ",discord.Select(t=>t.Name)),
                AppThemeConsent.Describe("discord"),"An open Discord restyles itself as soon as the theme is written.");
            string spice=AppThemes.SpicetifyRoot(AppData,Home),cli=AppThemes.SpicetifyCli(LocalAppData);
            AppThemeRow("spotify","Spotify (Spicetify)",v=>v?"Spotify's theme follows your colours.":"Spotify's Desktop Studio theme is off.",
                spice==null?"Not found: install Spicetify from spicetify.app.":cli==null?"Found Spicetify, but not the spicetify command, so Apply is unavailable.":"Found Spicetify",
                AppThemeConsent.Describe("spotify"),"The scheme is kept up to date in Spicetify's Themes folder. Choose Apply once to make it Spotify's theme; Spotify restarts. To switch Spicetify back to its default theme, turn the theme off in Addons.");
            if(spice!=null && cli!=null && AppThemes.Enabled(layout,"spotify"))
                Button("Apply to Spotify now (restarts Spotify)",()=>{
                    try{AppThemes.Sync(layout,AppData,LocalAppData,Home,false);AppThemes.ApplySpicetify(LocalAppData);Note("Applied the Desktop Studio theme to Spotify.");}
                    catch(Exception e){Note(e.GetBaseException().Message);}
                });
            string steamMissing=AppThemeConsent.SteamUnavailable();
            AppThemeRow("steam","Steam (Millennium)",v=>v?"Steam's Desktop Studio theme follows your appearance.":"Removed the Steam theme.",
                steamMissing=="Steam not found"?"Not found: Steam is not installed.":steamMissing!=null?"Steam found, but Millennium is missing: install it from steambrew.app.":"Found Steam with Millennium",
                AppThemeConsent.Describe("steam"),"Choose 'Desktop Studio' once in Millennium's Themes settings.");
        }
        // One app: its switch, a one-line status, and the longer consent and how-to text folded under Details.
        void AppThemeRow(string key,string label,Func<bool,string> note,string status,params string[] details)
        {
            Check(label,AppThemes.Enabled(layout,key),v=>Change(()=>{
                var s=AppThemes.Setting(layout);if(s==null)layout["appThemes"]=s=new Json();s[key]=v;
            },note(v)));
            Explain(status.EndsWith(".")?status:status+".");
            var body=new System.Windows.Controls.StackPanel();
            foreach(string text in details){
                var t=Text(text,12,false);t.TextWrapping=TextWrapping.Wrap;t.TextTrimming=TextTrimming.None;t.Margin=new Thickness(0,2,0,4);
                if(!SystemParameters.HighContrast)t.Foreground=Brush("#BDBDBD");
                body.Children.Add(t);
            }
            var header=Text("Details",12,false);
            if(!SystemParameters.HighContrast)header.Foreground=Brush("#DADADA");
            var more=new System.Windows.Controls.Expander{Header=header,Content=body,Margin=new Thickness(0,0,0,6),Tag="explain"};
            System.Windows.Automation.AutomationProperties.SetName(more,label+" details");
            Side.Children.Add(more);
        }
    }
}
