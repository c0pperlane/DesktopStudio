using System;
using System.Collections.Generic;
using System.ComponentModel;
using System.IO;
using System.Linq;
using System.Runtime.InteropServices;
using System.Text.RegularExpressions;
using System.Web.Script.Serialization;
using System.Windows;
using System.Windows.Automation;
using System.Windows.Controls;
using System.Windows.Media;
using System.Windows.Media.Imaging;
using Microsoft.Win32;
using Json=System.Collections.Generic.Dictionary<string,object>;

namespace DesktopStudio
{
    // The profile's "wallpaper" object. A video plays behind the desktop icons in a Panels host.
    // A still image is applied as the ordinary Windows wallpaper and is not stored in the profile.
    internal static class WallpaperSettings
    {
        internal static readonly string[] Fits={"fill","fit","stretch","center"};
        internal static readonly string[] FitNames={"Fill","Fit","Stretch","Center"};
        internal static readonly string[] VideoTypes={".mp4",".m4v",".mov",".wmv",".avi",".webm",".mkv"};
        internal static readonly string[] ImageTypes={".jpg",".jpeg",".png",".bmp",".gif",".tif",".tiff",".jxr",".webp"};

        internal static Json Get(Json layout){object v;return layout.TryGetValue("wallpaper",out v)?v as Json:null;}
        internal static bool IsVideo(Json layout){var w=Get(layout);return w!=null && Format.S(w,"kind")=="video";}
        internal static void Validate(Json layout)
        {
            DynamicWallpapers.Validate(layout);
            AppThemes.Validate(layout);
            LidFoldSettings.Validate(layout);
            if(layout.ContainsKey("blurMode") && !new[]{"auto","live","desktop"}.Contains(Format.S(layout,"blurMode")))
                throw new FormatException("Blur source must be auto, live or desktop.");
            object raw;
            if(!layout.TryGetValue("wallpaper",out raw))return;
            var w=raw as Json;
            if(w==null)throw new FormatException("The wallpaper setting must be an object.");
            if(Format.S(w,"kind")!="video")throw new FormatException("Choose a video wallpaper or remove the wallpaper setting.");
            string path=Format.S(w,"path");
            if(path.Length==0 || path.Length>2048 || !Path.IsPathRooted(path))throw new FormatException("A video wallpaper needs a full file path.");
            if(w.ContainsKey("fit") && !Fits.Contains(Format.S(w,"fit")))throw new FormatException("Choose fill, fit, stretch or center for the wallpaper.");
            if(w.ContainsKey("pauseCovered") && !(w["pauseCovered"] is bool))throw new FormatException("Pause while covered must be on or off.");
            foreach(var key in new[]{"title","source"})
                if(w.ContainsKey(key) && (!(w[key] is string) || Format.S(w,key).Length>260))throw new FormatException("Invalid wallpaper "+key+".");
        }
        internal static Json Video(string path,string fit,string title,string source)
        {
            var w=new Json{{"kind","video"},{"path",path},{"fit",Fits.Contains(fit)?fit:"fill"},{"pauseCovered",true}};
            if(!String.IsNullOrEmpty(title))w["title"]=title.Length>260?title.Substring(0,260):title;
            if(!String.IsNullOrEmpty(source))w["source"]=source;
            return w;
        }

        // Windows 11 24H2 (build 26100) composes only layered children behind the desktop icons.
        // The current video host cannot provide one there, so playback is offered on earlier builds.
        internal static int WindowsBuild()
        {
            try{
                using(var key=Registry.LocalMachine.OpenSubKey(@"SOFTWARE\Microsoft\Windows NT\CurrentVersion")){
                    int build;return key!=null && Int32.TryParse(key.GetValue("CurrentBuildNumber") as string,out build)?build:0;
                }
            }catch(System.Security.SecurityException){return 0;}catch(UnauthorizedAccessException){return 0;}catch(IOException){return 0;}
        }
        internal static bool VideoPlaybackAvailable{get{int build=WindowsBuild();return build>0 && build<26100;}}
        [DllImport("user32.dll",CharSet=CharSet.Unicode,SetLastError=true)]
        static extern bool SystemParametersInfo(int action,int param,string value,int flags);
        internal static string WindowsStyle(string fit){return fit=="fit"?"6":fit=="stretch"?"2":fit=="center"?"0":"10";}
        // SPI_SETDESKWALLPAPER with SPIF_UPDATEINIFILE | SPIF_SENDWININICHANGE.
        internal static void SetWindowsImage(string path,string fit)
        {
            using(var key=Registry.CurrentUser.CreateSubKey(@"Control Panel\Desktop")){
                key.SetValue("WallpaperStyle",WindowsStyle(fit));
                key.SetValue("TileWallpaper","0");
            }
            if(!SystemParametersInfo(20,0,path,3))throw new Win32Exception(Marshal.GetLastWin32Error());
        }
    }

