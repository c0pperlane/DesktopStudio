using System;
using System.Collections;
using System.Collections.Generic;
using System.Diagnostics;
using System.Globalization;
using System.IO;
using System.Linq;
using System.Windows;
using System.Windows.Automation;
using System.Windows.Controls;
using System.Windows.Input;
using System.Windows.Threading;
using Json=System.Collections.Generic.Dictionary<string,object>;

namespace DesktopStudio
{
    // One saved profile: a .json in the profile library (profiles\ next to layout.json), or a file elsewhere
    // that was saved or loaded recently (profiles\recent.json).
    internal sealed class SavedProfile
    {
        internal string File,Name;
        internal DateTime Modified;
        internal bool InLibrary;
        internal string FileName{get{return Path.GetFileName(File);}}
    }

    // The profile library. No UI: the Saved profiles list in Layout settings › General is drawn below.
    internal static class ProfileLibrary
    {
        internal const string RecentFile="recent.json";
        internal const int MaxRecent=20;
        // Tests point the library somewhere else; null means profiles\ beside the live layout.json.
        internal static string FolderOverride;

        internal static string FolderFor(string layoutPath)
        {
            if(!String.IsNullOrEmpty(FolderOverride))return FolderOverride;
            return Path.Combine(Path.GetDirectoryName(Path.GetFullPath(layoutPath)),"profiles");
        }

        static string Full(string file){try{return Path.GetFullPath(file);}catch(Exception){return file;}}
        static bool Same(string a,string b){return String.Equals(Full(a),Full(b),StringComparison.OrdinalIgnoreCase);}
        internal static bool InFolder(string folder,string file)
        {
            string dir=Path.GetDirectoryName(Full(file));
            return dir!=null && String.Equals(dir.TrimEnd('\\'),Full(folder).TrimEnd('\\'),StringComparison.OrdinalIgnoreCase);
        }

        // Absolute paths, most recent first. Files that no longer exist are dropped (and the list rewritten).
        internal static List<string> ReadRecent(string folder)
        {
            var list=new List<string>();
            string file=Path.Combine(folder,RecentFile);
            if(!File.Exists(file))return list;
            int stored=0;
            try{
                var j=QmlShells.ParseObject(File.ReadAllText(file));
                var items=j.ContainsKey("recent")?j["recent"] as IList:null;
                if(items!=null)foreach(object o in items){
                    var s=o as string;if(String.IsNullOrWhiteSpace(s))continue;stored++;
                    if(!Path.IsPathRooted(s) || !File.Exists(s) || list.Any(x=>Same(x,s)))continue;
                    list.Add(Full(s));
                }
            }catch(Exception){return list;}
            if(list.Count>MaxRecent)list=list.Take(MaxRecent).ToList();
            if(list.Count!=stored)try{WriteRecent(folder,list);}catch(Exception){}
            return list;
        }

        static void WriteRecent(string folder,List<string> list)
        {
            QmlShells.WriteText(Path.Combine(folder,RecentFile),Format.JsonText(new Json{{"version",1},{"recent",list.Take(MaxRecent).ToList()}}));
        }

        // A profile saved or loaded outside the library goes to the top of recent.json.
        internal static void Remember(string folder,string file)
        {
            if(InFolder(folder,file))return;
            var list=ReadRecent(folder);
            list.RemoveAll(x=>Same(x,file));
            list.Insert(0,Full(file));
            WriteRecent(folder,list);
        }

        internal static void Forget(string folder,string file)
        {
            var list=ReadRecent(folder);
            if(list.RemoveAll(x=>Same(x,file))>0)WriteRecent(folder,list);
        }

        // The profile's "name", else the file name without .json. Large or unreadable files use the file name.
        internal static string ReadName(string file)
        {
            string fallback=Path.GetFileNameWithoutExtension(file);
            try{
                if(new FileInfo(file).Length>(8<<20))return fallback;
                string name=Format.S(QmlShells.ParseObject(Format.ReadShared(file)),"name").Trim();
                return name.Length>0?name:fallback;
            }catch(Exception){return fallback;}
        }

