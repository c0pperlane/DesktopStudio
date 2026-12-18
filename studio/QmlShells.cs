using System;
using System.Collections;
using System.Collections.Generic;
using System.Diagnostics;
using System.IO;
using System.IO.Compression;
using System.Linq;
using System.Runtime.InteropServices;
using System.Text;
using System.Threading;
using System.Threading.Tasks;
using System.Web.Script.Serialization;
using Json = System.Collections.Generic.Dictionary<string, object>;

namespace DesktopStudio
{
    // QML shells (docs\quickshell-plan.md §7 and §8, qmlhost\CONTRACT.md): one folder per shell under
    // %LOCALAPPDATA%\DesktopStudio\qml-shells, holding shell.json, config\ (the user's QML), home\ (a fake
    // HOME), logs\qml.log, and the status.json and diagnostics.json that QmlHost writes.
    // This file has no UI: QmlShellsPage.cs draws the QML Dotfiles workspace and settings subsections.
    internal sealed class QmlShell
    {
        internal string Id, Dir;
        internal Json Manifest;
        internal string Name{get{string n=Format.S(Manifest,"name");return n.Length>0?n:Id;}}
        internal bool Enabled{get{return Format.B(Manifest,"enabled",false);}}
        internal bool Acknowledged{get{return Format.B(Manifest,"acknowledged",false);}}
        internal string SourceKind{get{
            var src=Manifest!=null && Manifest.ContainsKey("source")?Manifest["source"] as Json:null;
            return src==null?"":Format.S(src,"kind");
        }}
        internal bool IsCustom{get{string k=SourceKind;return k=="template" || k=="custom" || k.Length==0;}}
        internal string Category{get{return IsCustom?"Custom":"Imported";}}
        internal string ManifestPath{get{return Path.Combine(Dir,"shell.json");}}
        internal string ConfigDir{get{return Path.Combine(Dir,"config");}}
        internal string HomeDir{get{return Path.Combine(Dir,"home");}}
        internal string HyprDir{get{return Path.Combine(Dir,"home",".config","hypr");}}
        internal bool HasHyprConfig{get{
            try{return Directory.Exists(HyprDir) && Directory.EnumerateFiles(HyprDir,"*",SearchOption.AllDirectories).Any();}
            catch(Exception){return false;}
        }}
        internal string SettingsQmlPath{get{return Path.Combine(ConfigDir,"settings.qml");}}
        internal bool HasSettingsQml{get{return File.Exists(SettingsQmlPath);}}
        internal string WelcomeQmlPath{get{return Path.Combine(ConfigDir,"welcome.qml");}}
        internal bool HasWelcomeQml{get{return File.Exists(WelcomeQmlPath);}}
        internal bool HasEnd4Families{get{
            return File.Exists(Path.Combine(ConfigDir,"panelFamilies","WaffleFamily.qml")) ||
                   File.Exists(Path.Combine(ConfigDir,"modules","waffle","bar","WaffleBar.qml"));
        }}
        internal string StatusPath{get{return Path.Combine(Dir,"status.json");}}
        internal string DiagnosticsPath{get{return Path.Combine(Dir,"diagnostics.json");}}
        internal string LogPath{get{return Path.Combine(Dir,"logs","qml.log");}}
        // The named event QmlHost --run waits on; setting it stops the shell (Studio's preview Stop).
        internal string StopEventName{get{return QmlShells.StopEventPrefix+Id;}}
    }

    // What QmlHost reported in status.json; State is "" when the shell has never run.
    internal sealed class QmlShellStatus
    {
        internal string State="",LastReload="";
        internal int Pid,Generation,Warnings;
        internal readonly List<QmlShellError> Errors=new List<QmlShellError>();
        internal string Problem;
    }
    internal sealed class QmlShellError
    {
        internal string File="",Message="";internal int Line,Column;
        internal string Where{get{return File+(Line>0?":"+Line+(Column>0?":"+Column:""):"");}}
    }

    // One row of diagnostics.json (imports, types or commands).
    internal sealed class QmlDiagnostic
    {
        internal string Kind,Name,Support,Note="";
        internal int Count;
        internal readonly List<string> Files=new List<string>();
    }
    internal sealed class QmlDiagnostics
    {
        internal int QmlFiles;
        internal readonly List<QmlDiagnostic> Items=new List<QmlDiagnostic>();
        internal readonly Dictionary<string,int> Summary=new Dictionary<string,int>();
        internal string Problem;
        // Rows that need attention, grouped missing, stub, partial (commands: missing only).
        internal IEnumerable<IGrouping<string,QmlDiagnostic>> Attention()
        {
            string[] order={"missing","stub","partial"};
            return Items.Where(i=>order.Contains(i.Support)).OrderBy(i=>Array.IndexOf(order,i.Support)).ThenByDescending(i=>i.Count)
                .GroupBy(i=>i.Support);
        }
    }

    internal sealed class QmlCheckResult
    {
        internal bool Ran,TimedOut;internal int ExitCode=-1;internal string Message="",Output="";
    }

    // Raised when an archive or folder holds more than one shell: the caller picks one of Candidates.
    internal sealed class QmlShellChoiceException : Exception
    {
        internal readonly IList<string> Candidates;
        internal QmlShellChoiceException(IList<string> candidates):base("This archive holds "+candidates.Count+" QML shells. Choose one to import."){Candidates=candidates;}
    }

    internal static class QmlShells
    {
        internal const string RootVariable="DESKTOPSTUDIO_QML_SHELLS_ROOT";
        internal const string HostVariable="DESKTOPSTUDIO_QMLHOST";
        internal const string StopEventPrefix="DesktopStudio.QmlHost.Stop.";
        internal const int MaxEntries=20000;
        internal const long MaxTotalBytes=256L<<20,MaxFileBytes=64L<<20;
        // Tests point these somewhere else; null means the environment or the default.
        internal static string RootOverride,HostOverride;

