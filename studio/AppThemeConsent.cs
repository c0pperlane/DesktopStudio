using System;
using System.Collections.Generic;
using System.IO;
using System.Text.RegularExpressions;

namespace DesktopStudio
{
    // Who decides whether Desktop Studio may write its Discord and Spotify themes. Shared by Studio
    // (studio\AppThemes.cs) and the Addons window (addons\AppThemeAddons.cs); both builds compile
    // this file, so the two always agree.
    //
    //  · An explicit {"appThemes":{"discord":true|false}} in the profile always wins.
    //  · Without one, app themes are off. Desktop Studio then never writes, enables or removes
    //    anything in third-party Discord client mods or Spicetify.
    //  · Exception for profiles from earlier versions, which turned app themes on by default: when
    //    the theme Desktop Studio wrote earlier is still present (DesktopStudio.theme.css in a
    //    client mod's themes folder, or Spicetify\Themes\DesktopStudio), that counts as on, so an
    //    update does not silently drop a theme the user already has. Turning it off writes false.
    internal static class AppThemeConsent
    {
        internal const string DiscordFile="DesktopStudio.theme.css";
        internal const string SpicetifyName="DesktopStudio";
        // Folder name of the Millennium skin (Steam). skin.json in it carries SteamMarker so only our folder is ever removed.
        internal const string SteamSkinName="DesktopStudio";
        internal const string SteamMarker="desktop-studio-generated";
        internal static readonly string[] Apps={"discord","spotify","steam"};

