using System;
using System.Collections.Generic;
using System.IO;
using System.IO.Compression;
using System.Linq;
using System.Text;
using System.Windows;
using System.Windows.Automation;
using System.Windows.Controls;
using Json = System.Collections.Generic.Dictionary<string, object>;

namespace DesktopStudio
{
    // QML shells self-test (Studio.exe --self-test): importer (sibling dotfiles, GNU Stow, chezmoi, ZIP64),
    // single-active enforcement, custom templates, end-4 panel family & standalone settings, and the
    // QML Dotfiles workspace & subsections, all under a temporary shells root with no QmlHost.
    internal sealed partial class Editor
    {
        static void QmlCheck(bool ok,string message){if(!ok)throw new InvalidOperationException("QML shells: "+message);}

        // A zip with deflated entries; names are written as given (so tests can include hostile ones).
        internal static void WriteTestZip(string path,params string[] namesAndTexts)
        {
            using(var file=new FileStream(path,FileMode.Create))
            using(var w=new BinaryWriter(file)){
                var central=new MemoryStream();var cw=new BinaryWriter(central);int count=0;
                for(int i=0;i+1<namesAndTexts.Length;i+=2){
                    byte[] name=Encoding.UTF8.GetBytes(namesAndTexts[i]);
                    byte[] data=Encoding.UTF8.GetBytes(namesAndTexts[i+1]);
                    byte[] packed;
                    using(var m=new MemoryStream()){using(var d=new DeflateStream(m,CompressionMode.Compress,true))d.Write(data,0,data.Length);packed=m.ToArray();}
                    uint crc=Crc32.Of(data);long offset=file.Position;
                    w.Write(0x04034b50u);w.Write((ushort)20);w.Write((ushort)0x800);w.Write((ushort)8);w.Write(0u);
                    w.Write(crc);w.Write((uint)packed.Length);w.Write((uint)data.Length);w.Write((ushort)name.Length);w.Write((ushort)0);
                    w.Write(name);w.Write(packed);
                    cw.Write(0x02014b50u);cw.Write((ushort)20);cw.Write((ushort)20);cw.Write((ushort)0x800);cw.Write((ushort)8);cw.Write(0u);
                    cw.Write(crc);cw.Write((uint)packed.Length);cw.Write((uint)data.Length);cw.Write((ushort)name.Length);
                    cw.Write((ushort)0);cw.Write((ushort)0);cw.Write((ushort)0);cw.Write((ushort)0);cw.Write(0u);cw.Write((uint)offset);cw.Write(name);
                    count++;
                }
                cw.Flush();long cdOffset=file.Position;w.Write(central.ToArray());
                w.Write(0x06054b50u);w.Write((ushort)0);w.Write((ushort)0);w.Write((ushort)count);w.Write((ushort)count);
                w.Write((uint)central.Length);w.Write((uint)cdOffset);w.Write((ushort)0);
            }
        }