        internal static string Root
        {
            get{
                if(!String.IsNullOrEmpty(RootOverride))return RootOverride;
                string env=Environment.GetEnvironmentVariable(RootVariable);
                if(!String.IsNullOrEmpty(env))return Path.GetFullPath(env);
                return Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData),"DesktopStudio","qml-shells");
            }
        }

        // QmlHost.exe next to Studio.exe or configured via DESKTOPSTUDIO_QMLHOST. Null when there is none.
        internal static string FindHost()
        {
            if(HostOverride!=null)return File.Exists(HostOverride)?HostOverride:null;
            var candidates=new List<string>();
            string env=Environment.GetEnvironmentVariable(HostVariable);
            if(!String.IsNullOrEmpty(env))candidates.Add(env);
            candidates.Add(Path.Combine(AppDomain.CurrentDomain.BaseDirectory,"QmlHost.exe"));
            return candidates.FirstOrDefault(File.Exists);
        }

        // ---- Listing and manifests -------------------------------------------------------------

        internal static List<QmlShell> List()
        {
            var shells=new List<QmlShell>();
            string root=Root;
            if(!Directory.Exists(root))return shells;
            foreach(string dir in Directory.GetDirectories(root).OrderBy(d=>d,StringComparer.OrdinalIgnoreCase)){
                string id=Path.GetFileName(dir);
                if(id.StartsWith(".",StringComparison.Ordinal) || !ValidId(id))continue;
                var shell=Load(dir);if(shell!=null)shells.Add(shell);
            }
            return shells.OrderBy(s=>s.Name,StringComparer.CurrentCultureIgnoreCase).ToList();
        }

        internal static QmlShell Load(string dir)
        {
            string file=Path.Combine(dir,"shell.json");
            if(!File.Exists(file))return null;
            Json manifest;
            try{manifest=ParseObject(ReadShared(file));}catch(Exception){manifest=null;}
            if(manifest==null)manifest=new Json{{"version",1},{"name",Path.GetFileName(dir)+" (unreadable shell.json)"}};
            return new QmlShell{Id=Path.GetFileName(dir),Dir=dir,Manifest=manifest};
        }

        internal static QmlShell Find(string id){return List().FirstOrDefault(s=>s.Id==id);}

        internal static QmlShell ActiveShell()
        {
            var all=List();
            return all.FirstOrDefault(s=>s.Enabled && s.Acknowledged) ?? all.FirstOrDefault(s=>s.Enabled);
        }

        internal static void Save(QmlShell shell){WriteText(shell.ManifestPath,Format.JsonText(shell.Manifest));}

        internal static bool ValidId(string id)
        {
            return !String.IsNullOrEmpty(id) && id.Length<=64 && id.All(c=>(c>='a'&&c<='z')||(c>='0'&&c<='9')||c=='-') && id[0]!='-';
        }

        // Lowercase [a-z0-9-] from the name, unique among the folders in the root.
        internal static string MakeId(string name,string root=null)
        {
            root=root??Root;
            var b=new StringBuilder();
            foreach(char raw in (name??"").Normalize(NormalizationForm.FormD).ToLowerInvariant()){
                char c=raw;
                if((c>='a'&&c<='z')||(c>='0'&&c<='9'))b.Append(c);
                else if(System.Globalization.CharUnicodeInfo.GetUnicodeCategory(c)==System.Globalization.UnicodeCategory.NonSpacingMark)continue;
                else if(b.Length>0 && b[b.Length-1]!='-')b.Append('-');
            }
            string stem=b.ToString().Trim('-');
            if(stem.Length>40)stem=stem.Substring(0,40).TrimEnd('-');
            if(stem.Length==0)stem="shell";
            string id=stem;
            for(int n=2;Directory.Exists(Path.Combine(root,id)) || File.Exists(Path.Combine(root,id));n++)id=stem+"-"+n;
            return id;
        }

        // Single-active dotfile enforcement: activating a shell automatically turns off any other enabled shell.
        // Passing null turns off all QML shells so Windows Ricing runs undisturbed.
        internal static void SetActive(QmlShell activeOrNull)
        {
            if(activeOrNull!=null && !activeOrNull.Acknowledged)
                throw new InvalidOperationException("Accept the security notice for "+activeOrNull.Name+" before enabling it.");
            string activeId=activeOrNull==null?"":activeOrNull.Id;
            foreach(var other in List()){
                if(other.Id==activeId)continue;
                if(other.Enabled){other.Manifest["enabled"]=false;Save(other);}
            }
            if(activeOrNull!=null){
                activeOrNull.Manifest["enabled"]=true;
                Save(activeOrNull);
            }
        }

        internal static void SetEnabled(QmlShell shell,bool on)
        {
            if(on){SetActive(shell);return;}
            shell.Manifest["enabled"]=false;Save(shell);
        }
        internal static void Acknowledge(QmlShell shell){shell.Manifest["acknowledged"]=true;Save(shell);}
        internal static void SetUsePalette(QmlShell shell,bool on){shell.Manifest["usePalette"]=on;Save(shell);}
        internal static void SetReserveEdges(QmlShell shell,bool on){shell.Manifest["reserveEdges"]=on;Save(shell);}
        // "hideWindowsTaskbar" (default true): the runtime hides Windows' taskbar while the shell runs (qml_exclusive.hpp).
        internal static void SetHideWindowsTaskbar(QmlShell shell,bool on){shell.Manifest["hideWindowsTaskbar"]=on;Save(shell);}
        // "gameMode" (default true; QmlHost re-reads it every 3 s): while a full-screen app is in front the shell's bars drop below it
        // and its shortcuts pause (qmlhost\src\host\gamemode.hpp).
        internal static void SetGameMode(QmlShell shell,bool on){shell.Manifest["gameMode"]=on;Save(shell);}

        // End-4 ("illogical-impulse") panel family switcher: "ii" (Material 3) vs "waffle" (Windows 11 bar).
        internal static string GetEnd4PanelFamily(QmlShell shell)
        {
            if(shell==null)return "ii";
            string cfg=Path.Combine(shell.HomeDir,".config","illogical-impulse","config.json");
            if(!File.Exists(cfg))return "ii";
            try{
                var root=ParseObject(ReadShared(cfg));
                string f=Format.S(root,"panelFamily").Trim().ToLowerInvariant();
                return f=="waffle"?"waffle":"ii";
            }catch(Exception){return "ii";}
        }

        internal static void SetEnd4PanelFamily(QmlShell shell,string family)
        {
            if(shell==null)return;
            string normalized=String.Equals(family,"waffle",StringComparison.OrdinalIgnoreCase)?"waffle":"ii";
            string cfg=Path.Combine(shell.HomeDir,".config","illogical-impulse","config.json");
            Json root=null;
            if(File.Exists(cfg))try{root=ParseObject(ReadShared(cfg));}catch(Exception){root=null;}
            if(root==null)root=new Json();
            root["panelFamily"]=normalized;
            WriteText(cfg,Format.JsonText(root));
        }

        // ---- Creating shells & starter templates -----------------------------------------------

        internal const string TemplateQml=
"// A hello bar for Desktop Studio's QML host. Edit and save: the shell reloads as you type.\n"+
"import QtQuick\n"+
"import Quickshell\n"+
"\n"+
"ShellRoot {\n"+
"    SystemClock { id: clock; precision: SystemClock.Seconds }\n"+
"\n"+
"    Variants {\n"+
"        model: Quickshell.screens\n"+
"\n"+
"        PanelWindow {\n"+
"            required property var modelData\n"+
"            screen: modelData\n"+
"            anchors { top: true; left: true; right: true }\n"+
"            implicitHeight: 32\n"+
"            color: \"#1c1d24\"\n"+
"\n"+
"            Text {\n"+
"                anchors.left: parent.left\n"+
"                anchors.leftMargin: 12\n"+
"                anchors.verticalCenter: parent.verticalCenter\n"+
"                text: \"Hello from QML\"\n"+
"                color: \"#f4f2f7\"\n"+
"                font.pixelSize: 14\n"+
"            }\n"+
"\n"+
"            Text {\n"+
"                anchors.centerIn: parent\n"+
"                text: Qt.formatDateTime(clock.date, \"ddd d MMM  hh:mm:ss\")\n"+
"                color: \"#b9ace9\"\n"+
"                font.pixelSize: 14\n"+
"            }\n"+
"        }\n"+
"    }\n"+
"}\n";

        internal const string WorkspaceBarTemplateQml=
"// Hyprland-style virtual desktop bar with clickable workspace pills, active window title, and clock.\n"+
"import QtQuick\n"+
"import Quickshell\n"+
"import Quickshell.Hyprland\n"+
"\n"+
"ShellRoot {\n"+
"    SystemClock { id: clock; precision: SystemClock.Seconds }\n"+
"\n"+
"    Variants {\n"+
"        model: Quickshell.screens\n"+
"\n"+
"        PanelWindow {\n"+
"            required property var modelData\n"+
"            screen: modelData\n"+
"            anchors { top: true; left: true; right: true }\n"+
"            implicitHeight: 36\n"+
"            color: \"#181920\"\n"+
"\n"+
"            Row {\n"+
"                anchors.left: parent.left\n"+
"                anchors.leftMargin: 10\n"+
"                anchors.verticalCenter: parent.verticalCenter\n"+
"                spacing: 6\n"+
"\n"+
"                Repeater {\n"+
"                    model: 5\n"+
"                    Rectangle {\n"+
"                        required property int index\n"+
"                        readonly property int wsId: index + 1\n"+
"                        readonly property bool active: Hyprland.focusedWorkspace && Hyprland.focusedWorkspace.id === wsId\n"+
"                        width: active ? 32 : 24\n"+
"                        height: 22\n"+
"                        radius: 11\n"+
"                        color: active ? \"#b9ace9\" : \"#2b2d3a\"\n"+
"                        Text {\n"+
"                            anchors.centerIn: parent\n"+
"                            text: wsId\n"+
"                            color: active ? \"#16161e\" : \"#d8d6e2\"\n"+
"                            font.pixelSize: 12\n"+
"                            font.bold: active\n"+
"                        }\n"+
"                        MouseArea {\n"+
"                            anchors.fill: parent\n"+
"                            onClicked: Hyprland.dispatch(\"workspace \" + wsId)\n"+
"                        }\n"+
"                    }\n"+
"                }\n"+
"            }\n"+
"\n"+
"            Text {\n"+
"                anchors.centerIn: parent\n"+
"                width: Math.min(480, parent.width * 0.45)\n"+
"                horizontalAlignment: Text.AlignHCenter\n"+
"                elide: Text.ElideRight\n"+
"                text: Hyprland.activeToplevel && Hyprland.activeToplevel.title ? Hyprland.activeToplevel.title : \"Desktop\"\n"+
"                color: \"#e6e4f0\"\n"+
"                font.pixelSize: 13\n"+
"            }\n"+
"\n"+
"            Text {\n"+
"                anchors.right: parent.right\n"+
"                anchors.rightMargin: 14\n"+
"                anchors.verticalCenter: parent.verticalCenter\n"+
"                text: Qt.formatDateTime(clock.date, \"ddd d MMM  hh:mm\")\n"+
"                color: \"#c8c4d8\"\n"+
"                font.pixelSize: 13\n"+
"            }\n"+
"        }\n"+
"    }\n"+
"}\n";

        internal const string DesktopCardTemplateQml=