        // Steam's install folder: HKCU SteamPath, then HKLM InstallPath, then the default location.
        // Tests replace the locator with a temporary folder.
        internal static Func<string> SteamLocator=FindSteam;
        internal static string SteamRoot(){try{return SteamLocator();}catch(Exception){return null;}}
        static string FindSteam()
        {
            foreach(var candidate in new[]{
                Registry("HKEY_CURRENT_USER\\Software\\Valve\\Steam","SteamPath"),
                Registry("HKEY_LOCAL_MACHINE\\SOFTWARE\\WOW6432Node\\Valve\\Steam","InstallPath"),
                Registry("HKEY_LOCAL_MACHINE\\SOFTWARE\\Valve\\Steam","InstallPath"),
                Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.ProgramFilesX86),"Steam")}){
                if(String.IsNullOrWhiteSpace(candidate))continue;
                try{
                    string dir=Path.GetFullPath(candidate.Replace('/','\\'));
                    if(File.Exists(Path.Combine(dir,"steam.exe")) || Directory.Exists(Path.Combine(dir,"steamui")))return dir;
                }catch(ArgumentException){}catch(NotSupportedException){}catch(IOException){}
            }
            return null;
        }
        static string Registry(string key,string value)
        {
            try{return Microsoft.Win32.Registry.GetValue(key,value,null) as string;}catch(Exception){return null;}
        }
        // Millennium is present when its loader or folders are in the Steam folder: millennium\ and wsock32.dll
        // (current releases), millennium.dll or user32.dll with ext\ (earlier releases), or a steamui\skins folder.
        internal static bool Millennium(string steam)
        {
            if(steam==null)return false;
            try{
                return Directory.Exists(Path.Combine(steam,"millennium")) || File.Exists(Path.Combine(steam,"millennium.dll")) ||
                       File.Exists(Path.Combine(steam,"wsock32.dll")) || Directory.Exists(Path.Combine(steam,"steamui","skins")) ||
                       (File.Exists(Path.Combine(steam,"user32.dll")) && Directory.Exists(Path.Combine(steam,"ext")));
            }catch(ArgumentException){return false;}
        }
        // Where Millennium looks for themes: <Steam>\millennium\themes (current) and <Steam>\steamui\skins (earlier
        // releases). Every one that exists; when neither does, the one that matches the installed release.
        internal static List<string> SteamSkinFolders(string steam)
        {
            var found=new List<string>();
            if(steam==null)return found;
            string current=Path.Combine(steam,"millennium","themes"),earlier=Path.Combine(steam,"steamui","skins");
            if(Directory.Exists(current))found.Add(current);
            if(Directory.Exists(earlier))found.Add(earlier);
            if(found.Count==0)found.Add(Directory.Exists(Path.Combine(steam,"millennium"))?current:earlier);
            return found;
        }
        // Why the Steam theme can't be written here, or null when it can.
        internal static string SteamUnavailable()
        {
            string steam=SteamRoot();
            if(steam==null)return "Steam not found";
            return Millennium(steam)?null:"Needs Millennium";
        }

        // Display name, folder under %APPDATA%, themes folder, settings file (relative to the folder).
        internal static readonly string[][] KnownDiscord={
            new[]{"Vencord","Vencord","themes","settings\\settings.json"},
            new[]{"Equicord","Equicord","themes","settings\\settings.json"},
            new[]{"Equibop","equibop","themes","settings\\settings.json"},
            new[]{"Vesktop","vesktop","themes","settings\\settings.json"},
            new[]{"BetterDiscord","BetterDiscord","themes","data\\stable\\themes.json"}};
        internal static readonly Regex ModFolder=new Regex(@"(vencord|equicord|equibop|vesktop|betterdiscord|legcord|armcord|discord.?mod)",RegexOptions.IgnoreCase);

        internal static string AppData{get{return Environment.GetFolderPath(Environment.SpecialFolder.ApplicationData);}}
        internal static string Home{get{return Environment.GetFolderPath(Environment.SpecialFolder.UserProfile);}}

        // The themes folders of every Discord client mod found: known locations, then any %APPDATA%
        // folder whose name looks like a client mod and that has a themes folder.
        internal static List<string> DiscordThemeFolders(string appData)
        {
            var found=new List<string>();
            var seen=new HashSet<string>(StringComparer.OrdinalIgnoreCase);
            foreach(var k in KnownDiscord){
                string root=Path.Combine(appData,k[1]);
                if(!Directory.Exists(root))continue;
                found.Add(Path.Combine(root,k[2]));seen.Add(root);
            }
            try{
                foreach(var dir in Directory.GetDirectories(appData)){
                    if(seen.Contains(dir) || !ModFolder.IsMatch(Path.GetFileName(dir)))continue;
                    string themes=Path.Combine(dir,"themes");
                    if(Directory.Exists(themes))found.Add(themes);
                }
            }catch(IOException){}catch(UnauthorizedAccessException){}catch(ArgumentException){}
            return found;
        }
        internal static string SpicetifyRoot(string appData,string home)
        {
            string modern=Path.Combine(appData,"spicetify"),legacy=Path.Combine(home,".spicetify");
            return Directory.Exists(modern)?modern:Directory.Exists(legacy)?legacy:null;
        }

        // true or false when the profile says so, null when it does not.
        internal static bool? Explicit(IDictionary<string,object> layout,string app)
        {
            object raw,value;
            if(layout==null || !layout.TryGetValue("appThemes",out raw))return null;
            var map=raw as IDictionary<string,object>;
            if(map==null || !map.TryGetValue(app,out value) || !(value is bool))return null;
            return (bool)value;
        }
        // An earlier version already put this app's theme in place.
        internal static bool Legacy(string app,string appData,string home)
        {
            try{
                if(app=="discord"){
                    foreach(var folder in DiscordThemeFolders(appData))
                        if(File.Exists(Path.Combine(folder,DiscordFile)))return true;
                    return false;
                }
                if(app=="spotify"){
                    string root=SpicetifyRoot(appData,home);
                    return root!=null && File.Exists(Path.Combine(root,"Themes",SpicetifyName,"color.ini"));
                }
                if(app=="steam")return false;   // New in this version: always an explicit opt-in.
            }catch(IOException){}catch(UnauthorizedAccessException){}catch(ArgumentException){}
            return false;
        }
        internal static bool Enabled(IDictionary<string,object> layout,string app,string appData,string home)
        {
            var set=Explicit(layout,app);
            return set.HasValue?set.Value:Legacy(app,appData,home);
        }
        internal static bool Enabled(IDictionary<string,object> layout,string app){return Enabled(layout,app,AppData,Home);}

        // Plain-language summary of what turning a theme on changes, shown before opting in.
        internal static string Describe(string app)
        {
            if(app=="steam")
                return "Writes a '"+SteamSkinName+"' theme for Millennium, the Steam client theming framework, into Steam's Millennium themes folder (<Steam>\\millennium\\themes or <Steam>\\steamui\\skins). "+
                       "It carries your colours, accent, font, corner radius, light or dark look and backdrop, and is rewritten when your appearance changes, so Steam follows along without reinstalling."+
                       "Select 'Desktop Studio' once in Millennium's Themes settings to use it. Steam's own files and Millennium's settings are not changed. "+
                       "Needs Steam with Millennium installed (steambrew.app). Turning it off, or uninstalling Desktop Studio, deletes the theme folder.";
            return app=="discord"
                ?"Writes "+DiscordFile+" into the themes folder of each Discord client mod found in %APPDATA% (Vencord, Equicord, Equibop, Vesktop, BetterDiscord and similar) and turns it on in that mod's theme settings. The file is rewritten when your colours change. Turning it off deletes the file and removes it from the mod's settings; uninstalling Desktop Studio does the same."
                :"Writes a '"+SpicetifyName+"' theme into Spicetify's Themes folder, then runs spicetify to make it Spotify's current theme (Spotify restarts). The theme is rewritten when your colours change. Turning it off switches Spicetify back to its default theme and removes the folder; uninstalling Desktop Studio does the same.";
        }
    }
}