        // Library files (except recent.json) and recent files, de-duplicated, newest first. Never creates the folder.
        internal static List<SavedProfile> List(string folder,string exclude=null)
        {
            var files=new List<Tuple<string,bool>>();
            if(Directory.Exists(folder))
                foreach(string f in Directory.GetFiles(folder,"*.json",SearchOption.TopDirectoryOnly))
                    if(!String.Equals(Path.GetFileName(f),RecentFile,StringComparison.OrdinalIgnoreCase) &&
                       String.Equals(Path.GetExtension(f),".json",StringComparison.OrdinalIgnoreCase))files.Add(Tuple.Create(Full(f),true));
            foreach(string f in ReadRecent(folder))files.Add(Tuple.Create(f,false));
            var result=new List<SavedProfile>();
            foreach(var f in files){
                if(result.Any(p=>Same(p.File,f.Item1)) || (exclude!=null && Same(exclude,f.Item1)))continue;
                DateTime when;try{when=File.GetLastWriteTime(f.Item1);}catch(Exception){continue;}
                result.Add(new SavedProfile{File=f.Item1,Name=ReadName(f.Item1),Modified=when,InLibrary=f.Item2});
            }
            return result.OrderByDescending(p=>p.Modified).ThenBy(p=>p.Name,StringComparer.CurrentCultureIgnoreCase).ToList();
        }

        // Library files go to the Recycle Bin (or, when recycle is false in tests, profiles\.trash);
        // a recent entry only leaves recent.json.
        internal static string Remove(string folder,SavedProfile profile,bool recycle)
        {
            if(!profile.InLibrary){Forget(folder,profile.File);return "list";}
            if(recycle && QmlShells.Recycle(profile.File))return "Recycle Bin";
            string trash=Path.Combine(folder,".trash");Directory.CreateDirectory(trash);
            string dest=Path.Combine(trash,Path.GetFileNameWithoutExtension(profile.File)+"-"+Guid.NewGuid().ToString("N").Substring(0,6)+".json");
            File.Move(profile.File,dest);
            return dest;
        }
    }

    // Layout settings › General › Profile › Saved profiles, and the QML shells switch beside them.
    internal sealed partial class Editor
    {
        FileSystemWatcher savedProfilesWatch,savedShellsWatch;
        DispatcherTimer savedProfilesTimer;

        internal const string SavedProfilesEmpty="Profiles you save appear here.";
        string ProfileFolder{get{return ProfileLibrary.FolderFor(path);}}

        // Called by Save Profile and Load Profile (EditorProfiles.cs) with the file they used. Self-tests
        // without a library override never write beside their temporary layout.
        void ProfileUsed(string file)
        {
            if(test && ProfileLibrary.FolderOverride==null)return;
            try{ProfileLibrary.Remember(ProfileFolder,file);}catch(Exception){}
        }

        // Save Profile's dialog opens in the library; it is created on first use.
        string ProfileSaveFolder()
        {
            try{Directory.CreateDirectory(ProfileFolder);return ProfileFolder;}catch(Exception){return null;}
        }

        void SavedProfilesList()
        {
            bool contrast=SystemParameters.HighContrast;
            Label("Saved profiles");
            var list=new StackPanel{Margin=new Thickness(0,0,0,2)};
            AutomationProperties.SetName(list,"Saved profiles");
            List<SavedProfile> profiles;
            try{profiles=ProfileLibrary.List(ProfileFolder,path);}catch(Exception){profiles=new List<SavedProfile>();}
            if(profiles.Count==0){
                var empty=Text(SavedProfilesEmpty,12,false);empty.TextWrapping=TextWrapping.Wrap;empty.TextTrimming=TextTrimming.None;
                empty.Margin=new Thickness(0,2,0,5);
                empty.Foreground=contrast?SystemColors.GrayTextBrush:Brush("#BDBDBD");
                list.Children.Add(empty);
            }
            foreach(var profile in profiles)list.Children.Add(SavedProfileRow(profile,contrast));
            Side.Children.Add(list);

            List<QmlShell> shells;
            try{shells=QmlShells.List();}catch(Exception){shells=new List<QmlShell>();}
            if(shells.Count>0){
                Label("QML shells");
                var group=new StackPanel{Margin=new Thickness(0,0,0,2)};
                AutomationProperties.SetName(group,"QML shells");
                foreach(var shell in shells)group.Children.Add(SavedShellRow(shell,contrast));
                Side.Children.Add(group);
            }
            EnsureSavedProfilesWatch();
        }