"// Floating desktop card widget written in QML.\n"+
"import QtQuick\n"+
"import Quickshell\n"+
"\n"+
"ShellRoot {\n"+
"    SystemClock { id: clock; precision: SystemClock.Seconds }\n"+
"\n"+
"    Variants {\n"+
"        model: Quickshell.screens\n"+
"\n"+
"        PanelWindow {\n"+
"            required property var modelData\n"+
"            screen: modelData\n"+
"            anchors { top: true; right: true }\n"+
"            margins { top: 28; right: 28 }\n"+
"            implicitWidth: 280\n"+
"            implicitHeight: 116\n"+
"            exclusionMode: ExclusionMode.Ignore\n"+
"            color: \"transparent\"\n"+
"\n"+
"            Rectangle {\n"+
"                anchors.fill: parent\n"+
"                radius: 20\n"+
"                color: \"#dd1b1c24\"\n"+
"                border.width: 1\n"+
"                border.color: \"#3d4052\"\n"+
"\n"+
"                Column {\n"+
"                    anchors.centerIn: parent\n"+
"                    spacing: 4\n"+
"                    Text {\n"+
"                        anchors.horizontalCenter: parent.horizontalCenter\n"+
"                        text: Qt.formatDateTime(clock.date, \"HH:mm\")\n"+
"                        color: \"#f5f3fa\"\n"+
"                        font.pixelSize: 36\n"+
"                        font.bold: true\n"+
"                    }\n"+
"                    Text {\n"+
"                        anchors.horizontalCenter: parent.horizontalCenter\n"+
"                        text: Qt.formatDateTime(clock.date, \"dddd, d MMMM\")\n"+
"                        color: \"#b9ace9\"\n"+
"                        font.pixelSize: 13\n"+
"                    }\n"+
"                }\n"+
"            }\n"+
"        }\n"+
"    }\n"+
"}\n";

        internal const string BlankTemplateQml=
