using System;
using System.Collections.Generic;
using System.IO;
using System.Linq;
using System.Windows;
using System.Windows.Automation;
using System.Windows.Controls;
using System.Windows.Threading;

namespace DesktopStudio
{
    // Saved profiles self-test (Studio.exe --self-test): the profile library, recent.json, the rows in
    // Layout settings › General and the exclusive QML shell switch, all under temporary roots.
    internal sealed partial class Editor
    {
        static void SavedCheck(bool ok,string message){if(!ok)throw new InvalidOperationException("Saved profiles: "+message);}

        void SavedPump(){window.Dispatcher.Invoke(DispatcherPriority.ApplicationIdle,new Action(delegate{}));}

        List<Button> SavedRows(string group)
        {
            var list=MergedElements(Side).OfType<StackPanel>().LastOrDefault(p=>AutomationProperties.GetName(p)==group && IsShownInTree(p));
            return list==null?new List<Button>():MergedElements(list).OfType<Button>().Where(b=>b.Content is StackPanel).ToList();
        }

        internal void TestSavedProfiles()
        {
            string temp=Path.Combine(Path.GetTempPath(),"ds-saved-profiles-"+Guid.NewGuid().ToString("N"));
            string keepFolder=ProfileLibrary.FolderOverride,keepRoot=QmlShells.RootOverride,keepHost=QmlShells.HostOverride;
            string oldMode=mode,oldSelected=selected;
            Directory.CreateDirectory(temp);
            try{
                string folder=Path.Combine(temp,"profiles"),elsewhere=Path.Combine(temp,"elsewhere");
                ProfileLibrary.FolderOverride=folder;
                QmlShells.RootOverride=Path.Combine(temp,"shells");
                QmlShells.HostOverride=Path.Combine(temp,"no-host","QmlHost.exe");
                SavedCheck(ProfileFolder==folder && ProfileLibrary.FolderFor(@"C:\x\layout.json")==folder,"library override");
                ProfileLibrary.FolderOverride=null;
                SavedCheck(ProfileLibrary.FolderFor(@"C:\x\layout.json")==@"C:\x\profiles","library sits beside layout.json");
                ProfileLibrary.FolderOverride=folder;

                // Empty: nothing listed, nothing created, the empty-state line shown, no QML group.
                SavedCheck(ProfileLibrary.List(folder).Count==0 && !Directory.Exists(folder),"an empty library lists nothing and is not created");
                ShowLayoutPage("general");
                SavedCheck(MergedElements(Side).OfType<TextBlock>().Any(t=>t.Text==SavedProfilesEmpty && IsShownInTree(t)),"empty state");
                SavedCheck(!MergedElements(Side).OfType<StackPanel>().Any(p=>AutomationProperties.GetName(p)=="QML shells"),"no QML group without shells");

                // Library files: names from the JSON, the file name when it has none or cannot be read.
                Directory.CreateDirectory(folder);Directory.CreateDirectory(elsewhere);
                var alpha=Format.Preset(Format.Presets[1]);alpha["name"]="Alpha";
                string a=Path.Combine(folder,"alpha.json"),b=Path.Combine(folder,"broken.json"),c=Path.Combine(elsewhere,"gamma.json");
                File.WriteAllText(a,Format.JsonText(alpha));
                File.WriteAllText(b,"{\"version\":1,\"widgets\":");
                var gamma=Format.Preset(Format.Presets[0]);gamma["name"]="Gamma";
                File.WriteAllText(c,Format.JsonText(gamma));
                File.WriteAllText(Path.Combine(folder,"notes.txt"),"not a profile");
                File.SetLastWriteTime(a,DateTime.Now.AddHours(-3));File.SetLastWriteTime(b,DateTime.Now.AddHours(-2));File.SetLastWriteTime(c,DateTime.Now.AddHours(-1));
                SavedCheck(ProfileLibrary.ReadName(a)=="Alpha" && ProfileLibrary.ReadName(b)=="broken","name with file-name fallback");

                // recent.json: outside files only, most recent first, de-duplicated, capped, missing files pruned.
                ProfileLibrary.Remember(folder,a);
                SavedCheck(ProfileLibrary.ReadRecent(folder).Count==0,"library files are not added to recent");
                ProfileLibrary.Remember(folder,c);
                var extra=new List<string>();
                for(int i=0;i<25;i++){string f=Path.Combine(elsewhere,"old"+i+".json");File.WriteAllText(f,"{}");File.SetLastWriteTime(f,DateTime.Now.AddDays(-10-i));extra.Add(f);ProfileLibrary.Remember(folder,f);}
                ProfileLibrary.Remember(folder,c);
                var recent=ProfileLibrary.ReadRecent(folder);
                SavedCheck(recent.Count==ProfileLibrary.MaxRecent && recent[0]==c && recent.Count(r=>r==c)==1,"recent is capped, newest first, de-duplicated");
                foreach(string f in extra)File.Delete(f);
                string missing=Path.Combine(elsewhere,"gone.json");
                File.WriteAllText(Path.Combine(folder,ProfileLibrary.RecentFile),Format.JsonText(new Dictionary<string,object>{{"version",1},{"recent",new List<string>{missing,c,a,c}}}));
                recent=ProfileLibrary.ReadRecent(folder);
                SavedCheck(recent.Count==2 && recent[0]==c && recent[1]==a,"missing files are dropped on read: "+String.Join(", ",recent));
                SavedCheck(!File.ReadAllText(Path.Combine(folder,ProfileLibrary.RecentFile)).Contains("gone.json"),"pruned list is written back");

                // Listing: library + recent, recent.json and non-json skipped, de-duplicated by path, newest first.
                var listed=ProfileLibrary.List(folder);
                SavedCheck(listed.Select(p=>p.Name).SequenceEqual(new[]{"Gamma","broken","Alpha"}),"listing order: "+String.Join(", ",listed.Select(p=>p.Name)));
                SavedCheck(listed[0].InLibrary==false && listed[2].InLibrary,"library and recent entries are told apart");
                SavedCheck(ProfileLibrary.List(folder,a).All(p=>p.File!=a),"the live profile is not listed");

                // Load Profile from elsewhere is remembered.
                string delta=Path.Combine(elsewhere,"delta.json");
                var deltaJson=Format.Preset(Format.Presets[0]);deltaJson["name"]="Delta";File.WriteAllText(delta,Format.JsonText(deltaJson));
                string before=Format.JsonText(layout);int edits=history.Count;
                SavedCheck(LoadProfileFrom(delta) && ProfileLibrary.ReadRecent(folder)[0]==delta,"Load Profile remembers the file");
                Undo();SavedCheck(Format.JsonText(layout)==before && history.Count==edits,"Undo after Load Profile");

                // The rows: names with file and date, clicking loads (one Undo step).
                ShowLayoutPage("general");
                var rows=SavedRows("Saved profiles");
                SavedCheck(rows.Count==4,"one row per profile, got "+rows.Count);
                var alphaRow=rows.Single(r=>AutomationProperties.GetName(r).StartsWith("Alpha, alpha.json · ",StringComparison.Ordinal));
                SavedCheck(alphaRow.Focusable && alphaRow.IsTabStop && AutomationProperties.GetHelpText(alphaRow).Contains("Ctrl+Z") && alphaRow.ContextMenu!=null &&
                    alphaRow.ContextMenu.Items.Count==2,"row is focusable, explained and has a menu");
                SavedCheck(MergedElements(Side).OfType<Button>().Any(x=>AutomationProperties.GetName(x)=="More actions for Alpha"),"trailing actions button");
                SavedCheck(!MergedElements(Side).OfType<TextBlock>().Any(t=>t.Text==SavedProfilesEmpty),"no empty state with profiles");
                alphaRow.RaiseEvent(new RoutedEventArgs(System.Windows.Controls.Primitives.ButtonBase.ClickEvent));SavedPump();
                SavedCheck(Format.S(layout,"name")=="Alpha" && history.Count==edits+1,"clicking a row loads the profile");
                Undo();SavedCheck(Format.JsonText(layout)==before,"Undo restores the profile");

                // Remove from list: a recent entry only leaves recent.json; a library file leaves the folder.
                var gammaEntry=ProfileLibrary.List(folder).Single(p=>p.Name=="Gamma");
                RemoveSavedProfile(gammaEntry);
                SavedCheck(File.Exists(c) && !ProfileLibrary.ReadRecent(folder).Contains(c),"recent entry forgotten, file kept");
                var brokenEntry=ProfileLibrary.List(folder).Single(p=>p.Name=="broken");
                RemoveSavedProfile(brokenEntry);
                SavedCheck(!File.Exists(b) && Directory.GetFiles(Path.Combine(folder,".trash")).Length==1 && ProfileLibrary.List(folder).All(p=>p.Name!="broken"),
                    "library file moved away (trash folder in tests)");

                // QML shells: exclusive switch, the security notice for untrusted shells, clicking the one that is on turns it off.
                var cael=QmlShells.CreateFromTemplate("Caelestia");
                var ii=QmlShells.CreateFromTemplate("End-4 ii");
                var waffle=QmlShells.CreateFromTemplate("End-4 waffle");
                QmlShells.Acknowledge(cael);QmlShells.Acknowledge(waffle);
                Func<string,bool> on=id=>QmlShells.Find(id).Enabled;
                UseQmlShell(cael.Id);
                SavedCheck(on(cael.Id) && !on(ii.Id) && !on(waffle.Id),"choosing a shell turns it on");
                UseQmlShell(waffle.Id);
                SavedCheck(!on(cael.Id) && !on(ii.Id) && on(waffle.Id),"choosing another turns the others off");
                var asked=new List<string>();
                qmlAsk=title=>{asked.Add(title);return false;};
                UseQmlShell(ii.Id);
                SavedCheck(asked.Count==1 && asked[0]=="Trust End-4 ii?" && !on(ii.Id) && !QmlShells.Find(ii.Id).Acknowledged && on(waffle.Id),"declined notice changes nothing");
                qmlAsk=null;
                UseQmlShell(ii.Id);
                SavedCheck(!on(ii.Id) && on(waffle.Id),"tests never block on the notice and keep the shell off");
                qmlAsk=title=>{asked.Add(title);return true;};
                UseQmlShell(ii.Id);
                SavedCheck(asked.Count==2 && on(ii.Id) && QmlShells.Find(ii.Id).Acknowledged && !on(waffle.Id) && !on(cael.Id),"accepted notice enables only that shell");
                UseQmlShell(ii.Id);
                SavedCheck(QmlShells.List().All(s=>!s.Enabled),"choosing the shell that is on turns it off");
                UseQmlShell(cael.Id);
                var shellRows=SavedRows("QML shells");
                SavedCheck(shellRows.Count==3,"one row per QML shell, got "+shellRows.Count);
                var caelRow=shellRows.Single(r=>AutomationProperties.GetName(r)=="Caelestia, QML shell · On");
                SavedCheck(AutomationProperties.GetItemStatus(caelRow)=="On" && ((string)caelRow.ToolTip).Contains("layout stays as it is") &&
                    shellRows.Count(r=>AutomationProperties.GetName(r).EndsWith("QML shell · Off",StringComparison.Ordinal))==2,"shell rows show On/Off");
                caelRow.RaiseEvent(new RoutedEventArgs(System.Windows.Controls.Primitives.ButtonBase.ClickEvent));
                SavedCheck(!on(cael.Id),"clicking the shell that is on turns it off");

                // Settings search reaches the list.
                Get<TextBox>("SettingsSearch").Text="Saved profiles";
                SavedCheck(SavedRows("Saved profiles").Count>0,"settings search reaches saved profiles");
                Get<TextBox>("SettingsSearch").Text="";
            }finally{
                qmlAsk=null;
                ProfileLibrary.FolderOverride=keepFolder;QmlShells.RootOverride=keepRoot;QmlShells.HostOverride=keepHost;
                mode=oldMode;selected=oldSelected;layoutPage="general";Refresh();
                try{Directory.Delete(temp,true);}catch(Exception){}
            }
        }
    }
}