        // A ZIP64 archive (0xFFFFFFFF 32-bit fields + 0x0001 extra fields + ZIP64 EOCD + Locator).
        internal static void WriteTestZip64(string path,params string[] namesAndTexts)
        {
            using(var file=new FileStream(path,FileMode.Create))
            using(var w=new BinaryWriter(file)){
                var central=new MemoryStream();var cw=new BinaryWriter(central);long count=0;
                for(int i=0;i+1<namesAndTexts.Length;i+=2){
                    byte[] name=Encoding.UTF8.GetBytes(namesAndTexts[i]);
                    byte[] data=Encoding.UTF8.GetBytes(namesAndTexts[i+1]);
                    byte[] packed;
                    using(var m=new MemoryStream()){using(var d=new DeflateStream(m,CompressionMode.Compress,true))d.Write(data,0,data.Length);packed=m.ToArray();}
                    uint crc=Crc32.Of(data);long offset=file.Position;
                    w.Write(0x04034b50u);w.Write((ushort)45);w.Write((ushort)0x800);w.Write((ushort)8);w.Write(0u);
                    w.Write(crc);w.Write((uint)packed.Length);w.Write((uint)data.Length);w.Write((ushort)name.Length);w.Write((ushort)0);
                    w.Write(name);w.Write(packed);

                    byte[] extra;
                    using(var em=new MemoryStream())using(var ew=new BinaryWriter(em)){
                        ew.Write((ushort)0x0001);ew.Write((ushort)24);
                        ew.Write((ulong)data.Length);ew.Write((ulong)packed.Length);ew.Write((ulong)offset);
                        extra=em.ToArray();
                    }
                    cw.Write(0x02014b50u);cw.Write((ushort)45);cw.Write((ushort)45);cw.Write((ushort)0x800);cw.Write((ushort)8);cw.Write(0u);
                    cw.Write(crc);cw.Write(0xFFFFFFFFu);cw.Write(0xFFFFFFFFu);cw.Write((ushort)name.Length);
                    cw.Write((ushort)extra.Length);cw.Write((ushort)0);cw.Write((ushort)0);cw.Write((ushort)0);cw.Write(0u);cw.Write(0xFFFFFFFFu);
                    cw.Write(name);cw.Write(extra);
                    count++;
                }
                cw.Flush();
                byte[] cdBytes=central.ToArray();
                long cdOffset=file.Position;
                w.Write(cdBytes);
                long z64Offset=file.Position;
                // ZIP64 EOCD record (56 bytes total)
                w.Write(0x06064b50u);w.Write((ulong)44);w.Write((ushort)45);w.Write((ushort)45);
                w.Write(0u);w.Write(0u);
                w.Write((ulong)count);w.Write((ulong)count);
                w.Write((ulong)cdBytes.Length);w.Write((ulong)cdOffset);
                // ZIP64 EOCD locator (20 bytes)
                w.Write(0x07064b50u);w.Write(0u);w.Write((ulong)z64Offset);w.Write(1u);
                // Standard EOCD with 0xFFFF / 0xFFFFFFFF markers
                w.Write(0x06054b50u);w.Write((ushort)0);w.Write((ushort)0);w.Write((ushort)0xFFFF);w.Write((ushort)0xFFFF);
                w.Write(0xFFFFFFFFu);w.Write(0xFFFFFFFFu);w.Write((ushort)0);
            }
        }

        static T QmlThrows<T>(Action action,string message) where T:Exception
        {
            try{action();}catch(T e){return e;}
            throw new InvalidOperationException("QML shells: "+message);
        }