    // Wallpaper Engine keeps each wallpaper in a folder with project.json. Video projects can play in
    // Desktop Studio. Scene, web and application projects need Wallpaper Engine's own renderer.
    internal sealed class EngineWallpaper
    {
        internal string Title="",Type="",Folder="",File="",Preview="";
        internal bool Playable{get{return Type=="video" && File.Length>0 && System.IO.File.Exists(File) &&
            WallpaperSettings.VideoTypes.Contains(Path.GetExtension(File).ToLowerInvariant());}}
    }
    internal static class WallpaperEngineLibrary
    {
        static List<EngineWallpaper> cached;
        internal static IEnumerable<string> SteamRoots()
        {
            var roots=new List<string>();
            Action<RegistryKey,string,string> read=(hive,path,name)=>{
                try{using(var key=hive.OpenSubKey(path)){var v=key==null?null:key.GetValue(name) as string;if(!String.IsNullOrEmpty(v))roots.Add(v.Replace('/','\\'));}}
                catch(System.Security.SecurityException){}catch(UnauthorizedAccessException){}catch(IOException){}
            };
            read(Registry.CurrentUser,@"Software\Valve\Steam","SteamPath");
            read(Registry.LocalMachine,@"SOFTWARE\WOW6432Node\Valve\Steam","InstallPath");
            read(Registry.LocalMachine,@"SOFTWARE\Valve\Steam","InstallPath");
            roots.Add(Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.ProgramFilesX86),"Steam"));
            return roots;
        }
        // Each Steam root lists its libraries in steamapps\libraryfolders.vdf.
        internal static List<string> Libraries(IEnumerable<string> steamRoots)
        {
            var libraries=new List<string>();
            foreach(var root in steamRoots){
                if(!Directory.Exists(root))continue;
                libraries.Add(root);
                string vdf=Path.Combine(root,"steamapps","libraryfolders.vdf");
                try{
                    if(System.IO.File.Exists(vdf))
                        foreach(Match m in Regex.Matches(System.IO.File.ReadAllText(vdf),"\"path\"\\s+\"([^\"]+)\""))
                            libraries.Add(m.Groups[1].Value.Replace("\\\\","\\"));
                }catch(IOException){}catch(UnauthorizedAccessException){}
            }
            return libraries.Select(p=>{try{return Path.GetFullPath(p).TrimEnd('\\');}catch(Exception){return null;}})
                .Where(p=>p!=null && Directory.Exists(p)).Distinct(StringComparer.OrdinalIgnoreCase).ToList();
        }
        static IEnumerable<string> ProjectFolders(string library)
        {
            foreach(var parent in new[]{
                Path.Combine(library,"steamapps","workshop","content","431960"),
                Path.Combine(library,"steamapps","common","wallpaper_engine","projects","myprojects"),
                Path.Combine(library,"steamapps","common","wallpaper_engine","projects","defaultprojects")}){
                string[] folders;
                try{folders=Directory.Exists(parent)?Directory.GetDirectories(parent):new string[0];}
                catch(IOException){continue;}catch(UnauthorizedAccessException){continue;}
                foreach(var folder in folders)yield return folder;
            }
        }
        internal static EngineWallpaper ReadProject(string folder)
        {
            string file=Path.Combine(folder,"project.json");
            try{
                var info=new FileInfo(file);
                if(!info.Exists || info.Length>1024*1024)return null;
                var project=new JavaScriptSerializer().DeserializeObject(System.IO.File.ReadAllText(file)) as Json;
                if(project==null)return null;
                Func<string,string> local=name=>{
                    string value=Format.S(project,name);
                    if(value.Length==0 || value.IndexOfAny(Path.GetInvalidPathChars())>=0)return "";
                    string full=Path.GetFullPath(Path.Combine(folder,value));
                    // Keep referenced files inside the project folder.
                    return full.StartsWith(Path.GetFullPath(folder).TrimEnd('\\')+"\\",StringComparison.OrdinalIgnoreCase)?full:"";
                };
                string title=Format.S(project,"title").Trim();
                return new EngineWallpaper{Title=title.Length>0?title:Path.GetFileName(folder),Type=Format.S(project,"type").ToLowerInvariant(),
                    Folder=folder,File=local("file"),Preview=local("preview")};
            }catch(ArgumentException){return null;}catch(InvalidOperationException){return null;}
            catch(IOException){return null;}catch(UnauthorizedAccessException){return null;}catch(NotSupportedException){return null;}
        }
        internal static List<EngineWallpaper> Discover(IEnumerable<string> steamRoots)
        {
            return Libraries(steamRoots).SelectMany(ProjectFolders).Select(ReadProject).Where(p=>p!=null)
                .OrderByDescending(p=>p.Playable).ThenBy(p=>p.Title,StringComparer.CurrentCultureIgnoreCase).ToList();
        }
        internal static List<EngineWallpaper> Cached(bool rescan)
        {
            if(cached==null || rescan)cached=Discover(SteamRoots());
            return cached;
        }

        internal static void SelfTest()
        {
            string root=Path.Combine(Path.GetTempPath(),"desktop-studio-we-"+Guid.NewGuid().ToString("N"));
            try{
                string steam=Path.Combine(root,"Steam"),extra=Path.Combine(root,"Games");
                Directory.CreateDirectory(Path.Combine(steam,"steamapps"));
                System.IO.File.WriteAllText(Path.Combine(steam,"steamapps","libraryfolders.vdf"),
                    "\"libraryfolders\"\n{\n\t\"0\"\n\t{\n\t\t\"path\"\t\t\""+steam.Replace("\\","\\\\")+"\"\n\t}\n\t\"1\"\n\t{\n\t\t\"path\"\t\t\""+extra.Replace("\\","\\\\")+"\"\n\t}\n}\n");
                Func<string,string,string,string,string> project=(library,id,json,media)=>{
                    string folder=Path.Combine(library,"steamapps","workshop","content","431960",id);
                    Directory.CreateDirectory(folder);
                    System.IO.File.WriteAllText(Path.Combine(folder,"project.json"),json);
                    if(media!=null)System.IO.File.WriteAllBytes(Path.Combine(folder,media),new byte[16]);
                    return folder;
                };
                project(steam,"101","{\"title\":\"Rain City\",\"type\":\"Video\",\"file\":\"rain.mp4\",\"preview\":\"preview.jpg\"}","rain.mp4");
                project(extra,"202","{\"title\":\"Particles\",\"type\":\"scene\",\"file\":\"scene.pkg\"}","scene.pkg");
                project(extra,"303","{\"title\":\"Escape\",\"type\":\"video\",\"file\":\"..\\\\..\\\\outside.mp4\"}",null);
                project(extra,"404","{not json",null);
                var found=Discover(new[]{steam});
                if(found.Count!=3)throw new InvalidOperationException("Wallpaper Engine discovery should read three valid projects.");
                if(!found[0].Playable || found[0].Title!="Rain City" || !found[0].Preview.EndsWith("preview.jpg"))
                    throw new InvalidOperationException("A video project must be listed first and playable.");
                if(found.Any(p=>p.Title=="Particles" && p.Playable))throw new InvalidOperationException("A scene project cannot play in Desktop Studio.");
                if(found.Any(p=>p.Title=="Escape" && (p.File.Length>0 || p.Playable)))throw new InvalidOperationException("A project file outside its folder must be ignored.");
                var layout=Format.Preset(Format.Presets[0]);
                layout["wallpaper"]=WallpaperSettings.Video(found[0].File,"fit",found[0].Title,"wallpaperEngine");
                var loaded=Format.Parse(Format.JsonText(layout));
                if(!WallpaperSettings.IsVideo(loaded) || Format.S(WallpaperSettings.Get(loaded),"fit")!="fit")
                    throw new InvalidOperationException("A video wallpaper must survive a profile round trip.");
                foreach(var bad in new Json[]{new Json{{"kind","image"},{"path",found[0].File}},new Json{{"kind","video"},{"path","relative.mp4"}},
                    new Json{{"kind","video"},{"path",found[0].File},{"fit","tile"}},new Json{{"kind","video"},{"path",found[0].File},{"pauseCovered","yes"}}}){
                    layout["wallpaper"]=bad;bool refused=false;
                    try{Format.Parse(Format.JsonText(layout));}catch(FormatException){refused=true;}
                    if(!refused)throw new InvalidOperationException("An invalid wallpaper setting was accepted.");
                }
                if(WallpaperSettings.WindowsStyle("fill")!="10" || WallpaperSettings.WindowsStyle("fit")!="6" ||
                   WallpaperSettings.WindowsStyle("stretch")!="2" || WallpaperSettings.WindowsStyle("center")!="0")
                    throw new InvalidOperationException("Windows wallpaper styles are wrong.");
            }finally{try{Directory.Delete(root,true);}catch(IOException){}catch(UnauthorizedAccessException){}}
        }
    }

    internal sealed partial class Editor
    {
        // Wallpaper page: one source at a time (Image | Video | Dynamic), opening on the one in use.
        string wallpaperSource;
        void WallpaperPage()
        {
            string inUse=WallpaperSettings.IsVideo(layout)?"video":DynamicWallpapers.Setting(layout)!=null?"dynamic":"image";
            if(wallpaperSource==null)wallpaperSource=inUse;
            string[] keys={"image","video","dynamic"},labels={"Image","Video","Dynamic"};
            PageTabs(keys,labels,wallpaperSource,i=>{wallpaperSource=keys[i];Refresh();},"Wallpaper source",true,inUse);
            WallpaperInspector();
            Page("dynamic",DynamicWallpaperGallery,wallpaperSource);
        }
        void WallpaperInspector()
        {
            var paper=WallpaperSettings.Get(layout);
            bool video=WallpaperSettings.IsVideo(layout);
            string fit=video?Format.S(paper,"fit","fill"):"fill";
            string current=video?(Format.S(paper,"title").Length>0?Format.S(paper,"title"):Path.GetFileName(Format.S(paper,"path"))):"Windows wallpaper";
            Page("image",delegate{
            Section("Image");
            Explain(video?"A video is playing. Choosing an image replaces it.":DynamicWallpapers.Setting(layout)!=null?"A dynamic wallpaper is in use. Choosing an image stops its redraws.":current);
            Select("Fit",WallpaperSettings.FitNames,Math.Max(0,Array.IndexOf(WallpaperSettings.Fits,wallpaperFit)),i=>{
                wallpaperFit=WallpaperSettings.Fits[i];Note("The next image uses "+WallpaperSettings.FitNames[i]+".");
            });
            Button("Choose image…",()=>{
                var dialog=new OpenFileDialog{Title="Choose a wallpaper image",
                    Filter="Images|"+String.Join(";",WallpaperSettings.ImageTypes.Select(t=>"*"+t))};
                if(dialog.ShowDialog(window)!=true)return;
                try{
                    WallpaperSettings.SetWindowsImage(dialog.FileName,wallpaperFit);
                    // A chosen image replaces a dynamic wallpaper, which would otherwise be drawn again.
                    if(video || DynamicWallpapers.Setting(layout)!=null)
                        Change(()=>{layout.Remove("wallpaper");layout.Remove("dynamicWallpaper");},"Set "+Path.GetFileName(dialog.FileName)+" as the Windows wallpaper.");
                    else{Refresh();Note("Set "+Path.GetFileName(dialog.FileName)+" as the Windows wallpaper.");}
                }catch(Exception e){Note("Windows did not accept the image. "+e.GetBaseException().Message);}
            });
            },wallpaperSource);
            Page("video",delegate{
            Section("Video");
            Explain(video?"Video · "+current:"No video wallpaper is playing.");
            if(video && !File.Exists(Format.S(paper,"path")))Explain("The video file can no longer be found. Choose another video or use the Windows wallpaper.");
            if(video)Select("Video fit",WallpaperSettings.FitNames,Math.Max(0,Array.IndexOf(WallpaperSettings.Fits,fit)),
                i=>Change(()=>WallpaperSettings.Get(layout)["fit"]=WallpaperSettings.Fits[i],"Updated the wallpaper fit."));
            bool playable=WallpaperSettings.VideoPlaybackAvailable;
            var chooseVideo=new Button{Content="Choose video…",HorizontalAlignment=HorizontalAlignment.Stretch,HorizontalContentAlignment=HorizontalAlignment.Left,
                Margin=new Thickness(0,4,0,0),IsEnabled=playable};
            chooseVideo.Click+=delegate{
                var dialog=new OpenFileDialog{Title="Choose a video wallpaper",
                    Filter="Videos|"+String.Join(";",WallpaperSettings.VideoTypes.Select(t=>"*"+t))};
                if(dialog.ShowDialog(window)!=true)return;
                string file=dialog.FileName;
                Change(()=>{layout.Remove("dynamicWallpaper");layout["wallpaper"]=WallpaperSettings.Video(file,video?fit:wallpaperFit,Path.GetFileNameWithoutExtension(file),"file");},
                    "Playing "+Path.GetFileName(file)+" behind the desktop icons after Apply to desktop.");
            };
            Side.Children.Add(chooseVideo);
            if(!playable)Explain("Video wallpapers are not available on this Windows build yet. Windows 11 24H2 only shows layered windows behind the desktop icons, and Desktop Studio's video player cannot create one there.");
            if(video){
                Check("Pause when covered",Format.B(paper,"pauseCovered",true),
                    v=>Change(()=>WallpaperSettings.Get(layout)["pauseCovered"]=v,"Updated wallpaper playback."));
                Button("Use Windows wallpaper",()=>Change(()=>layout.Remove("wallpaper"),"Removed the video wallpaper."));
            }
            EngineLibrary(video?Format.S(paper,"path"):"",video?fit:wallpaperFit);
            },wallpaperSource);
        }
        string wallpaperFit="fill";
        bool engineExpanded;
        void EngineLibrary(string playing,string fit)
        {
            var items=WallpaperEngineLibrary.Cached(false);
            var list=new StackPanel{Margin=new Thickness(0,4,0,0)};
            var expander=new Expander{Header="Wallpaper Engine ("+items.Count(i=>i.Playable)+" playable)",Content=list,IsExpanded=engineExpanded,
                Foreground=SystemParameters.HighContrast?SystemColors.WindowTextBrush:Brush("#BABABA"),Margin=new Thickness(0,8,0,2)};
            expander.Expanded+=delegate{engineExpanded=true;};expander.Collapsed+=delegate{engineExpanded=false;};
            Side.Children.Add(expander);
            if(items.Count==0){
                var none=Text("No Wallpaper Engine wallpapers were found in your Steam libraries.",12,false);
                none.TextWrapping=TextWrapping.Wrap;none.TextTrimming=TextTrimming.None;none.Foreground=Brush("#BDBDBD");list.Children.Add(none);
            }
            foreach(var item in items.Take(200)){
                var row=new DockPanel();
                var thumb=Thumbnail(item.Preview);
                if(thumb!=null){DockPanel.SetDock(thumb,Dock.Left);row.Children.Add(thumb);}
                var words=new StackPanel{VerticalAlignment=VerticalAlignment.Center};
                words.Children.Add(Text(item.Title,12,String.Equals(item.File,playing,StringComparison.OrdinalIgnoreCase)));
                var kind=Text(item.Playable?"Video":item.Type.Length==0?"Unknown type":Char.ToUpperInvariant(item.Type[0])+item.Type.Substring(1)+" · needs Wallpaper Engine",11,false);
                kind.Foreground=Brush("#A8A8A8");words.Children.Add(kind);row.Children.Add(words);
                bool canPlay=item.Playable && WallpaperSettings.VideoPlaybackAvailable;
                var button=new Button{Content=row,HorizontalContentAlignment=HorizontalAlignment.Stretch,Padding=new Thickness(6,4,6,4),Margin=new Thickness(0,1,0,1),
                    IsEnabled=canPlay,ToolTip=canPlay?"Play behind the desktop icons":item.Playable?"Video wallpapers are not available on this Windows build yet.":
                    "Scene, web and application wallpapers need Wallpaper Engine's renderer."};
                AutomationProperties.SetName(button,item.Title+(item.Playable?", video":", not playable"));
                var chosen=item;
                button.Click+=delegate{Change(()=>layout["wallpaper"]=WallpaperSettings.Video(chosen.File,fit,chosen.Title,"wallpaperEngine"),
                    "Playing "+chosen.Title+" behind the desktop icons after Apply to desktop.");};
                list.Children.Add(button);
            }
            var rescan=new Button{Content="Search again",HorizontalAlignment=HorizontalAlignment.Left,Margin=new Thickness(0,4,0,0)};
            rescan.Click+=delegate{WallpaperEngineLibrary.Cached(true);engineExpanded=true;Refresh();Note("Searched your Steam libraries for Wallpaper Engine wallpapers.");};
            list.Children.Add(rescan);
        }
        static FrameworkElement Thumbnail(string path)
        {
            if(String.IsNullOrEmpty(path) || !File.Exists(path))return null;
            try{
                var image=new BitmapImage();
                image.BeginInit();image.UriSource=new Uri(path);image.DecodePixelWidth=72;image.CacheOption=BitmapCacheOption.OnLoad;image.EndInit();image.Freeze();
                return new Border{Width=48,Height=30,CornerRadius=new CornerRadius(5),Margin=new Thickness(0,0,8,0),ClipToBounds=true,
                    Child=new Image{Source=image,Stretch=Stretch.UniformToFill}};
            }catch(Exception){return null;}
        }
    }
}
