using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.IO;
using System.IO.Compression;
using System.Linq;
using System.Threading;
namespace DesktopStudio.Addons{
static class SelfTest{
    static void Check(bool b,string s){if(!b)throw new Exception(s);}
    static Dictionary<string,Frame> Wait(string p,Func<Dictionary<string,Frame>,bool> desired){
        var until=Stopwatch.StartNew();string last="";
        while(until.ElapsedMilliseconds<14000){
            try{if(File.Exists(p)){last=File.ReadAllText(p);var frames=Files.Json.Deserialize<Dictionary<string,Frame>>(last);if(desired(frames))return frames;}}
            catch(IOException){}
            Thread.Sleep(80);
        }
        throw new Exception("Timed out waiting for addon state: "+last);
    }
    static Dictionary<string,object> CurrentTheme() {
        return (Dictionary<string,object>)Files.Read<Dictionary<string,object>>(Files.Profile)["theme"];
    }
    static void ThemeDisable(string dir, string graphitePackage, Installed graphite) {
        const string original = @"{""version"":1,""widgets"":[{""id"":""clock"",""theme"":{""radius"":18}}],""theme"":{""radius"":22,""background"":""#151618"",""text"":""#F5F5F5"",""font"":""Tahoma"",""customUserPreference"":true}}";
        Files.Write(Files.Profile,original);
        Browser.Add(graphite.manifest);
        Browser.Add(graphite.manifest);
        var profile = Files.Read<Dictionary<string,object>>(Files.Profile);
        var theme = (Dictionary<string,object>)profile["theme"];
        theme["font"] = "Consolas";
        theme.Remove("muted");
        theme["accent"] = "#CCAA88";
        profile["name"] = "Edited after applying";
        Files.Write(Files.Profile,Files.Json.Serialize(profile));
        Browser.Disable(graphite.manifest);
        profile = Files.Read<Dictionary<string,object>>(Files.Profile);
        theme = (Dictionary<string,object>)profile["theme"];
        Check((int)theme["radius"]==22 && (string)theme["background"]=="#151618","Disabling Graphite restores the original radius and background after repeated Apply");
        Check((string)theme["text"]=="#F5F5F5" && !theme.ContainsKey("panel") && !theme.ContainsKey("border"),"Disabling Graphite restores explicit and inherited theme values");
        Check((string)theme["font"]=="Consolas" && !theme.ContainsKey("muted") && (string)theme["accent"]=="#CCAA88","Disabling Graphite preserves edits and deletions made while active");
        Check((bool)theme["customUserPreference"] && (string)profile["name"]=="Edited after applying" &&
            Files.Json.Serialize(profile["widgets"])==Files.Json.Serialize(Files.Json.Deserialize<Dictionary<string,object>>(original)["widgets"]),"Disabling a theme preserves widget overrides and unrelated profile edits");
        Check(!Files.Load().installed.ContainsKey(graphite.manifest.id),"Disabled package is removed from Installed");

        Files.Write(Files.Profile,@"{""version"":1,""widgets"":[]}");
        graphite=Files.Install(graphitePackage,Files.Load());
        Browser.Add(graphite.manifest);
        Browser.Disable(graphite.manifest);
        Check(!Files.Read<Dictionary<string,object>>(Files.Profile).ContainsKey("theme"),"Disabling Graphite restores a layout that inherited its entire appearance");

        var overlayManifest=Files.Json.Deserialize<Manifest>(Files.Json.Serialize(graphite.manifest));
        overlayManifest.id="studio.test-overlay";
        string overlayPackage=Path.Combine(dir,"overlay.dsaddon");
        using(var zip=ZipFile.Open(overlayPackage,ZipArchiveMode.Create)){
            using(var writer=new StreamWriter(zip.CreateEntry("manifest.json").Open()))writer.Write(Files.Json.Serialize(overlayManifest));
            using(var writer=new StreamWriter(zip.CreateEntry("theme.json").Open()))writer.Write(@"{""radius"":10,""accent"":""#774444""}");
        }
        const string complete=@"{""version"":1,""name"":""My desktop"",""widgets"":[{""id"":""clock"",""type"":""clock"",""surface"":""desktop"",""theme"":{""radius"":18}}],""theme"":{""background"":""#151618"",""panel"":""#242629"",""text"":""#EEEEEF"",""muted"":""#BBBBBE"",""border"":""#494A4C"",""font"":""Tahoma"",""radius"":22}}";
        var completeTheme=(Dictionary<string,object>)Files.Json.Deserialize<Dictionary<string,object>>(complete)["theme"];
        foreach(bool oldestFirst in new[]{true,false}){
            Files.Write(Files.Profile,complete);
            graphite=Files.Install(graphitePackage,Files.Load());
            var overlay=Files.Install(overlayPackage,Files.Load());
            Browser.Add(graphite.manifest);
            Browser.Add(overlay.manifest);
            Browser.Disable(oldestFirst?graphite.manifest:overlay.manifest);
            theme=CurrentTheme();
            Check((int)theme["radius"]==(oldestFirst?10:4) && theme.ContainsKey("accent")==oldestFirst &&
                (string)theme["background"]==(oldestFirst?"#151618":"#202020"),"Disabling either theme preserves the remaining theme and restores its independent properties");
            Browser.Disable(oldestFirst?overlay.manifest:graphite.manifest);
            theme=CurrentTheme();
            Check(theme.Count==completeTheme.Count && completeTheme.All(p=>theme.ContainsKey(p.Key) && Equals(theme[p.Key],p.Value)),
                "Disabling both themes in either order restores every original Studio appearance value");
        }
    }
    static void ThemePackages(string dir) {
        var template=Path.Combine(Files.Bin,"sdk","theme");
        var path=Path.Combine(dir,"graphite.dsaddon");
        using(var zip=ZipFile.Open(path,ZipArchiveMode.Create)){
            zip.CreateEntryFromFile(Path.Combine(template,"manifest.json"),"manifest.json");
            zip.CreateEntryFromFile(Path.Combine(template,"theme.json"),"theme.json");
        }
        var local=Files.Install(path,Files.Load());
        var catalog=Path.Combine(Files.Bin,"catalog");var listing=Files.Catalog(catalog,"isolated").packages.Single(p=>p.manifest.id=="studio.graphite");
        var item=Files.Install(Path.Combine(catalog,listing.file),Files.Load(),listing);
        Check(item.manifest.Matches(local.manifest),"Bundled signed theme and local theme have the same manifest");
        Check(item.manifest.IsTheme(),"Theme uses isolated entry");
        string before="{\"version\":1,\"name\":\"My profile\",\"widgets\":[{\"id\":\"clock-test\",\"type\":\"clock\",\"surface\":\"top\"}],\"mediaSource\":\"test-player\",\"theme\":{\"font\":\"Old\",\"customUserPreference\":true}}";
        Files.Write(Files.Profile,before);Browser.Add(item.manifest);
        var profile=Files.Read<Dictionary<string,object>>(Files.Profile);
        Check(Files.Json.Serialize(profile["widgets"])==Files.Json.Serialize(Files.Json.Deserialize<Dictionary<string,object>>(before)["widgets"]),"Applying theme preserves widgets");
        Check((string)profile["mediaSource"]=="test-player" && (string)profile["name"]=="My profile","Applying theme preserves profile metadata");
        var theme=(Dictionary<string,object>)profile["theme"];
        Check((string)theme["background"]=="#202020" && (int)theme["radius"]==4 && (bool)theme["customUserPreference"],"Applying theme merges approved style keys only");
        Browser.Disable(item.manifest);
        item=Files.Install(path,Files.Load());
        ThemeDisable(dir,path,item);
        foreach(var invalid in new[]{"{\"command\":\"cmd.exe\"}","{\"background\":\"url(file)\"}","{\"font\":\"../style\"}","{\"radius\":1.5}","{\"radius\":65}","{}"}){
            string bad=Path.Combine(dir,Guid.NewGuid().ToString("N")+".dsaddon");
            using(var zip=ZipFile.Open(bad,ZipArchiveMode.Create)){
                zip.CreateEntryFromFile(Path.Combine(template,"manifest.json"),"manifest.json");
                using(var write=new StreamWriter(zip.CreateEntry("theme.json").Open()))write.Write(invalid);
            }
            bool rejected=false;try{Files.Inspect(bad);}catch(InvalidDataException){rejected=true;}
            Check(rejected,"Invalid theme entry rejected: "+invalid);
        }
        var descriptor=Files.Read<Manifest>(Path.Combine(template,"manifest.json"));
        descriptor.capabilities=new[]{"clock"};bool blocked=false;
        try{descriptor.Validate();}catch(InvalidDataException){blocked=true;}Check(blocked,"Theme cannot request capabilities");
    }
    // App themes are opt-in: off for a new profile, on when an earlier version already applied them, and
    // a slow or failed apply is reported as such. Studio is replaced by small scripts here.
    static void AppThemeChecks(string dir){
        string savedAppData=AppThemeAddons.AppData,savedHome=AppThemeAddons.Home,savedStudio=AppThemeAddons.StudioPath,savedLidState=LidFoldSettings.StateFile;int savedTimeout=AppThemeAddons.ApplyTimeout;
        AppThemeAddons.AppData=Path.Combine(dir,"Roaming");AppThemeAddons.Home=Path.Combine(dir,"Home");
        Directory.CreateDirectory(AppThemeAddons.AppData);Directory.CreateDirectory(AppThemeAddons.Home);
        try{
            File.WriteAllText(Files.Profile,"{\"version\":1,\"widgets\":[]}");
            Check(!AppThemeAddons.Enabled(AppThemeAddons.Discord)&&!AppThemeAddons.Enabled(AppThemeAddons.Spotify),"App themes are off for a new profile");
            string themes=Path.Combine(AppThemeAddons.AppData,"Vencord","themes");Directory.CreateDirectory(themes);
            File.WriteAllText(Path.Combine(themes,AppThemeConsent.DiscordFile),"/* earlier version */");
            Check(AppThemeAddons.Enabled(AppThemeAddons.Discord)&&!AppThemeAddons.Enabled(AppThemeAddons.Spotify),"A Discord theme applied by an earlier version stays on");
            File.WriteAllText(Files.Profile,"{\"version\":1,\"widgets\":[],\"appThemes\":{\"discord\":false}}");
            Check(!AppThemeAddons.Enabled(AppThemeAddons.Discord),"An explicit off wins over an earlier theme");
            Check(AppThemeAddons.Consequences(AppThemeAddons.Discord).Contains(AppThemeConsent.DiscordFile)&&
                AppThemeAddons.Consequences(AppThemeAddons.Spotify).Contains("Spotify restarts"),"Opt-in text says what is changed");

            AppThemeAddons.StudioPath=Path.Combine(dir,"missing","Studio.exe");
            AppThemeAddons.Set(AppThemeAddons.Spotify,true);
            Check(AppThemeAddons.Enabled(AppThemeAddons.Spotify)&&!AppThemeAddons.Enabled(AppThemeAddons.Discord),"Turning on records only that app theme");

            string hang=Path.Combine(dir,"hang.cmd");File.WriteAllText(hang,"@ping -n 4 127.0.0.1 >nul\r\n");
            AppThemeAddons.StudioPath=hang;AppThemeAddons.ApplyTimeout=300;
            var clock=Stopwatch.StartNew();bool timedOut=false;
            try{AppThemeAddons.Set(AppThemeAddons.Spotify,false);}catch(TimeoutException){timedOut=true;}
            Check(timedOut&&clock.ElapsedMilliseconds<2500,"A hung apply is reported as still applying, not as success");
            Check(!AppThemeAddons.Enabled(AppThemeAddons.Spotify),"The requested state is recorded even while applying");
            string fail=Path.Combine(dir,"fail.cmd");File.WriteAllText(fail,"@exit /b 3\r\n");
            AppThemeAddons.StudioPath=fail;AppThemeAddons.ApplyTimeout=30000;bool failed=false;
            try{AppThemeAddons.Set(AppThemeAddons.Discord,true);}catch(InvalidOperationException){failed=true;}
            Check(failed,"A failed apply is reported");

            // Lid fold is listed with the app themes but only flips the profile's "lidFold".
            File.WriteAllText(Files.Profile,"{\"version\":1,\"widgets\":[]}");
            Check(!AppThemeAddons.Enabled(AppThemeAddons.LidFold),"Lid fold is off for a new profile");
            AppThemeAddons.Set(AppThemeAddons.LidFold,true);
            var lidModel=Files.Read<System.Collections.Generic.Dictionary<string,object>>(Files.Profile);
            Check(AppThemeAddons.Enabled(AppThemeAddons.LidFold)&&lidModel.ContainsKey("lidFold")&&!lidModel.ContainsKey("appThemes")&&
                !AppThemeAddons.Enabled(AppThemeAddons.Spotify),"Turning on Lid fold records only lidFold, without starting Studio");
            AppThemeAddons.Set(AppThemeAddons.LidFold,false);
            Check(!AppThemeAddons.Enabled(AppThemeAddons.LidFold)&&!File.ReadAllText(Files.Profile).Contains("lidFold"),"Turning Lid fold off removes the setting");
            Check(AppThemeAddons.Consequences(AppThemeAddons.LidFold).Contains("lid angle")&&AppThemeAddons.Verified(AppThemeAddons.LidFold)&&
                AppThemeAddons.All.Count(a=>a.id==AppThemeAddons.LidFold.id)==1,"Lid fold is listed once, verified, and says what it needs");
            // What LidFold.exe last found decides whether it is shown as available.
            LidFoldSettings.StateFile=Path.Combine(dir,"lidfold.json");
            Check(AppThemeAddons.Unavailable(AppThemeAddons.LidFold)==null,"Lid fold is not ruled out before LidFold.exe has looked");
            File.WriteAllText(LidFoldSettings.StateFile,"{\"status\":\"no-sensor\"}");
            Check(AppThemeAddons.Unavailable(AppThemeAddons.LidFold)=="Not available on this laptop"&&AppThemeAddons.Unavailable(AppThemeAddons.Discord)==null&&
                LidFoldSettings.Describe(true).StartsWith("Not available on this laptop:"),"A laptop without a lid sensor shows Lid fold as not available");
            File.WriteAllText(LidFoldSettings.StateFile,"{\"status\":\"no-renderer\"}");
            Check(AppThemeAddons.Unavailable(AppThemeAddons.LidFold)=="Not available on this PC","A PC that can't draw the fold shows it as not available");
            File.WriteAllText(LidFoldSettings.StateFile,"{\"status\":\"running\"}");
            Check(AppThemeAddons.Unavailable(AppThemeAddons.LidFold)==null,"A running Lid fold is shown as available");

            // Steam through Millennium: listed once and verified, off by default, and says what is missing.
            var savedSteam=AppThemeConsent.SteamLocator;
            try{
                string steam=Path.Combine(dir,"Steam");Directory.CreateDirectory(steam);File.WriteAllText(Path.Combine(steam,"steam.exe"),"");
                File.WriteAllText(Files.Profile,"{\"version\":1,\"widgets\":[]}");
                Check(AppThemeAddons.All.Count(a=>a.id==AppThemeAddons.Steam.id)==1&&AppThemeAddons.Is(AppThemeAddons.Steam)&&AppThemeAddons.Verified(AppThemeAddons.Steam)&&
                    !AppThemeAddons.IsEffect(AppThemeAddons.Steam),"The Steam theme is listed once as a verified app theme");
                AppThemeConsent.SteamLocator=()=>steam;
                Directory.CreateDirectory(Path.Combine(steam,"millennium","themes"));
                string skin=Path.Combine(steam,"millennium","themes",AppThemeConsent.SteamSkinName);Directory.CreateDirectory(skin);
                File.WriteAllText(Path.Combine(skin,"skin.json"),"{\"generator\":\""+AppThemeConsent.SteamMarker+"\"}");
                Check(!AppThemeAddons.Enabled(AppThemeAddons.Steam),"The Steam theme is off for a new profile, even when its folder exists");
                Check(AppThemeAddons.Consequences(AppThemeAddons.Steam).Contains("Millennium")&&AppThemeAddons.Consequences(AppThemeAddons.Steam).Contains("deletes the theme folder"),
                    "Steam opt-in text names Millennium and says how it is removed");
                Check(AppThemeAddons.Unavailable(AppThemeAddons.Steam)==null&&AppThemeAddons.Help(AppThemeAddons.Steam).Contains("Found Steam with Millennium"),"Steam with Millennium is available");
                Directory.Delete(Path.Combine(steam,"millennium"),true);
                Check(AppThemeAddons.Unavailable(AppThemeAddons.Steam)=="Needs Millennium"&&AppThemeAddons.Help(AppThemeAddons.Steam).Contains("steambrew.app"),
                    "Steam without Millennium explains that Millennium is needed and where to get it");
                AppThemeConsent.SteamLocator=()=>null;
                Check(AppThemeAddons.Unavailable(AppThemeAddons.Steam)=="Steam not found"&&AppThemeAddons.Help(AppThemeAddons.Discord)==null,"A PC without Steam says so");
                AppThemeAddons.StudioPath=Path.Combine(dir,"missing","Studio.exe");
                AppThemeAddons.Set(AppThemeAddons.Steam,true);
                Check(AppThemeAddons.Enabled(AppThemeAddons.Steam)&&File.ReadAllText(Files.Profile).Contains("\"steam\":true")&&!File.ReadAllText(Files.Profile).Contains("discord"),
                    "Turning the Steam theme on records only steam");
                AppThemeAddons.Set(AppThemeAddons.Steam,false);
                Check(!AppThemeAddons.Enabled(AppThemeAddons.Steam)&&File.ReadAllText(Files.Profile).Contains("\"steam\":false"),"Turning the Steam theme off records an explicit off");
            }finally{AppThemeConsent.SteamLocator=savedSteam;}

            // Profile size limit shared with Studio and the runtime.
            string before=File.ReadAllText(Files.Profile);
            bool refused=false;
            try{Files.UpdateProfile(model=>{model["padding"]=new string('é',600*1024);return true;});}catch(InvalidDataException){refused=true;}
            Check(refused&&File.ReadAllText(Files.Profile)==before,"Addons never writes a layout over 1 MiB");
        }finally{
            AppThemeAddons.AppData=savedAppData;AppThemeAddons.Home=savedHome;AppThemeAddons.StudioPath=savedStudio;AppThemeAddons.ApplyTimeout=savedTimeout;LidFoldSettings.StateFile=savedLidState;
            Thread.Sleep(3500); // let the stand-in Studio finish before the folder is removed
        }
    }
    // Keyboard and font conventions that do not need a visible window.
    static void Interface(){
        using(var f=new System.Windows.Forms.Form()){
            var ok=new DesktopStudio.Chrome.SurfaceButton{Text="OK",DialogResult=System.Windows.Forms.DialogResult.OK};
            Browser.DialogButtons(f,ok,false);
            var cancel=f.CancelButton as System.Windows.Forms.Button;
            Check(cancel!=null&&cancel.DialogResult==System.Windows.Forms.DialogResult.Cancel&&cancel.Text=="Cancel"&&f.AcceptButton==null,"Dialogs close with Esc through a Cancel button");
            Browser.DialogButtons(f,new DesktopStudio.Chrome.SurfaceButton{Text="Load"},true);
            Check(f.AcceptButton!=null,"Single-line dialogs accept Enter");
        }
        var icons=DesktopStudio.Chrome.Surface.IconFontName;
        Check(icons=="Segoe Fluent Icons"||icons=="Segoe MDL2 Assets","Icon font follows Studio: Segoe Fluent Icons, then Segoe MDL2 Assets");
        // The focus ring is drawn in the text colour, distinct from the light Prominent fill and the dark base.
        using(var bitmap=new System.Drawing.Bitmap(120,40))
        using(var g=System.Drawing.Graphics.FromImage(bitmap)){
            g.Clear(DesktopStudio.Chrome.Surface.Base);
            DesktopStudio.Chrome.Surface.PaintShape(g,new System.Drawing.RectangleF(4,4,112,32),13,DesktopStudio.Chrome.Surface.Accent,System.Drawing.Color.Transparent);
            DesktopStudio.Chrome.Surface.PaintFocusRing(g,new System.Drawing.RectangleF(0,0,120,40),15);
            var ring=bitmap.GetPixel(60,1);var gap=bitmap.GetPixel(60,3);var fill=bitmap.GetPixel(60,20);
            Check(ring.R>230&&gap.R<60&&Math.Abs(fill.R-ring.R)>10,"Focus ring is separated from the button fill");
        }
    }
    public static void Run(){
        Check(Host.RetryAfterSeconds(1)==5 && Host.RetryAfterSeconds(2)==30 && Host.RetryAfterSeconds(3)==120 &&
              Host.RetryAfterSeconds(4)==600 && Host.RetryAfterSeconds(40)==600,"A worker that misses its frame budget retries with capped backoff");
        Check(Worker.FirstFrameMs>Worker.FrameMs,"A freshly started worker gets a longer first-frame budget");
        string dir=Path.Combine(Path.GetTempPath(),"studio-addons-test-"+Guid.NewGuid().ToString("N"));Directory.CreateDirectory(dir);
        string save=Files.Profile;Files.Profile=Path.Combine(dir,"layout.json");
        try{
            var catalog=Path.Combine(Files.Bin,"catalog");var safe=Files.Catalog(catalog,"isolated").packages.Single(p=>p.manifest.id=="studio.uptime");
            var native=Files.Catalog(catalog,"native").packages.Single(p=>p.manifest.id=="studio.memory");var settings=Files.Load();
            AppThemeChecks(dir);
            var lookalike=new Manifest{api=1,id="studio.uptime",name="System uptime",publisher="Desktop Studio",version="9.9.9",kind="isolated"};
            Check(AppThemeAddons.Verified(AppThemeAddons.Spotify)&&AppThemeAddons.Verified(safe.manifest)&&!AppThemeAddons.Verified(lookalike),"Verified badges");
            Interface();
            CrashLog.SelfTest("addons");
            File.Delete(Files.Profile);
            bool refused=false;try{Files.Install(Path.Combine(catalog,native.file),settings,native);}catch(InvalidOperationException){refused=true;}Check(refused,"Native default gate");
            var copy=Path.Combine(dir,"test-catalog");Directory.CreateDirectory(copy);foreach(var suffix in new[]{".json",".json.sig"})File.Copy(Path.Combine(catalog,"isolated"+suffix),Path.Combine(copy,"isolated"+suffix));
            File.AppendAllText(Path.Combine(copy,"isolated.json")," ");refused=false;try{Files.Catalog(copy,"isolated");}catch(InvalidDataException){refused=true;}Check(refused,"Changed catalog signature rejection");
            ThemePackages(dir);
            var wasm=Files.Install(Path.Combine(catalog,safe.file),settings,safe);
            var altered=Files.Inspect(Path.Combine(catalog,safe.file));altered.publisher="Changed publisher";refused=false;
            try{Files.Install(Path.Combine(catalog,safe.file),settings,new Package{manifest=altered,sha256=safe.sha256});}catch(InvalidDataException){refused=true;}
            Check(refused,"Installed package must match the permissions and publisher shown to the user");
            using(var w=new Worker(wasm)){var result=w.Next();Check(result.text.EndsWith(" min"),"Isolated widget output");Check(w.Next().text.EndsWith(" min"),"Persistent worker update");}
            Files.Write(Files.Profile,"{\"version\":1,\"widgets\":[]}");Browser.Add(wasm.manifest);Check(File.ReadAllText(Files.Profile).Contains("studio.uptime"),"Editor insertion");
            settings=Files.Load();settings.allowNative=true;Files.Save(settings);var installed=Files.Install(Path.Combine(catalog,native.file),settings,native);settings=Files.Load();
            using(var w=new Worker(installed)){Check(w.Next().value.HasValue,"Native DLL rendered memory");}
            var state=Path.Combine(dir,"addons-session");Directory.CreateDirectory(state);string demand=Path.Combine(state,"demand.json"),values=Path.Combine(state,"values.json");
            Files.Write(demand,"{\"ids\":[\"studio.uptime\",\"studio.memory\"]}");
            using(var parent=Process.GetCurrentProcess())
            using(var host=Process.Start(new ProcessStartInfo(Path.Combine(Files.Bin,"Addons.exe"),"--serve "+Files.Arg(state)+" --parent "+parent.Id){UseShellExecute=false,CreateNoWindow=true})){
                try{
                    Wait(values,f=>f.Count==2&&f["studio.uptime"].text.EndsWith(" min")&&f["studio.memory"].value.HasValue);
                    Files.Write(Path.Combine(state,"input","test.json"),"{\"id\":\"studio.memory\",\"instance\":\"sample\",\"action\":\"click\"}");
                    Wait(values,f=>f["studio.memory"].label=="Used memory");
                    settings.allowNative=false;Files.Save(settings);
                    Wait(values,f=>f.Count==2&&f["studio.memory"].text=="Disabled");
                    Files.Write(demand,"{\"ids\":[]}");Wait(values,f=>f.Count==0);
                }finally{if(!host.HasExited){host.Kill();host.WaitForExit(3000);}}
            }
        }finally{Files.Profile=save;Directory.Delete(dir,true);}
    }
}}

