using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.IO;
using System.Linq;

namespace DesktopStudio.Addons {
// Desktop Studio's own app themes (Discord and Spotify through Spicetify) listed beside the catalog
// packages. They are part of Desktop Studio, so they need no download. They are opt-in: turning one on
// records it in the profile's "appThemes" and asks Studio to write and apply the theme. Whether one is
// on is decided by studio\AppThemeConsent.cs, which Studio compiles too.
static class AppThemeAddons {
    public const string Kind="app";
    public static readonly Manifest Discord=new Manifest{api=1,id="studio.app.discord",name="Discord theme",publisher="Desktop Studio",version="1.0.0",kind=Kind,
        description="Optional. Your Desktop Studio colours, font and corners in Discord client mods (Vencord, Equicord, Vesktop, BetterDiscord). Changes the mod's themes folder and theme settings."};
    public static readonly Manifest Spotify=new Manifest{api=1,id="studio.app.spotify",name="Spotify theme (Spicetify)",publisher="Desktop Studio",version="1.0.0",kind=Kind,
        description="Optional. Your Desktop Studio palette as a Spicetify theme. Turning it on makes it Spicetify's current theme (Spotify restarts)."};
    public static readonly Manifest Steam=new Manifest{api=1,id="studio.app.steam",name="Steam theme (Millennium)",publisher="Desktop Studio",version="1.0.0",kind=Kind,
        description="Optional. Your Desktop Studio colours, accent, font, corners, light or dark look and backdrop as a Millennium theme for the Steam client, kept in step as you change your appearance. Needs Millennium (steambrew.app); select 'Desktop Studio' once in Millennium's Themes settings."};
    // Lid fold is a Desktop Studio effect rather than an app theme, listed here so it can be found and turned on
    // like the themes. It only flips the profile's "lidFold"; the runtime starts and stops LidFold.exe from that.
    public static readonly Manifest LidFold=new Manifest{api=1,id="studio.effect.lidfold",name="Lid fold",publisher="Desktop Studio",version="1.0.0",kind=Kind,
        description="Optional. Frosts the built-in screen over as you close the laptop lid, the way the iPhone Duo folds. Needs a laptop that reports its lid angle; it learns which sensor follows the lid."};
    public static IEnumerable<Manifest> All{get{yield return Discord;yield return Spotify;yield return Steam;yield return LidFold;}}
    public static bool Is(Manifest m){return m!=null && m.kind==Kind && (m.id==Discord.id || m.id==Spotify.id || m.id==Steam.id || m.id==LidFold.id);}
    public static bool IsEffect(Manifest m){return m!=null && m.kind==Kind && m.id==LidFold.id;}
    static string App(Manifest m){return m.id==Discord.id?"discord":m.id==Steam.id?"steam":"spotify";}
    // Why it can't run here ("Not available on this laptop", "Needs Millennium"), or null. Discord and Spotify always can.
    public static string Unavailable(Manifest m){
        if(IsEffect(m))return LidFoldSettings.Unavailable();
        if(m!=null && m.id==Steam.id && m.kind==Kind)return AppThemeConsent.SteamUnavailable();
        return null;
    }
    // A line under the details that says what to do when it is unavailable, or null.
    public static string Help(Manifest m){
        if(m==null || m.id!=Steam.id || m.kind!=Kind)return null;
        string why=Unavailable(m);
        if(why=="Steam not found")return "Steam was not found on this PC. Install Steam, then Millennium from steambrew.app, and open Addons again.";
        if(why!=null)return "Steam is installed, but Millennium is not. Millennium is the Steam client theming framework that loads this theme: install it from steambrew.app, start Steam once, then open Addons again.";
        return "Found Steam with Millennium. After turning it on, choose 'Desktop Studio' once in Steam → Millennium → Themes.";
    }
    // Full text of what turning it on changes, shown before opting in.
    public static string Consequences(Manifest m){return IsEffect(m)?LidFoldSettings.Consequences():AppThemeConsent.Describe(App(m));}

    // Where the earlier-version check looks (tests point these at a temporary folder).
    internal static string AppData=AppThemeConsent.AppData, Home=AppThemeConsent.Home;
    // How long Studio may take to write the theme (and run spicetify) before Addons reports it.
    internal static int ApplyTimeout=90000;
    internal static string StudioPath=Path.Combine(Files.Bin,"Studio.exe");

    // Off unless turned on, or already applied by an earlier version of Desktop Studio.
    public static bool Enabled(Manifest m){
        try{
            if(!File.Exists(Files.Profile))return false;
            var model=Files.Read<Dictionary<string,object>>(Files.Profile);
            return IsEffect(m)?LidFoldSettings.Enabled(model):AppThemeConsent.Enabled(model,App(m),AppData,Home);
        }catch(Exception){return false;}
    }
    public static void Set(Manifest m,bool on){
        if(!File.Exists(Files.Profile))throw new InvalidOperationException("Apply a layout in Studio first.");
        if(IsEffect(m)){
            // The runtime watches the profile and starts or stops LidFold.exe; there is nothing else to apply.
            Files.UpdateProfile(model=>{LidFoldSettings.Set(model,on);return true;});
            return;
        }
        Files.UpdateProfile(model=>{
            object setting;var map=model.TryGetValue("appThemes",out setting)?setting as Dictionary<string,object>:null;
            if(map==null)map=new Dictionary<string,object>();
            map[App(m)]=on;model["appThemes"]=map;
            return true;
        });
        // Studio writes the files; for Spotify it also switches Spicetify's current theme.
        string studio=StudioPath;
        if(!File.Exists(studio))return;
        string args="--apply-app-themes --profile \""+Files.Profile.Replace("\"","")+"\"";
        if(m.id==Spotify.id)args+=on?" --spicetify-apply":" --spicetify-reset";
        using(var p=Process.Start(new ProcessStartInfo(studio,args){UseShellExecute=false,CreateNoWindow=true})){
            if(p==null)throw new InvalidOperationException("Desktop Studio could not be started to apply the theme.");
            // A hung apply is not a success: say so instead of reporting the theme as changed.
            if(!p.WaitForExit(ApplyTimeout))
                throw new TimeoutException("Still applying "+m.name+". It is recorded as "+(on?"on":"off")+"; check again shortly.");
            if(p.ExitCode!=0)
                throw new InvalidOperationException(m.id==Spotify.id?"Spicetify did not accept the theme. Check that Spicetify is installed (spicetify.app).":
                    m.id==Steam.id?"The Steam theme could not be written. Check that Steam and Millennium (steambrew.app) are installed.":"The theme could not be written.");
        }
    }

    // "Verified": made by Desktop Studio itself. That is the built-in app themes and the packages in
    // the signed catalog that ships with Desktop Studio, never a package loaded from elsewhere.
    static HashSet<string> bundled;
    public static bool Verified(Manifest m){
        if(m==null)return false;
        if(Is(m))return true;
        if(bundled==null){
            bundled=new HashSet<string>(StringComparer.Ordinal);
            foreach(var channel in new[]{"isolated","native"}){
                try{
                    var folder=Path.Combine(Files.Bin,"catalog");
                    foreach(var p in Files.Catalog(folder,channel).packages)
                        if(p.manifest!=null && p.manifest.publisher=="Desktop Studio")bundled.Add(p.manifest.id+"@"+p.manifest.version);
                }catch(Exception){}
            }
        }
        return bundled.Contains(m.id+"@"+m.version);
    }
}
}