        // Two lines, name over a muted caption, filling a full-width keyboard-focusable button.
        Button SavedRow(string title,string caption,string tip,bool on,bool contrast)
        {
            var text=new StackPanel();
            var name=Text(title,13,on);
            var sub=Text(caption,11.5,false);
            text.Children.Add(name);text.Children.Add(sub);
            var row=new Button{Content=text,HorizontalAlignment=HorizontalAlignment.Stretch,HorizontalContentAlignment=HorizontalAlignment.Left,
                Padding=new Thickness(8,4,8,4),Margin=new Thickness(0,2,0,2),ToolTip=tip,Focusable=true,IsTabStop=true};
            if(contrast){
                row.Background=SystemColors.ControlBrush;row.BorderBrush=SystemColors.WindowTextBrush;row.BorderThickness=new Thickness(on?2:1);
                sub.Foreground=SystemColors.GrayTextBrush;
            }else{
                string accent=Format.S(Format.EffectiveTheme(layout,null),"accent");
                string fill=on?Palette.TintHex("#262626",accent,.22):"#1A1A1A";
                row.Background=Brush(fill);row.BorderThickness=new Thickness(on?2:0);
                row.BorderBrush=on?Brush(ReadableAccent(accent,fill,Wcag.NonText)):null;
                name.Foreground=Brush("#F2F2F2");sub.Foreground=Brush("#BDBDBD");
            }
            AutomationProperties.SetHelpText(row,tip);
            return row;
        }

        FrameworkElement SavedProfileRow(SavedProfile profile,bool contrast)
        {
            string date=profile.Modified.ToString("d MMM yyyy, HH:mm",CultureInfo.CurrentCulture);
            string caption=profile.FileName+" · "+date;
            string tip="Load "+profile.Name+" from "+profile.File+" (Ctrl+Z to go back)";
            var row=SavedRow(profile.Name,caption,tip,false,contrast);
            AutomationProperties.SetName(row,profile.Name+", "+caption);
            row.Click+=delegate{AfterPendingEdits(delegate{LoadProfileFrom(profile.File);});};

            var menu=new ContextMenu();
            var show=new MenuItem{Header="Show in folder"};
            show.Click+=delegate{ShowProfileInFolder(profile);};
            var remove=new MenuItem{Header=profile.InLibrary?"Remove from list (to Recycle Bin)":"Remove from list"};
            AutomationProperties.SetHelpText(remove,profile.InLibrary?"Moves "+profile.FileName+" to the Recycle Bin.":"Forgets "+profile.FileName+"; the file stays where it is.");
            remove.Click+=delegate{RemoveSavedProfile(profile);};
            menu.Items.Add(show);menu.Items.Add(remove);
            row.ContextMenu=menu;

            var more=new Button{Content="",FontFamily=StudioIcons.Font,FontSize=14,Padding=new Thickness(8,0,8,0),Margin=new Thickness(4,2,0,2),
                ToolTip="More actions for "+profile.Name,VerticalAlignment=VerticalAlignment.Stretch};
            if(contrast){more.Background=SystemColors.ControlBrush;more.BorderBrush=SystemColors.WindowTextBrush;}
            else{more.Background=Brush("#1A1A1A");more.Foreground=Brush("#DADADA");more.BorderThickness=new Thickness(0);}
            AutomationProperties.SetName(more,"More actions for "+profile.Name);
            AutomationProperties.SetHelpText(more,"Show in folder or remove from the list");
            more.Click+=delegate{menu.PlacementTarget=more;menu.Placement=System.Windows.Controls.Primitives.PlacementMode.Bottom;menu.IsOpen=true;};

            var grid=new Grid();
            grid.ColumnDefinitions.Add(new ColumnDefinition());
            grid.ColumnDefinitions.Add(new ColumnDefinition{Width=GridLength.Auto});
            grid.Children.Add(row);
            Grid.SetColumn(more,1);grid.Children.Add(more);
            return grid;
        }

        FrameworkElement SavedShellRow(QmlShell shell,bool contrast)
        {
            string caption="QML shell · "+(shell.Enabled?"On":"Off");
            string tip=(shell.Enabled?"Turn "+shell.Name+" off.":"Turn "+shell.Name+" on and the other QML shells off.")+
                " Your Desktop Studio layout stays as it is.";
            var row=SavedRow(shell.Name,caption,tip,shell.Enabled,contrast);
            AutomationProperties.SetName(row,shell.Name+", "+caption);
            AutomationProperties.SetItemStatus(row,shell.Enabled?"On":"Off");
            row.Click+=delegate{UseQmlShell(shell.Id);};
            return row;
        }