"// Minimal custom QML shell entry point.\n"+
"import QtQuick\n"+
"import Quickshell\n"+
"\n"+
"ShellRoot {\n"+
"    // Add PanelWindow, FloatingWindow, IpcHandler, or Process components here.\n"+
"}\n";

        internal static readonly string[][] TemplateCatalog={
            new[]{"hello-bar","Hello bar","Top bar with clock and live hot-reload"},
            new[]{"workspace-bar","Workspace bar","Hyprland virtual desktop pills, active window title, and clock"},
            new[]{"desktop-card","Desktop clock card","Floating translucent desktop card"},
            new[]{"blank","Blank custom QML","Minimal ShellRoot starter ready for your own QML code"}
        };

        internal static string TemplateCode(string key)
        {
            switch(key){
                case "workspace-bar":return WorkspaceBarTemplateQml;
                case "desktop-card":return DesktopCardTemplateQml;
                case "blank":return BlankTemplateQml;
                default:return TemplateQml;
            }
        }

        internal static QmlShell CreateFromTemplate(string name)
        {
            return Create(name,"template","","",(config,home)=>WriteText(Path.Combine(config,"shell.qml"),TemplateQml));
        }

        internal static QmlShell CreateCustom(string name,string templateKey="hello-bar")
        {
            string kind=templateKey=="hello-bar"?"template":"custom";
            string code=TemplateCode(templateKey);
            return Create(name,kind,"",templateKey=="hello-bar"?"":templateKey,(config,home)=>WriteText(Path.Combine(config,"shell.qml"),code));
        }

        static readonly string[][] BundledSampleCatalog={
            new[]{"caelestia-lite","Caelestia Lite"},
            new[]{"workspaces-demo","Workspaces Demo"},
            new[]{"hello-bar","Hello Bar"},
            new[]{"services-demo","Services Demo"}
        };

        internal static List<Tuple<string,string,string>> BundledSamples()
        {
            var list=new List<Tuple<string,string,string>>();
            string root=Path.Combine(AppDomain.CurrentDomain.BaseDirectory,"qt","samples");
            if(!Directory.Exists(root))return list;
            foreach(var item in BundledSampleCatalog){
                string dir=Path.Combine(root,item[0]);
                if(File.Exists(Path.Combine(dir,"shell.qml")))list.Add(Tuple.Create(item[0],item[1],dir));
            }
            return list;
        }

        internal static QmlShell ImportBundledSample(string folderName,string displayName)
        {
            string dir=Path.Combine(AppDomain.CurrentDomain.BaseDirectory,"qt","samples",folderName);
            var shell=ImportFolder(dir,"",displayName);
            shell.Manifest["source"]=new Json{{"kind","template"},{"path",""},{"subdir",folderName}};
            Save(shell);
            return shell;
        }

        // Builds the folder in a staging directory and moves it into place, so a failed import leaves nothing.
        static QmlShell Create(string name,string kind,string sourcePath,string subdir,Action<string,string> populate)
        {
            string root=Root;Directory.CreateDirectory(root);
            string staging=Path.Combine(root,".import-"+Guid.NewGuid().ToString("N"));
            try{
                string config=Path.Combine(staging,"config");
                string home=Path.Combine(staging,"home");
                Directory.CreateDirectory(config);
                foreach(string sub in new[]{@"home\.config",@"home\.local\state",@"home\.local\share",@"home\.cache","logs"})
                    Directory.CreateDirectory(Path.Combine(staging,sub));
                populate(config,home);
                if(!File.Exists(Path.Combine(config,"shell.qml")))throw new InvalidDataException("The imported folder has no shell.qml.");
                string id=MakeId(name,root);
                // Names stay distinguishable too: a second "Ii" becomes "Ii (2)".
                string display=String.IsNullOrWhiteSpace(name)?id:name.Trim();
                var taken=new HashSet<string>(List().Select(s=>s.Name),StringComparer.CurrentCultureIgnoreCase);
                for(int n=2;taken.Contains(display);n++)display=(String.IsNullOrWhiteSpace(name)?id:name.Trim())+" ("+n+")";
                var manifest=new Json{
                    {"version",1},{"id",id},{"name",display},{"entry","shell.qml"},
                    {"source",new Json{{"kind",kind},{"path",sourcePath??""},{"subdir",(subdir??"").Replace('\\','/')}}},
                    {"enabled",false},{"acknowledged",false},{"usePalette",false},{"reserveEdges",true},
                    {"importedAt",DateTime.UtcNow.ToString("yyyy-MM-ddTHH:mm:ssZ",System.Globalization.CultureInfo.InvariantCulture)}};
                WriteText(Path.Combine(staging,"shell.json"),Format.JsonText(manifest));
                string dest=Path.Combine(root,id);
                Directory.Move(staging,dest);
                WriteQmllsIni(dest);
                var loaded=Load(dest);
                if(kind=="zip" || kind=="folder")ApplyCompat(loaded);
                return loaded;
            }catch{
                try{if(Directory.Exists(staging))Directory.Delete(staging,true);}catch(Exception){}
                throw;
            }
        }

        // qmlls (VS Code's Qt Qml extension, Zed) finds our modules' qmldir/.qmltypes (<QmlHost>\qt\qml), the qs.*
        // qmldir files QmlHost --check writes (<shell>\home\.cache\qmlls) and the shell's own files. Written once
        // the shell folder is in its final place (paths inside must not name the staging folder).
        internal static void WriteQmllsIni(string shellDir)
        {
            string host=FindHost();
            string qml=Path.Combine(host!=null?Path.GetDirectoryName(host):AppDomain.CurrentDomain.BaseDirectory,"qt","qml");
            string config=Path.Combine(shellDir,"config");
            string vfs=Path.Combine(shellDir,"home",".cache","qmlls");
            WriteText(Path.Combine(config,".qmlls.ini"),"[General]\r\nimportPaths=\""+qml+";"+vfs+";"+config+"\"\r\nno-cmake-calls=true\r\n");
        }

        // ---- Shell root & sibling dotfile discovery --------------------------------------------

        static readonly HashSet<string> InternalShellFolders=new HashSet<string>(new[]{
            "modules","components","services","panels","panelfamilies","widgets","common","scripts","assets",
            "layers","popups","windows","views","bar","osd","overview","lock","dock","launcher","notifications",
            "sidebar","cheatsheet","session","background","settings","welcome","test","tests","examples"
        },StringComparer.OrdinalIgnoreCase);

        // Folders (relative, '/'-separated, "" for the top) that hold shell.qml and are not inside another such
        // folder, shallowest first: a whole dotfiles repository yields e.g. "repo-main/dots/.config/quickshell/ii".
        internal static List<string> ShellRoots(IEnumerable<string> files)
        {
            var dirs=new List<string>();
            foreach(string raw in files){
                string f=raw.Replace('\\','/');
                if(!(f=="shell.qml" || f.EndsWith("/shell.qml",StringComparison.Ordinal)))continue;
                string dir=f.Length=="shell.qml".Length?"":f.Substring(0,f.Length-"/shell.qml".Length);
                if(dir.Split('/').Any(s=>s==".git" || s=="node_modules" || s=="__MACOSX"))continue;
                if(!dirs.Contains(dir))dirs.Add(dir);
            }
            Func<string,int> depth=d=>d.Length==0?0:d.Split('/').Length;
            dirs=dirs.OrderBy(depth).ThenBy(d=>d,StringComparer.Ordinal).ToList();
            var roots=new List<string>();
            foreach(string d in dirs){
                bool nested=roots.Any(r=>{
                    if(r.Length>0)return d.StartsWith(r+"/",StringComparison.Ordinal);
                    string first=d.IndexOf('/')<0?d:d.Substring(0,d.IndexOf('/'));
                    return InternalShellFolders.Contains(first);
                });
                if(!nested)roots.Add(d);
            }
            return roots;
        }

        static readonly string[] AllowedHomePrefixes={
            ".config/hypr/",".config/illogical-impulse/",".config/caelestia/",".config/matugen/",
            ".config/kitty/",".config/foot/",".config/fontconfig/",".config/Kvantum/",".config/qt6ct/",
            ".local/share/fonts/",".local/share/icons/",".local/share/color-schemes/",
            ".fonts/",".icons/"
        };

        static string NormalizeChezmoiRel(string rel)
        {
            if(rel.StartsWith("dot_config/",StringComparison.Ordinal))return ".config/"+rel.Substring("dot_config/".Length);
            if(rel.StartsWith("private_dot_config/",StringComparison.Ordinal))return ".config/"+rel.Substring("private_dot_config/".Length);
            if(rel.StartsWith("dot_local/",StringComparison.Ordinal))return ".local/"+rel.Substring("dot_local/".Length);
            if(rel.StartsWith("dot_fonts/",StringComparison.Ordinal))return ".fonts/"+rel.Substring("dot_fonts/".Length);
            if(rel.StartsWith("dot_icons/",StringComparison.Ordinal))return ".icons/"+rel.Substring("dot_icons/".Length);
            return rel;
        }

        static bool IsAllowedHomeFile(string rel)
        {
            if(rel==".config/kdeglobals")return true;
            return AllowedHomePrefixes.Any(p=>rel.StartsWith(p,StringComparison.OrdinalIgnoreCase));
        }

        // Maps a sibling file outside shellRoot (e.g. .config/hypr/*, .config/illogical-impulse/*, .config/caelestia/*,
        // GNU Stow hypr/.config/hypr/* or hypr/*.conf, chezmoi dot_config/hypr/*, fonts/icons) to its relative path
        // inside <shell>\home\, or null if unrelated.
        internal static string MapSiblingDotfile(string shellRoot,string entryPath)
        {
            string root=(shellRoot??"").Replace('\\','/').Trim('/');
            string path=(entryPath??"").Replace('\\','/').TrimStart('/');
            if(path.Length==0)return null;
            if(path.Split('/').Any(s=>s==".git" || s=="node_modules" || s=="__MACOSX"))return null;
            if(root.Length>0 && (path==root || path.StartsWith(root+"/",StringComparison.Ordinal)))return null;

            string homePrefix=null;
            foreach(string marker in new[]{"/.config/","/dot_config/","/private_dot_config/"}){
                int at=root.IndexOf(marker,StringComparison.Ordinal);
                if(at>=0){homePrefix=root.Substring(0,at+1);break;}
            }
            if(homePrefix==null){
                foreach(string lead in new[]{".config/","dot_config/","private_dot_config/"}){
                    if(root.StartsWith(lead,StringComparison.Ordinal)){homePrefix="";break;}
                }
            }

            if(homePrefix!=null){
                if(path.StartsWith(homePrefix,StringComparison.Ordinal)){
                    string rel=NormalizeChezmoiRel(path.Substring(homePrefix.Length));
                    if(IsAllowedHomeFile(rel))return rel;
                }
                // GNU Stow package sibling: <repo>/<pkg>/.config/... alongside <repo>/quickshell/.config/quickshell/...
                string trimmedHome=homePrefix.TrimEnd('/');
                int parentSlash=trimmedHome.LastIndexOf('/');
                string stowBase=trimmedHome.Length==0?null:(parentSlash<0?"":trimmedHome.Substring(0,parentSlash+1));
                if(stowBase!=null && path.StartsWith(stowBase,StringComparison.Ordinal)){
                    string afterBase=path.Substring(stowBase.Length);
                    int pkgSlash=afterBase.IndexOf('/');
                    if(pkgSlash>0){
                        string pkg=afterBase.Substring(0,pkgSlash);
                        string pkgRest=NormalizeChezmoiRel(afterBase.Substring(pkgSlash+1));
                        if(IsAllowedHomeFile(pkgRest))return pkgRest;
                        if(String.Equals(pkg,"hypr",StringComparison.OrdinalIgnoreCase) &&
                           (pkgRest.EndsWith(".conf",StringComparison.OrdinalIgnoreCase) || pkgRest.EndsWith(".lua",StringComparison.OrdinalIgnoreCase)))
                            return ".config/hypr/"+pkgRest;
                    }
                }
            }else if(root.Length>0){
                // Flat repo layout: e.g. <repo>/quickshell and <repo>/hypr/hyprland.conf
                int parentSlash=root.LastIndexOf('/');
                string repoBase=parentSlash<0?"":root.Substring(0,parentSlash+1);
                if(path.StartsWith(repoBase,StringComparison.Ordinal)){
                    string afterRepo=NormalizeChezmoiRel(path.Substring(repoBase.Length));
                    if(IsAllowedHomeFile(afterRepo))return afterRepo;
                    if(afterRepo.StartsWith("hypr/",StringComparison.OrdinalIgnoreCase)){
                        string hyprRest=afterRepo.Substring("hypr/".Length);
                        if(hyprRest.EndsWith(".conf",StringComparison.OrdinalIgnoreCase) || hyprRest.EndsWith(".lua",StringComparison.OrdinalIgnoreCase))
                            return ".config/hypr/"+hyprRest;
                    }
                }
            }
            return null;
        }

        static string Pick(IList<string> roots,string subdir,string what)
        {
            if(roots.Count==0)throw new InvalidDataException(what+" has no shell.qml.");
            if(subdir==null){if(roots.Count>1)throw new QmlShellChoiceException(roots);return roots[0];}
            subdir=subdir.Replace('\\','/').Trim('/');
            if(!roots.Contains(subdir))throw new InvalidDataException(what+" has no shell.qml in "+subdir+".");
            return subdir;
        }

        static string DefaultName(string root,string fallback)
        {
            string leaf=root.Length==0?fallback:root.Substring(root.LastIndexOf('/')+1);
            // GitHub archives are named repo-main; drop the branch.
            foreach(string suffix in new[]{"-main","-master"})
                if(leaf.EndsWith(suffix,StringComparison.OrdinalIgnoreCase) && leaf.Length>suffix.Length)leaf=leaf.Substring(0,leaf.Length-suffix.Length);
            return leaf.Length==0?"QML shell":Char.ToUpperInvariant(leaf[0])+leaf.Substring(1);
        }

        // ---- Zip import ------------------------------------------------------------------------

        internal static List<string> ZipCandidates(string zip)
        {
            using(var archive=SafeZip.Open(zip))return ShellRoots(archive.Entries.Where(e=>!e.IsDirectory).Select(e=>e.Name));
        }

        // subdir: one of ZipCandidates, or null to take the only one (QmlShellChoiceException when there are several).
        internal static QmlShell ImportZip(string zip,string subdir=null,string name=null)
        {
            zip=Path.GetFullPath(zip);
            using(var archive=SafeZip.Open(zip)){
                var files=archive.Entries.Where(e=>!e.IsDirectory).ToList();
                string root=Pick(ShellRoots(files.Select(e=>e.Name)),subdir,Path.GetFileName(zip));
                string prefix=root.Length==0?"":root+"/";
                var chosen=files.Where(e=>e.Name.StartsWith(prefix,StringComparison.Ordinal) && !e.IsLink &&
                    !e.Name.Substring(prefix.Length).Split('/').Any(s=>s==".git")).ToList();
                var siblings=new List<Tuple<SafeZip.Entry,string>>();
                var seenHome=new HashSet<string>(StringComparer.OrdinalIgnoreCase);
                foreach(var e in files){
                    if(e.IsLink)continue;
                    string homeRel=MapSiblingDotfile(root,e.Name);
                    if(homeRel!=null && seenHome.Add(homeRel))siblings.Add(Tuple.Create(e,homeRel));
                }
                long total=chosen.Sum(e=>e.Size)+siblings.Sum(s=>s.Item1.Size);
                if(total>MaxTotalBytes)throw new InvalidDataException("The shell is larger than "+(MaxTotalBytes>>20)+" MiB.");
                return Create(name??DefaultName(root,Path.GetFileNameWithoutExtension(zip)),"zip",zip,root,(config,home)=>{
                    foreach(var entry in chosen)archive.Extract(entry,config,entry.Name.Substring(prefix.Length));
                    foreach(var sib in siblings)archive.Extract(sib.Item1,home,sib.Item2);
                });
            }
        }

        // ---- Folder import ---------------------------------------------------------------------

        internal static List<string> FolderCandidates(string folder)
        {
            folder=Path.GetFullPath(folder);
            return ShellRoots(FolderFiles(folder).Select(f=>Relative(folder,f)));
        }

        internal static QmlShell ImportFolder(string folder,string subdir=null,string name=null)
        {
            folder=Path.GetFullPath(folder).TrimEnd('\\');
            var files=FolderFiles(folder);
            string root=Pick(ShellRoots(files.Select(f=>Relative(folder,f))),subdir,Path.GetFileName(folder));
            string source=root.Length==0?folder:Path.Combine(folder,root.Replace('/','\\'));
            var chosen=files.Where(f=>f.StartsWith(source+"\\",StringComparison.OrdinalIgnoreCase)).ToList();
            var siblings=new List<Tuple<string,string>>();
            var seenHome=new HashSet<string>(StringComparer.OrdinalIgnoreCase);
            foreach(string f in files){
                string homeRel=MapSiblingDotfile(root,Relative(folder,f));
                if(homeRel!=null && seenHome.Add(homeRel))siblings.Add(Tuple.Create(f,homeRel));
            }
            long total=chosen.Sum(f=>new FileInfo(f).Length)+siblings.Sum(s=>new FileInfo(s.Item1).Length);
            if(total>MaxTotalBytes)throw new InvalidDataException("The shell is larger than "+(MaxTotalBytes>>20)+" MiB.");
            return Create(name??DefaultName(root,Path.GetFileName(folder)),"folder",folder,root,(config,home)=>{
                foreach(string f in chosen){
                    string dest=SafeJoin(config,Relative(source,f));
                    Directory.CreateDirectory(Path.GetDirectoryName(dest));
                    File.Copy(f,dest,false);
                }
                foreach(var sib in siblings){
                    string dest=SafeJoin(home,sib.Item2);
                    Directory.CreateDirectory(Path.GetDirectoryName(dest));
                    File.Copy(sib.Item1,dest,true);
                }
            });
        }

        // Every file under the folder, skipping .git, node_modules and links (junctions, symlinks).
        static List<string> FolderFiles(string folder)
        {
            if(!Directory.Exists(folder))throw new DirectoryNotFoundException(folder+" does not exist.");
            var files=new List<string>();var pending=new Stack<string>();pending.Push(folder);
            while(pending.Count>0){
                string dir=pending.Pop();
                foreach(string f in Directory.GetFiles(dir)){
                    if((File.GetAttributes(f)&FileAttributes.ReparsePoint)!=0)continue;
                    files.Add(f);
                    if(files.Count>MaxEntries)throw new InvalidDataException("The folder has more than "+MaxEntries+" files.");
                }
                foreach(string d in Directory.GetDirectories(dir)){
                    string leaf=Path.GetFileName(d);
                    if(leaf==".git" || leaf=="node_modules" || (File.GetAttributes(d)&FileAttributes.ReparsePoint)!=0)continue;
                    pending.Push(d);
                }
            }
            return files;
        }
        static string Relative(string root,string file){return file.Substring(root.TrimEnd('\\').Length+1).Replace('\\','/');}

        // root + relative, refusing anything that would land outside root (zip slip).
        internal static string SafeJoin(string root,string relative)
        {
            string rel=(relative??"").Replace('/','\\');
            if(rel.Length==0 || rel.StartsWith("\\",StringComparison.Ordinal) || rel.IndexOf(':')>=0 ||
               rel.Split('\\').Any(s=>s==".." || s=="."))
                throw new InvalidDataException("Unsafe path in archive: "+relative);
            string full=Path.GetFullPath(Path.Combine(root,rel));
            string bound=Path.GetFullPath(root).TrimEnd('\\')+"\\";
            if(!full.StartsWith(bound,StringComparison.OrdinalIgnoreCase))throw new InvalidDataException("Unsafe path in archive: "+relative);
            return full;
        }

        // ---- Removing --------------------------------------------------------------------------

        // To the Recycle Bin; when that is unavailable (or recycle is false, in tests) to <root>\.trash.
        internal static string Remove(QmlShell shell,bool recycle=true)
        {
            if(recycle && Recycle(shell.Dir))return "Recycle Bin";
            string trash=Path.Combine(Root,".trash");Directory.CreateDirectory(trash);
            string dest=Path.Combine(trash,shell.Id+"-"+DateTime.Now.ToString("yyyyMMdd-HHmmss")+"-"+Guid.NewGuid().ToString("N").Substring(0,6));
            Directory.Move(shell.Dir,dest);
            return dest;
        }

        [StructLayout(LayoutKind.Sequential,CharSet=CharSet.Unicode)]
        struct SHFILEOPSTRUCT{public IntPtr hwnd;public uint wFunc;public string pFrom;public string pTo;public ushort fFlags;public int fAnyOperationsAborted;public IntPtr hNameMappings;public string lpszProgressTitle;}
        [DllImport("shell32.dll",CharSet=CharSet.Unicode)] static extern int SHFileOperation(ref SHFILEOPSTRUCT op);
        // A folder or a file (SavedProfiles.cs recycles library profiles too).
        internal static bool Recycle(string dir)
        {
            try{
                // FO_DELETE with FOF_ALLOWUNDO | FOF_NOCONFIRMATION | FOF_SILENT | FOF_NOERRORUI.
                var op=new SHFILEOPSTRUCT{wFunc=3,pFrom=Path.GetFullPath(dir)+"\0\0",fFlags=(ushort)(0x40|0x10|0x4|0x400)};
                return SHFileOperation(ref op)==0 && op.fAnyOperationsAborted==0 && !Directory.Exists(dir) && !File.Exists(dir);
            }catch(Exception){return false;}
        }

        // ---- Host output -----------------------------------------------------------------------

        internal static QmlShellStatus ReadStatus(QmlShell shell)
        {
            var status=new QmlShellStatus();
            if(!File.Exists(shell.StatusPath))return status;
            try{
                var j=ParseObject(ReadShared(shell.StatusPath));
                status.State=Format.S(j,"state");status.LastReload=Format.S(j,"lastReload");
                status.Pid=Number(j,"pid");status.Generation=Number(j,"generation");status.Warnings=Number(j,"warnings");
                foreach(Json e in Items(j,"errors"))
                    status.Errors.Add(new QmlShellError{File=Format.S(e,"file"),Line=Number(e,"line"),Column=Number(e,"column"),Message=Format.S(e,"message")});
            }catch(Exception e){status.Problem="status.json could not be read. "+e.GetBaseException().Message;}
            return status;
        }

        internal static QmlDiagnostics ReadDiagnostics(QmlShell shell)
        {
            if(!File.Exists(shell.DiagnosticsPath))return null;
            var d=new QmlDiagnostics();
            try{
                var j=ParseObject(ReadShared(shell.DiagnosticsPath));
                d.QmlFiles=Number(j,"qmlFiles");
                foreach(var kind in new[]{new[]{"imports","module","import"},new[]{"types","name","type"},new[]{"commands","command","command"}})
                    foreach(Json item in Items(j,kind[0])){
                        var row=new QmlDiagnostic{Kind=kind[2],Name=Format.S(item,kind[1]),Support=Format.S(item,"support"),Count=Number(item,"count"),Note=Format.S(item,"note")};
                        var files=item.ContainsKey("files")?item["files"] as IList:null;
                        if(files!=null)foreach(object f in files)if(f is string)row.Files.Add((string)f);
                        d.Items.Add(row);
                    }
                var summary=j.ContainsKey("summary")?j["summary"] as Json:null;
                if(summary!=null)foreach(var pair in summary)if(pair.Value is int)d.Summary[pair.Key]=(int)pair.Value;
            }catch(Exception e){d.Problem="diagnostics.json could not be read. "+e.GetBaseException().Message;}
            return d;
        }

        // The last lines of logs\qml.log (reads at most the final 256 KiB; the host rolls the log at 1 MiB).
        internal static List<string> LogTail(QmlShell shell,int lines=200)
        {
            var result=new List<string>();
            if(!File.Exists(shell.LogPath))return result;
            try{
                using(var s=new FileStream(shell.LogPath,FileMode.Open,FileAccess.Read,FileShare.ReadWrite|FileShare.Delete)){
                    long start=Math.Max(0,s.Length-(256<<10));s.Seek(start,SeekOrigin.Begin);
                    var bytes=new byte[s.Length-start];int read=0;
                    while(read<bytes.Length){int n=s.Read(bytes,read,bytes.Length-read);if(n<=0)break;read+=n;}
                    var all=Encoding.UTF8.GetString(bytes,0,read).Replace("\r\n","\n").Split('\n').ToList();
                    if(start>0 && all.Count>0)all.RemoveAt(0);
                    if(all.Count>0 && all[all.Count-1].Length==0)all.RemoveAt(all.Count-1);
                    result=all.Skip(Math.Max(0,all.Count-lines)).ToList();
                }
            }catch(IOException){}
            return result;
        }

        // ---- QmlHost -------------------------------------------------------------------------

        // Applies compatibility overlays and populates vendored submodules (e.g. end-4 shapes) when QmlHost is installed.
        internal static bool ApplyCompat(QmlShell shell,int timeoutMs=30000)
        {
            if(shell==null)return false;
            string host=FindHost();
            if(host==null)return false;
            try{
                var info=new ProcessStartInfo(host,"--apply-compat "+Quote(shell.Dir)){
                    UseShellExecute=false,CreateNoWindow=true,RedirectStandardOutput=true,RedirectStandardError=true,
                    StandardOutputEncoding=Encoding.UTF8,WorkingDirectory=shell.Dir};
                using(var p=Process.Start(info)){
                    p.StandardOutput.ReadToEndAsync();p.StandardError.ReadToEndAsync();
                    if(!p.WaitForExit(timeoutMs)){try{p.Kill();}catch(Exception){}return false;}
                    return p.ExitCode==0;
                }
            }catch(Exception){return false;}
        }

        // Opens a standalone QML window (e.g. end-4 settings.qml or welcome.qml) in QmlHost --app mode.
        internal static void OpenStandaloneApp(QmlShell shell,string qmlFile)
        {
            if(!shell.Acknowledged)throw new InvalidOperationException("Accept the security notice for "+shell.Name+" before opening its app.");
            string host=FindHost();
            if(host==null)throw new FileNotFoundException("QmlHost is missing from this installation.");
            if(!File.Exists(qmlFile))throw new FileNotFoundException("Could not find "+Path.GetFileName(qmlFile)+" in "+shell.ConfigDir+".");
            ApplyCompat(shell,15000);
            var info=new ProcessStartInfo(host,"--app "+Quote(qmlFile)+" --shell "+Quote(shell.Dir)){
                UseShellExecute=false,CreateNoWindow=true,WorkingDirectory=shell.Dir};
            using(Process.Start(info)){}
        }

        // QmlHost --check <config> --json <shell>\diagnostics.json. Never throws; a missing host is reported.
        internal static QmlCheckResult Check(QmlShell shell,int timeoutMs=60000)
        {
            var result=new QmlCheckResult();
            string host=FindHost();
            if(host==null){result.Message="QmlHost is not installed, so "+shell.Name+" was not checked.";return result;}
            try{
                ApplyCompat(shell,20000);
                var info=new ProcessStartInfo(host,"--check "+Quote(shell.ConfigDir)+" --json "+Quote(shell.DiagnosticsPath)){
                    UseShellExecute=false,CreateNoWindow=true,RedirectStandardOutput=true,RedirectStandardError=true,
                    StandardOutputEncoding=Encoding.UTF8,WorkingDirectory=shell.Dir};
                using(var p=Process.Start(info)){
                    var output=p.StandardOutput.ReadToEndAsync();var error=p.StandardError.ReadToEndAsync();
                    if(!p.WaitForExit(timeoutMs)){
                        try{p.Kill();}catch(Exception){}
                        result.Ran=true;result.TimedOut=true;result.Message="The check of "+shell.Name+" took longer than "+timeoutMs/1000+" s and was stopped.";
                        return result;
                    }
                    p.WaitForExit();
                    result.Ran=true;result.ExitCode=p.ExitCode;result.Output=(output.Result+error.Result).Trim();
                    result.Message=p.ExitCode==0?"Checked "+shell.Name+": no problems found.":
                        p.ExitCode==1?"Checked "+shell.Name+": some features are missing or limited on Windows.":
                        "Could not check "+shell.Name+" (QmlHost exit code "+p.ExitCode+").";
                }
            }catch(Exception e){result.Message="Could not check "+shell.Name+". "+e.GetBaseException().Message;}
            return result;
        }
        internal static Task<QmlCheckResult> CheckAsync(QmlShell shell,int timeoutMs=60000){return Task.Run(()=>Check(shell,timeoutMs));}

        static readonly Dictionary<string,Tuple<Process,EventWaitHandle>> previews=new Dictionary<string,Tuple<Process,EventWaitHandle>>();

        internal static bool PreviewRunning(QmlShell shell)
        {
            lock(previews){Tuple<Process,EventWaitHandle> p;return previews.TryGetValue(shell.Id,out p) && !HasExited(p.Item1);}
        }
        static bool HasExited(Process p){try{return p.HasExited;}catch(Exception){return true;}}

        // Another QmlHost runs the shell (the runtime supervises enabled shells, runtime\qml_host.hpp):
        // status.json names a live QmlHostCore that is not this Studio's preview. Run now then stays off,
        // so the shell never runs twice.
        internal static bool RunningElsewhere(QmlShell shell){return RunningElsewhere(shell,ReadStatus(shell));}
        internal static bool RunningElsewhere(QmlShell shell,QmlShellStatus status)
        {
            if(status==null || status.Pid<=0 || status.State=="stopped" || PreviewRunning(shell))return false;
            try{
                using(var p=Process.GetProcessById(status.Pid))
                    return !p.HasExited && String.Equals(p.ProcessName,"QmlHostCore",StringComparison.OrdinalIgnoreCase);
            }catch(Exception){return false;}
        }
        // After turning a shell off: the runtime sees shell.json change and stops its host.
        internal static bool WaitStoppedElsewhere(QmlShell shell,int timeoutMs)
        {
            var until=DateTime.UtcNow.AddMilliseconds(timeoutMs);
            while(RunningElsewhere(shell)){if(DateTime.UtcNow>until)return false;Thread.Sleep(100);}
            return true;
        }

        // QmlHost --run <shellDir> --parent <studio pid> --stop-event DesktopStudio.QmlHost.Stop.<id>.
        // Studio creates the event first and keeps it, so Stop works however the host opens it.
        internal static string RunPreview(QmlShell shell)
        {
            if(!shell.Acknowledged)throw new InvalidOperationException("Accept the security notice for "+shell.Name+" before running it.");
            string host=FindHost();
            if(host==null)throw new FileNotFoundException("QmlHost is missing from this installation, so shells cannot run yet.");
            if(RunningElsewhere(shell))throw new InvalidOperationException(shell.Name+" is already running with Desktop Studio. Turn it off to preview it on its own.");
            ApplyCompat(shell,15000);
            lock(previews){
                Tuple<Process,EventWaitHandle> old;
                if(previews.TryGetValue(shell.Id,out old)){
                    if(!HasExited(old.Item1))return "already running";
                    old.Item1.Dispose();old.Item2.Dispose();previews.Remove(shell.Id);
                }
                var stop=new EventWaitHandle(false,EventResetMode.ManualReset,shell.StopEventName);stop.Reset();
                int pid;using(var me=Process.GetCurrentProcess())pid=me.Id;
                var info=new ProcessStartInfo(host,"--run "+Quote(shell.Dir)+" --parent "+pid+" --stop-event "+Quote(shell.StopEventName)){
                    UseShellExecute=false,CreateNoWindow=true,WorkingDirectory=shell.Dir};
                Process proc;
                try{proc=Process.Start(info);}catch{stop.Dispose();throw;}
                previews[shell.Id]=Tuple.Create(proc,stop);
                return "started";
            }
        }

        // Sets the stop event; the host gets 3 s to exit before it is ended.
        internal static Task StopPreview(QmlShell shell)
        {
            Tuple<Process,EventWaitHandle> run;
            lock(previews){if(!previews.TryGetValue(shell.Id,out run))run=null;else previews.Remove(shell.Id);}
            EventWaitHandle external=null;
            if(run==null){try{external=EventWaitHandle.OpenExisting(shell.StopEventName);}catch(Exception){}}
            return Task.Run(()=>{
                try{
                    if(run!=null){
                        run.Item2.Set();
                        if(!run.Item1.WaitForExit(3000))try{run.Item1.Kill();}catch(Exception){}
                        run.Item1.Dispose();run.Item2.Dispose();
                    }else if(external!=null){external.Set();external.Dispose();}
                }catch(Exception){}
            });
        }

        // ---- Helpers ---------------------------------------------------------------------------

        static string Quote(string s){return "\""+s.TrimEnd('\\')+"\"";}
        static int Number(Json j,string key){object v;if(!j.TryGetValue(key,out v))return 0;if(v is int)return (int)v;if(v is long)return (int)(long)v;if(v is decimal)return (int)(decimal)v;if(v is double)return (int)(double)v;return 0;}
        static IEnumerable<Json> Items(Json j,string key)
        {
            object v;if(!j.TryGetValue(key,out v))return new Json[0];
            var list=v as IList;return list==null?new Json[0]:list.OfType<Json>();
        }
        internal static Json ParseObject(string text)
        {
            var serializer=new JavaScriptSerializer{MaxJsonLength=Int32.MaxValue};
            var j=serializer.DeserializeObject(text) as Json;
            if(j==null)throw new FormatException("Expected a JSON object.");
            return j;
        }
        static string ReadShared(string path)
        {
            using(var s=new FileStream(path,FileMode.Open,FileAccess.Read,FileShare.ReadWrite|FileShare.Delete))
            using(var r=new StreamReader(s,Encoding.UTF8))return r.ReadToEnd();
        }
        internal static void WriteText(string path,string text)
        {
            Directory.CreateDirectory(Path.GetDirectoryName(path));
            string temp=path+"."+Guid.NewGuid().ToString("N").Substring(0,8)+".tmp";
            File.WriteAllText(temp,text,new UTF8Encoding(false));
            try{if(File.Exists(path))File.Replace(temp,path,null);else File.Move(temp,path);}
            finally{if(File.Exists(temp))File.Delete(temp);}
        }
    }

    // A safe zip reader (stored and deflate entries, standard + ZIP64 EOCD/extra fields, no encryption) with limits
    // on entry count, sizes and compression ratio. Entry names that are absolute, contain a drive or "..", or would
    // land outside the destination reject the whole archive. Studio builds against System.dll only, so this uses
    // DeflateStream instead of System.IO.Compression.ZipArchive.
    internal sealed class SafeZip : IDisposable
    {
        internal sealed class Entry
        {
            internal string Name;internal long Size,Packed,LocalOffset;internal int Method;internal uint Crc;internal bool IsDirectory,IsLink;
        }
        readonly FileStream stream;
        internal readonly List<Entry> Entries=new List<Entry>();

        SafeZip(FileStream stream){this.stream=stream;}
        internal static SafeZip Open(string path)
        {
            var zip=new SafeZip(new FileStream(path,FileMode.Open,FileAccess.Read,FileShare.Read));
            try{zip.ReadDirectory();return zip;}catch{zip.Dispose();throw;}
        }
        public void Dispose(){stream.Dispose();}

        static InvalidDataException Bad(string why){return new InvalidDataException("This is not a usable zip archive: "+why+".");}

        void ReadDirectory()
        {
            long length=stream.Length;
            if(length<22)throw Bad("it is too short");
            int tail=(int)Math.Min(length,0xFFFF+22+20);
            var buf=new byte[tail];stream.Seek(length-tail,SeekOrigin.Begin);ReadExactly(buf,tail);
            int eocd=-1;
            for(int i=tail-22;i>=0;i--)if(U32(buf,i)==0x06054b50){eocd=i;break;}
            if(eocd<0)throw Bad("no central directory");
            long count=U16(buf,eocd+10);
            long cdSize=U32(buf,eocd+12),cdOffset=U32(buf,eocd+16);
            bool needZip64=count==0xFFFF || cdSize==0xFFFFFFFFL || cdOffset==0xFFFFFFFFL;
            if(needZip64 || (eocd>=20 && U32(buf,eocd-20)==0x07064b50)){
                if(eocd<20 || U32(buf,eocd-20)!=0x07064b50){
                    if(needZip64)throw Bad("missing zip64 directory locator");
                }else{
                    long z64Offset=(long)U64(buf,eocd-12);
                    if(z64Offset<0 || z64Offset+56>length)throw Bad("zip64 central directory is out of range");
                    var z64=new byte[56];stream.Seek(z64Offset,SeekOrigin.Begin);ReadExactly(z64,56);
                    if(U32(z64,0)!=0x06064b50)throw Bad("damaged zip64 central directory");
                    count=(long)U64(z64,32);
                    cdSize=(long)U64(z64,40);
                    cdOffset=(long)U64(z64,48);
                }
            }
            if(count<0 || count>QmlShells.MaxEntries)throw new InvalidDataException("The archive has more than "+QmlShells.MaxEntries+" entries.");
            if(cdOffset<0 || cdSize<0 || cdOffset+cdSize>length || cdSize>(64L<<20))throw Bad("the central directory is out of range");
            var cd=new byte[(int)cdSize];stream.Seek(cdOffset,SeekOrigin.Begin);ReadExactly(cd,(int)cdSize);
            int at=0;long total=0;
            var names=new HashSet<string>(StringComparer.OrdinalIgnoreCase);
            for(long n=0;n<count;n++){
                if(at+46>cd.Length || U32(cd,at)!=0x02014b50)throw Bad("a damaged directory entry");
                int flags=U16(cd,at+8),method=U16(cd,at+10);
                uint crc=U32(cd,at+16),packed32=U32(cd,at+20),size32=U32(cd,at+24);
                int nameLen=U16(cd,at+28),extraLen=U16(cd,at+30),commentLen=U16(cd,at+32);
                uint external=U32(cd,at+38),offset32=U32(cd,at+42);
                if(at+46+nameLen+extraLen+commentLen>cd.Length)throw Bad("a damaged entry header");
                var encoding=(flags&0x800)!=0?Encoding.UTF8:Encoding.GetEncoding(437);
                string name=encoding.GetString(cd,at+46,nameLen).Replace('\\','/');
                long size=size32,packed=packed32,offset=offset32;
                if(size32==0xFFFFFFFFu || packed32==0xFFFFFFFFu || offset32==0xFFFFFFFFu){
                    int exAt=at+46+nameLen,exEnd=exAt+extraLen;
                    bool found64=false;
                    while(exAt+4<=exEnd){
                        int headerId=U16(cd,exAt),dataSize=U16(cd,exAt+2);
                        exAt+=4;
                        if(exAt+dataSize>exEnd)break;
                        if(headerId==0x0001){
                            int p=exAt;
                            if(size32==0xFFFFFFFFu){if(p+8>exAt+dataSize)throw Bad("truncated zip64 size");size=(long)U64(cd,p);p+=8;}
                            if(packed32==0xFFFFFFFFu){if(p+8>exAt+dataSize)throw Bad("truncated zip64 packed size");packed=(long)U64(cd,p);p+=8;}
                            if(offset32==0xFFFFFFFFu){if(p+8>exAt+dataSize)throw Bad("truncated zip64 offset");offset=(long)U64(cd,p);p+=8;}
                            found64=true;
                            break;
                        }
                        exAt+=dataSize;
                    }
                    if(!found64)throw Bad("missing zip64 extra field for "+name);
                }
                at+=46+nameLen+extraLen+commentLen;
                bool dir=name.EndsWith("/",StringComparison.Ordinal);
                string clean=name.TrimEnd('/');
                if(clean.Length==0)continue;
                // Zip slip: refuse the whole archive rather than skip a hostile entry.
                if(clean.StartsWith("/",StringComparison.Ordinal) || clean.IndexOf(':')>=0 || clean.Split('/').Any(s=>s==".." || s.Length==0))
                    throw new InvalidDataException("The archive contains an unsafe path: "+name);
                if(dir){Entries.Add(new Entry{Name=clean,IsDirectory=true});continue;}
                if((flags&1)!=0)throw new InvalidDataException("Encrypted archives are not supported ("+name+").");
                if(method!=0 && method!=8)throw new InvalidDataException("The archive uses an unsupported compression method for "+name+".");
                if(size<0 || packed<0 || offset<0)throw Bad("negative zip64 size in "+name);
                if(size>QmlShells.MaxFileBytes)throw new InvalidDataException(name+" is larger than "+(QmlShells.MaxFileBytes>>20)+" MiB.");
                if(size>(1<<20) && size>packed*200)throw new InvalidDataException(name+" expands suspiciously far (zip bomb).");
                total+=size;
                if(!names.Add(clean))throw new InvalidDataException("The archive lists "+name+" twice.");
                // Unix symlinks (S_IFLNK in the high word) are not followed or written.
                bool link=((external>>16)&0xF000)==0xA000;
                Entries.Add(new Entry{Name=clean,Size=size,Packed=packed,LocalOffset=offset,Method=method,Crc=crc,IsLink=link});
            }
            if(total>QmlShells.MaxTotalBytes*4)throw new InvalidDataException("The archive expands to more than "+(QmlShells.MaxTotalBytes*4>>20)+" MiB.");
        }

        internal void Extract(Entry e,string root,string relative)
        {
            string dest=QmlShells.SafeJoin(root,relative);
            Directory.CreateDirectory(Path.GetDirectoryName(dest));
            var head=new byte[30];stream.Seek(e.LocalOffset,SeekOrigin.Begin);ReadExactly(head,30);
            if(U32(head,0)!=0x04034b50)throw Bad("a damaged local header for "+e.Name);
            long data=e.LocalOffset+30+U16(head,26)+U16(head,28);
            if(data+e.Packed>stream.Length)throw Bad(e.Name+" is truncated");
            stream.Seek(data,SeekOrigin.Begin);
            var crc=new Crc32();long written=0;var buf=new byte[81920];
            using(var slice=new Slice(stream,e.Packed))
            using(Stream source=e.Method==8?(Stream)new DeflateStream(slice,CompressionMode.Decompress,true):slice)
            using(var output=new FileStream(dest,FileMode.Create,FileAccess.Write)){
                int n;
                while((n=source.Read(buf,0,buf.Length))>0){
                    written+=n;
                    if(written>e.Size)throw new InvalidDataException(e.Name+" is larger than the archive says.");
                    crc.Add(buf,n);output.Write(buf,0,n);
                }
            }
            if(written!=e.Size || crc.Value!=e.Crc)throw new InvalidDataException(e.Name+" is damaged (size or checksum mismatch).");
        }

        void ReadExactly(byte[] buf,int count){int read=0;while(read<count){int n=stream.Read(buf,read,count-read);if(n<=0)throw Bad("it ends early");read+=n;}}
        static int U16(byte[] b,int i){return b[i]|b[i+1]<<8;}
        static uint U32(byte[] b,int i){return (uint)(b[i]|b[i+1]<<8|b[i+2]<<16|b[i+3]<<24);}
        static ulong U64(byte[] b,int i){return (ulong)U32(b,i)|((ulong)U32(b,i+4)<<32);}

        // A read-only window of `length` bytes from the current position.
        sealed class Slice : Stream
        {
            readonly Stream inner;long left;
            internal Slice(Stream inner,long length){this.inner=inner;left=length;}
            public override int Read(byte[] buffer,int offset,int count){if(left<=0)return 0;int n=inner.Read(buffer,offset,(int)Math.Min(count,left));left-=n;return n;}
            public override bool CanRead{get{return true;}}public override bool CanSeek{get{return false;}}public override bool CanWrite{get{return false;}}
            public override long Length{get{throw new NotSupportedException();}}
            public override long Position{get{throw new NotSupportedException();}set{throw new NotSupportedException();}}
            public override void Flush(){}
            public override long Seek(long o,SeekOrigin s){throw new NotSupportedException();}
            public override void SetLength(long v){throw new NotSupportedException();}
            public override void Write(byte[] b,int o,int c){throw new NotSupportedException();}
        }
    }

    internal sealed class Crc32
    {
        static readonly uint[] table=Enumerable.Range(0,256).Select(i=>{uint c=(uint)i;for(int k=0;k<8;k++)c=(c&1)!=0?0xEDB88320u^(c>>1):c>>1;return c;}).ToArray();
        uint value=0xFFFFFFFF;
        internal void Add(byte[] b,int count){for(int i=0;i<count;i++)value=table[(value^b[i])&0xFF]^(value>>8);}
        internal uint Value{get{return value^0xFFFFFFFF;}}
        internal static uint Of(byte[] b){var c=new Crc32();c.Add(b,b.Length);return c.Value;}
    }
}