        internal void TestQmlShells()
        {
            string temp=Path.Combine(Path.GetTempPath(),"ds-qml-shells-"+Guid.NewGuid().ToString("N"));
            string keepRoot=QmlShells.RootOverride,keepHost=QmlShells.HostOverride;
            string oldMode=mode,oldSelected=selected,oldQmlPage=qmlPage;
            Directory.CreateDirectory(temp);
            try{
                string root=Path.Combine(temp,"shells");
                QmlShells.RootOverride=root;
                QmlShells.HostOverride=Path.Combine(temp,"no-host","QmlHost.exe");
                QmlCheck(QmlShells.List().Count==0 && !Directory.Exists(root),"an empty root lists nothing and is not created by listing");

                // A whole dotfiles repository: the shell root is deep inside, nested shell.qml files are ignored,
                // and sibling .config/hypr + .config/illogical-impulse files are preserved into home\.config\...
                string dots=Path.Combine(temp,"dots-hyprland-main.zip");
                const string P="dots-hyprland-main/dots/.config/quickshell/ii/";
                WriteTestZip(dots,"dots-hyprland-main/README.md","# dots",
                    "dots-hyprland-main/dots/.config/hypr/hyprland.conf","monitor=,preferred,auto,1\nbind = Super, Return, exec, kitty\n",
                    "dots-hyprland-main/dots/.config/illogical-impulse/config.json","{\"panelFamily\":\"ii\"}",
                    P+"shell.qml","import Quickshell\nShellRoot {}\n",
                    P+"settings.qml","import QtQuick\nItem {}\n",
                    P+"welcome.qml","import QtQuick\nItem {}\n",
                    P+"panelFamilies/WaffleFamily.qml","import QtQuick\nItem {}\n",
                    P+"modules/bar/Bar.qml","import QtQuick\nItem {}\n",
                    P+"modules/bar/shell.qml","// nested, not a root\n",
                    P+".git/config","[core]\n");
                var roots=QmlShells.ZipCandidates(dots);
                QmlCheck(roots.Count==1 && roots[0]==P.TrimEnd('/'),"deep dotfiles root found: "+String.Join(", ",roots));

                // ShellRoots: root shell.qml suppresses internal module folders (modules/bar) without swallowing separate .config/quickshell/* roots.
                var mixedRoots=QmlShells.ShellRoots(new[]{"shell.qml","modules/bar/shell.qml",".config/quickshell/ii/shell.qml"});
                QmlCheck(mixedRoots.SequenceEqual(new[]{"",".config/quickshell/ii"}),"ShellRoots keeps independent .config/quickshell root alongside top-level shell.qml");

                // Sibling mapping for GNU Stow & Chezmoi layouts.
                QmlCheck(QmlShells.MapSiblingDotfile("repo/quickshell/.config/quickshell/ii","repo/hypr/.config/hypr/hyprland.conf")==".config/hypr/hyprland.conf","GNU Stow .config/hypr sibling mapped");
                QmlCheck(QmlShells.MapSiblingDotfile("chezmoi/dot_config/quickshell/ii","chezmoi/dot_config/hypr/keybinds.conf")==".config/hypr/keybinds.conf","Chezmoi dot_config/hypr sibling mapped");

                var ii=QmlShells.ImportZip(dots);
                QmlCheck(ii.Id=="ii" && ii.Name=="Ii" && ii.Category=="Imported" && !ii.IsCustom,"id, name and Imported category from the shell folder: "+ii.Id);
                QmlCheck(File.Exists(Path.Combine(ii.ConfigDir,"shell.qml")) && File.Exists(Path.Combine(ii.ConfigDir,@"modules\bar\Bar.qml")),"shell files copied into config");
                QmlCheck(File.Exists(Path.Combine(ii.HomeDir,@".config\hypr\hyprland.conf")) && ii.HasHyprConfig,"sibling .config/hypr imported into home");
                QmlCheck(ii.HasSettingsQml && ii.HasWelcomeQml && ii.HasEnd4Families,"end-4 settings.qml, welcome.qml and panel families detected");
                QmlCheck(QmlShells.GetEnd4PanelFamily(ii)=="ii","end-4 initial panel family read");
                QmlShells.SetEnd4PanelFamily(ii,"waffle");
                QmlCheck(QmlShells.GetEnd4PanelFamily(ii)=="waffle","end-4 panel family saved to illogical-impulse/config.json");
                QmlShells.SetEnd4PanelFamily(ii,"ii");
                QmlCheck(!Directory.Exists(Path.Combine(ii.ConfigDir,".git")) && !File.Exists(Path.Combine(ii.ConfigDir,"README.md")) &&
                    !Directory.Exists(Path.Combine(ii.Dir,"dots-hyprland-main")),"only the shell root is imported into config, without .git");
                foreach(string sub in new[]{@"home\.config",@"home\.local\state",@"home\.local\share",@"home\.cache","logs"})
                    QmlCheck(Directory.Exists(Path.Combine(ii.Dir,sub)),"folder layout has "+sub);
                QmlCheck(File.Exists(Path.Combine(ii.ConfigDir,".qmlls.ini")),"qmlls settings written");
                string ini=File.Exists(Path.Combine(ii.ConfigDir,".qmlls.ini"))?File.ReadAllText(Path.Combine(ii.ConfigDir,".qmlls.ini")):"";
                QmlCheck(ini.Contains(ii.ConfigDir) && ini.Contains(Path.Combine(ii.Dir,"home",".cache","qmlls")) && !ini.Contains(".import-"),
                    "qmlls importPaths name the final shell folder (qt\\qml, qs.* qmldir cache, config)");
                var m=QmlShells.ParseObject(File.ReadAllText(ii.ManifestPath));
                var source=(Json)m["source"];
                QmlCheck((int)m["version"]==1 && Format.S(m,"id")=="ii" && Format.S(m,"entry")=="shell.qml" && Format.S(source,"kind")=="zip" &&
                    Format.S(source,"subdir")==P.TrimEnd('/') && Format.S(source,"path")==dots && !Format.B(m,"enabled",true) &&
                    !Format.B(m,"acknowledged",true) && !Format.B(m,"usePalette",true) && Format.B(m,"reserveEdges",false) &&
                    Format.S(m,"importedAt").EndsWith("Z",StringComparison.Ordinal),"manifest follows the contract");

                // ZIP64 archive support.
                string z64Path=Path.Combine(temp,"zip64-shell.zip");
                WriteTestZip64(z64Path,"z64/.config/quickshell/z64bar/shell.qml","import Quickshell\nShellRoot {}\n",
                    "z64/.config/hypr/hyprland.conf","general { gaps_in = 4 }\n");
                var z64Shell=QmlShells.ImportZip(z64Path);
                QmlCheck(z64Shell.Id=="z64bar" && File.Exists(Path.Combine(z64Shell.ConfigDir,"shell.qml")) && z64Shell.HasHyprConfig,"ZIP64 archive extracted with sibling hyprland.conf");
                QmlShells.Remove(z64Shell,false);

                // Zip slip: any unsafe name rejects the whole archive and leaves nothing behind.
                foreach(string evil in new[]{"evil/../../escaped.qml","/abs/escaped.qml","C:/escaped.qml","a\\..\\..\\escaped.qml"}){
                    string slip=Path.Combine(temp,"slip.zip");
                    WriteTestZip(slip,"shell.qml","ShellRoot {}",evil,"pwned");
                    QmlThrows<InvalidDataException>(()=>QmlShells.ImportZip(slip),"zip slip accepted: "+evil);
                    QmlCheck(!File.Exists(Path.Combine(temp,"escaped.qml")) && !File.Exists(Path.Combine(root,"escaped.qml")),"zip slip wrote a file");
                }
                QmlCheck(QmlShells.List().Count==1 && !Directory.GetDirectories(root).Any(d=>Path.GetFileName(d).StartsWith(".import-",StringComparison.Ordinal)),"failed imports leave no staging folder");
                string empty=Path.Combine(temp,"empty.zip");WriteTestZip(empty,"README.md","nothing");
                QmlThrows<InvalidDataException>(()=>QmlShells.ImportZip(empty),"a zip without shell.qml was imported");
                File.WriteAllText(Path.Combine(temp,"junk.zip"),"not a zip");
                QmlThrows<InvalidDataException>(()=>QmlShells.ImportZip(Path.Combine(temp,"junk.zip")),"a damaged zip was imported");

                // Several shells: the caller chooses.
                string two=Path.Combine(temp,"two.zip");
                WriteTestZip(two,"pack/alpha/shell.qml","ShellRoot {}","pack/beta/shell.qml","ShellRoot {}","pack/beta/Bar.qml","Item {}");
                var choice=QmlThrows<QmlShellChoiceException>(()=>QmlShells.ImportZip(two),"several candidates must ask");
                QmlCheck(choice.Candidates.SequenceEqual(new[]{"pack/alpha","pack/beta"}),"candidates listed: "+String.Join(", ",choice.Candidates));
                QmlThrows<InvalidDataException>(()=>QmlShells.ImportZip(two,"pack/gamma"),"an unknown candidate was accepted");
                var beta=QmlShells.ImportZip(two,"pack/beta");
                QmlCheck(beta.Id=="beta" && File.Exists(Path.Combine(beta.ConfigDir,"Bar.qml")) && !File.Exists(Path.Combine(beta.Dir,@"config\alpha\shell.qml")),"chosen candidate imported");

                // Unique ids.
                var again=QmlShells.ImportZip(dots);
                QmlCheck(again.Id=="ii-2" && again.Name=="Ii (2)","a second import gets a new id and name: "+again.Id+", "+again.Name);
                QmlCheck(QmlShells.MakeId("ii")=="ii-3" && QmlShells.MakeId("Ünïcode  Bar!!")=="unicode-bar" && QmlShells.MakeId("  ")=="shell" &&
                    QmlShells.MakeId("Caelestia")=="caelestia" && QmlShells.ValidId(QmlShells.MakeId(new string('x',90))),"ids from names");

                // Template & Custom QML category.
                var hello=QmlShells.CreateFromTemplate("Hello bar");
                QmlCheck(hello.Id=="hello-bar" && hello.IsCustom && hello.Category=="Custom" &&
                    File.ReadAllText(Path.Combine(hello.ConfigDir,"shell.qml"))==QmlShells.TemplateQml &&
                    Format.S((Json)hello.Manifest["source"],"kind")=="template","template shell");

                // Manifest round trip keeps fields Studio does not know.
                hello.Manifest["name"]="Hello · bar";hello.Manifest["usePalette"]=true;hello.Manifest["futureField"]=new Json{{"x",3}};
                QmlShells.Save(hello);
                var loaded=QmlShells.Find("hello-bar");
                QmlCheck(loaded.Name=="Hello · bar" && Format.B(loaded.Manifest,"usePalette",false) && ((Json)loaded.Manifest["futureField"]).ContainsKey("x") &&
                    Format.JsonText(loaded.Manifest)==Format.JsonText(hello.Manifest),"manifest round trip");

                // Enabling requires the security acknowledgement, and SetActive enforces at most ONE active dotfile.
                QmlThrows<InvalidOperationException>(()=>QmlShells.SetEnabled(loaded,true),"enabled without acknowledgement");
                QmlCheck(!QmlShells.Find("hello-bar").Enabled,"a refused enable is not saved");
                QmlShells.Acknowledge(loaded);QmlShells.SetEnabled(loaded,true);
                QmlCheck(QmlShells.Find("hello-bar").Enabled && QmlShells.Find("hello-bar").Acknowledged && QmlShells.ActiveShell().Id=="hello-bar","enabled after acknowledgement");
                QmlShells.Acknowledge(beta);QmlShells.SetActive(beta);
                QmlCheck(QmlShells.Find("beta").Enabled && !QmlShells.Find("hello-bar").Enabled && QmlShells.List().Count(s=>s.Enabled)==1,"SetActive enforces single-active dotfile");
                QmlShells.SetActive(loaded);
                QmlCheck(QmlShells.Find("hello-bar").Enabled && !QmlShells.Find("beta").Enabled,"SetActive switches back cleanly");

                // No QmlHost: checks and previews explain themselves instead of failing.
                QmlCheck(QmlShells.FindHost()==null,"test host override");
                var check=QmlShells.Check(loaded);
                QmlCheck(!check.Ran && check.Message.Contains("not installed") && !File.Exists(loaded.DiagnosticsPath),"check without QmlHost");
                QmlCheck(!QmlShells.CheckAsync(loaded).Result.Ran,"async check without QmlHost");
                QmlThrows<FileNotFoundException>(()=>QmlShells.RunPreview(loaded),"preview without QmlHost");
                QmlThrows<InvalidOperationException>(()=>QmlShells.RunPreview(ii),"preview without acknowledgement");
                QmlCheck(loaded.StopEventName=="DesktopStudio.QmlHost.Stop.hello-bar","stop event name");
                int me;using(var self=System.Diagnostics.Process.GetCurrentProcess())me=self.Id;
                QmlCheck(!QmlShells.RunningElsewhere(loaded,new QmlShellStatus{Pid=me,State="running"}) &&
                    !QmlShells.RunningElsewhere(loaded,new QmlShellStatus{Pid=me,State="stopped"}) &&
                    !QmlShells.RunningElsewhere(loaded,new QmlShellStatus()) && !QmlShells.RunningElsewhere(loaded),"running elsewhere needs a live QmlHostCore");

                // Host output: status, diagnostics, log tail.
                File.WriteAllText(loaded.StatusPath,"{\"version\":1,\"pid\":1234,\"state\":\"running\",\"generation\":3,\"lastReload\":\"2026-11-28T12:01:02Z\","+
                    "\"errors\":[{\"file\":\"modules/bar/Bar.qml\",\"line\":12,\"column\":5,\"message\":\"Type Foo unavailable\"}],\"warnings\":4}");
                var status=QmlShells.ReadStatus(loaded);
                QmlCheck(status.State=="running" && status.Generation==3 && status.Warnings==4 && status.Errors.Count==1 &&
                    status.Errors[0].Where=="modules/bar/Bar.qml:12:5","status.json read");
                File.WriteAllText(loaded.DiagnosticsPath,"{\"version\":1,\"configDir\":\"x\",\"qmlFiles\":282,"+
                    "\"imports\":[{\"module\":\"Quickshell.Hyprland\",\"support\":\"partial\",\"count\":14,\"note\":\"workspaces map to virtual desktops\"},{\"module\":\"QtQuick\",\"support\":\"supported\",\"count\":200}],"+
                    "\"types\":[{\"name\":\"ScreencopyView\",\"support\":\"missing\",\"count\":8,\"files\":[\"a.qml\",\"b.qml\"]},{\"name\":\"GlobalShortcut\",\"support\":\"stub\",\"count\":2}],"+
                    "\"commands\":[{\"command\":\"nmcli\",\"support\":\"shim\",\"count\":12},{\"command\":\"hyprctl\",\"support\":\"missing\",\"count\":3}],"+
                    "\"summary\":{\"supported\":1,\"partial\":1,\"stub\":1,\"missing\":2}}");
                var diagnostics=QmlShells.ReadDiagnostics(loaded);
                var groups=diagnostics.Attention().ToList();
                QmlCheck(diagnostics.QmlFiles==282 && groups.Select(g=>g.Key).SequenceEqual(new[]{"missing","stub","partial"}) &&
                    groups[0].Count()==2 && groups[0].First().Name=="ScreencopyView" && groups[0].First().Files.Count==2,"diagnostics grouped by support");
                File.WriteAllText(loaded.LogPath,String.Join("\r\n",Enumerable.Range(1,300).Select(i=>"line "+i))+"\r\n");
                var tail=QmlShells.LogTail(loaded);
                QmlCheck(tail.Count==200 && tail[0]=="line 101" && tail[199]=="line 300","log tail");

                // Folder import of a nested dotfiles folder with sibling .config/hypr.
                string folder=Path.Combine(temp,"my-dots");
                Directory.CreateDirectory(Path.Combine(folder,@".config\quickshell\caelestia\modules"));
                Directory.CreateDirectory(Path.Combine(folder,@".config\hypr"));
                Directory.CreateDirectory(Path.Combine(folder,@".git"));
                File.WriteAllText(Path.Combine(folder,@".config\quickshell\caelestia\shell.qml"),"ShellRoot {}");
                File.WriteAllText(Path.Combine(folder,@".config\quickshell\caelestia\modules\Bar.qml"),"Item {}");
                File.WriteAllText(Path.Combine(folder,@".config\hypr\hyprland.conf"),"general { border_size = 2 }");
                File.WriteAllText(Path.Combine(folder,@".git\shell.qml"),"ignored");
                var cael=QmlShells.ImportFolder(folder);
                QmlCheck(cael.Id=="caelestia" && cael.HasHyprConfig && File.Exists(Path.Combine(cael.ConfigDir,@"modules\Bar.qml")) &&
                    Format.S((Json)cael.Manifest["source"],"kind")=="folder","folder import with sibling .config/hypr");
                QmlCheck(QmlShells.SafeJoin(temp,"a/b.qml").StartsWith(temp,StringComparison.OrdinalIgnoreCase),"safe join");
                QmlThrows<InvalidDataException>(()=>QmlShells.SafeJoin(temp,"../x"),"safe join escaped");

                // QML Dotfiles dedicated workspace: left selector (Imported vs Custom, zero CheckBoxes),
                // center overview cards, and right inspector subsections (General, Appearance, Tiling, Lock & Logs).
                ShowLayoutPage("qml");
                qmlSelected="hello-bar";qmlPage="overview";Refresh();
                QmlCheck(mode=="qml" && Get<Border>("QmlSelectorCard").Visibility==Visibility.Visible &&
                    Get<Grid>("QmlCenter").Visibility==Visibility.Visible,"QML Dotfiles workspace shown");

                var selectorItems=MergedElements(Get<StackPanel>("QmlSelectorList")).ToList();
                QmlCheck(!selectorItems.OfType<CheckBox>().Any(),"selector uses single-active controls, never per-dotfile CheckBoxes");
                QmlCheck(selectorItems.OfType<TextBlock>().Any(t=>t.Text.StartsWith("Imported dotfiles",StringComparison.Ordinal)) &&
                    selectorItems.OfType<TextBlock>().Any(t=>t.Text.StartsWith("Custom & templates",StringComparison.Ordinal)),"selector separates Imported and Custom QML");
                QmlCheck(selectorItems.OfType<Button>().Any(b=>AutomationProperties.GetName(b).StartsWith("Hello · bar, Running",StringComparison.Ordinal) && AutomationProperties.GetItemStatus(b)=="Selected"),"selected row names the shell and its state");

                var inspectorAll=MergedElements(Side).ToList();
                foreach(string label in new[]{"Import zip…","Import folder…","New from template","Open folder","Open in editor","Re-check","Run now (preview)","Remove…"})
                    QmlCheck(inspectorAll.OfType<Button>().Any(b=>Equals(b.Content,label)),"button "+label);
                QmlCheck(!inspectorAll.OfType<Button>().Single(b=>Equals(b.Content,"Re-check")).IsEnabled,"Re-check waits for QmlHost");

                // Lock & Logs subsection carries status errors, diagnostics, and log box.
                qmlPage="lock";Refresh();
                var lockAll=MergedElements(Side).ToList();
                QmlCheck(lockAll.OfType<TextBlock>().Any(t=>t.Text.StartsWith("modules/bar/Bar.qml:12:5",StringComparison.Ordinal)),"status errors show file:line");
                QmlCheck(lockAll.OfType<TextBlock>().Any(t=>t.Text.StartsWith("ScreencopyView (type)",StringComparison.Ordinal)) &&
                    lockAll.OfType<TextBlock>().Any(t=>t.Text=="Missing on Windows · 2"),"diagnostics list");
                QmlCheck(lockAll.OfType<TextBox>().Any(t=>AutomationProperties.GetName(t)=="QML log for Hello · bar" && t.Text.EndsWith("line 300",StringComparison.Ordinal)),"log box");

                // Selecting end-4 (ii) exposes Open dotfile settings and panel family switcher.
                qmlSelected="ii";qmlPage="overview";Refresh();
                var centerAll=MergedElements(Get<StackPanel>("QmlOverviewHost")).ToList();
                QmlCheck(centerAll.OfType<Button>().Any(b=>Equals(b.Content,"Open dotfile settings")) &&
                    centerAll.OfType<Button>().Any(b=>Equals(b.Content,"Open welcome app")),"end-4 settings and welcome buttons shown");
                QmlCheck(centerAll.OfType<TextBlock>().Any(t=>t.Text=="End-4 panel style"),"end-4 panel style switcher shown");

                // Activating an untrusted shell asks; declining keeps the previous active shell, accepting switches exclusively.
                var asked=new List<string>();
                qmlAsk=title=>{asked.Add(title);return false;};
                var actBtn=MergedElements(Get<StackPanel>("QmlSelectorList")).OfType<Button>().Single(b=>AutomationProperties.GetName(b)=="Activate Ii");
                actBtn.RaiseEvent(new RoutedEventArgs(System.Windows.Controls.Primitives.ButtonBase.ClickEvent));
                QmlCheck(asked.Count==1 && asked[0]=="Trust Ii?" && !QmlShells.Find("ii").Enabled && !QmlShells.Find("ii").Acknowledged && QmlShells.Find("hello-bar").Enabled,"declined notice keeps previous shell active");
                qmlAsk=title=>{asked.Add(title);return true;};
                actBtn=MergedElements(Get<StackPanel>("QmlSelectorList")).OfType<Button>().Single(b=>AutomationProperties.GetName(b)=="Activate Ii");
                actBtn.RaiseEvent(new RoutedEventArgs(System.Windows.Controls.Primitives.ButtonBase.ClickEvent));
                QmlCheck(asked.Count==2 && QmlShells.Find("ii").Enabled && QmlShells.Find("ii").Acknowledged && !QmlShells.Find("hello-bar").Enabled &&
                    QmlShells.List().Count(s=>s.Enabled)==1,"accepted notice activates Ii exclusively and turns off Hello · bar");

                // Clicking Windows Ricing (QML off) in the selector turns off all QML dotfiles.
                var offModeBtn=MergedElements(Get<StackPanel>("QmlSelectorList")).OfType<Button>().Single(b=>AutomationProperties.GetName(b).StartsWith("Windows Ricing (QML off)",StringComparison.Ordinal));
                offModeBtn.RaiseEvent(new RoutedEventArgs(System.Windows.Controls.Primitives.ButtonBase.ClickEvent));
                QmlCheck(QmlShells.List().All(s=>!s.Enabled),"Windows Ricing selector option deactivates all QML shells");
                var samples=QmlShells.BundledSamples();
                QmlCheck(samples!=null,"BundledSamples returns sample catalog safely");

                // Settings search from Windows Widgets offers QML Dotfiles matches, and inside QML Dotfiles finds every subsection.
                ShowView("layout",false);
                Get<TextBox>("SettingsSearch").Text="Import zip";
                var crossLink=MergedElements(Side).OfType<Button>().FirstOrDefault(b=>AutomationProperties.GetName(b)=="Show matches in QML Dotfiles");
                QmlCheck(crossLink!=null,"settings search in Layout offers QML Dotfiles matches");
                crossLink.RaiseEvent(new RoutedEventArgs(System.Windows.Controls.Primitives.ButtonBase.ClickEvent));
                QmlCheck(mode=="qml" && MergedElements(Side).OfType<Button>().Any(b=>Equals(b.Content,"Import zip…") && IsShownInTree(b)),"cross-view search opens QML Dotfiles with matches");
                Get<TextBox>("SettingsSearch").Text="";

                // Remove goes to the trash folder in tests (the Recycle Bin otherwise).
                var removed=QmlShells.Find("ii-2");
                string where=QmlShells.Remove(removed,false);
                QmlCheck(!Directory.Exists(removed.Dir) && Directory.Exists(where) && QmlShells.Find("ii-2")==null,"remove moves the shell away");
                QmlCheck(QmlShells.MakeId("ii")=="ii-2","a removed id can be reused");
                TestQmlExclusiveNotice(root); // QmlExclusiveNotice.cs
                TestQmlAdminHelper(Path.Combine(temp,"tiling-status")); // QmlTiling.cs
            }finally{
                qmlAsk=null;qmlSelected=null;qmlPage=oldQmlPage;
                QmlShells.RootOverride=keepRoot;QmlShells.HostOverride=keepHost;
                mode=oldMode;selected=oldSelected;layoutPage="general";Refresh();
                try{Directory.Delete(temp,true);}catch(Exception){}
            }
        }
    }
}