        // Exclusive: one QML shell on at a time from this list. Choosing the one that is on turns it off.
        internal void UseQmlShell(string id)
        {
            var shells=QmlShells.List();
            var shell=shells.FirstOrDefault(s=>s.Id==id);
            if(shell==null){RebuildInspector();return;}
            try{
                if(shell.Enabled){QmlShells.SetEnabled(shell,false);Note(shell.Name+" is off. Your Desktop Studio layout stays as it is.");}
                else{
                    if(!QmlTrust(shell)){Note(shell.Name+" stays off.");RebuildInspector();return;}
                    foreach(var other in shells)if(other!=shell && other.Enabled)QmlShells.SetEnabled(other,false);
                    QmlShells.SetEnabled(shell,true);
                    Note(shell.Name+" is on; other QML shells are off. Your Desktop Studio layout stays as it is.");
                }
            }catch(Exception e){NoteError("Could not change "+shell.Name+". "+e.GetBaseException().Message);}
            RebuildInspector();
        }

        void ShowProfileInFolder(SavedProfile profile)
        {
            string message="Showed "+profile.FileName+" in File Explorer.";
            if(test){Note(message);return;}
            try{using(Process.Start(new ProcessStartInfo("explorer.exe","/select,\""+profile.File+"\""){UseShellExecute=true})){}Note(message);}
            catch(Exception e){NoteError("Could not open the folder of "+profile.FileName+". "+e.GetBaseException().Message);}
        }

        internal void RemoveSavedProfile(SavedProfile profile)
        {
            try{
                string where=ProfileLibrary.Remove(ProfileFolder,profile,!test);
                Note(where=="list"?"Removed "+profile.Name+" from the list. The file stays where it is.":
                    "Moved "+profile.FileName+" to the "+(where=="Recycle Bin"?"Recycle Bin":"profiles trash folder")+".");
            }catch(Exception e){NoteError("Could not remove "+profile.Name+". "+e.GetBaseException().Message);}
            RebuildInspector();
        }

        // Refreshes the General page when a profile is added to or leaves the library, or a QML shell is
        // turned on or off, added or removed. Not in tests or renders.
        void EnsureSavedProfilesWatch()
        {
            if(test)return;
            if(savedProfilesTimer==null){
                savedProfilesTimer=new DispatcherTimer{Interval=TimeSpan.FromMilliseconds(500)};
                savedProfilesTimer.Tick+=delegate{
                    savedProfilesTimer.Stop();
                    if(!(mode=="layout" && layoutPage=="general" && selectedIds.Count==0 && SettingsQuery.Length==0))return;
                    // Never rebuild under a half-typed Profile name; try again shortly.
                    if(Keyboard.FocusedElement is TextBox && Side.IsKeyboardFocusWithin){savedProfilesTimer.Start();return;}
                    RebuildInspector();
                };
            }
            Action poke=()=>window.Dispatcher.BeginInvoke((Action)delegate{savedProfilesTimer.Stop();savedProfilesTimer.Start();});
            if(savedProfilesWatch==null && Directory.Exists(ProfileFolder)){
                try{
                    savedProfilesWatch=new FileSystemWatcher(ProfileFolder,"*.json"){NotifyFilter=NotifyFilters.LastWrite|NotifyFilters.FileName};
                    FileSystemEventHandler changed=(s,e)=>poke();
                    savedProfilesWatch.Changed+=changed;savedProfilesWatch.Created+=changed;savedProfilesWatch.Deleted+=changed;
                    savedProfilesWatch.Renamed+=(s,e)=>poke();
                    savedProfilesWatch.EnableRaisingEvents=true;
                }catch(Exception){savedProfilesWatch=null;}
            }
            string root=QmlShells.Root;
            if(savedShellsWatch==null && Directory.Exists(root)){
                try{
                    savedShellsWatch=new FileSystemWatcher(root){IncludeSubdirectories=true,NotifyFilter=NotifyFilters.LastWrite|NotifyFilters.FileName|NotifyFilters.DirectoryName};
                    FileSystemEventHandler changed=(s,e)=>{
                        string rel=e.FullPath.Length>root.TrimEnd('\\').Length+1?e.FullPath.Substring(root.TrimEnd('\\').Length+1):"";
                        bool topFolder=rel.Length>0 && rel.IndexOf('\\')<0;
                        // shell.json only: status and logs change often and do not change On/Off.
                        if(topFolder || (Path.GetFileName(e.FullPath)=="shell.json" && rel.Split('\\').Length==2))poke();
                    };
                    savedShellsWatch.Changed+=changed;savedShellsWatch.Created+=changed;savedShellsWatch.Deleted+=changed;
                    savedShellsWatch.Renamed+=(s,e)=>changed(s,e);
                    savedShellsWatch.EnableRaisingEvents=true;
                }catch(Exception){savedShellsWatch=null;}
            }
        }
    }
}
