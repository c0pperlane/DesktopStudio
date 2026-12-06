using System;
using System.ComponentModel;
using System.Diagnostics;
using System.IO;
using System.Linq;
using System.Windows;
using System.Windows.Automation;
using System.Windows.Controls;
using System.Windows.Controls.Primitives;
using System.Windows.Threading;
using Microsoft.Win32;
using Json=System.Collections.Generic.Dictionary<string,object>;

namespace DesktopStudio
{
    // Layout settings › General › Profile: Save, Load and Edit Profile, and the confirmation shared by
    // every action that replaces the whole profile (Load Profile).
    internal sealed partial class Editor
    {
        internal const string SaveProfileLabel="Save Profile",LoadProfileLabel="Load Profile",EditProfileLabel="Edit Profile";

        // One row of three equal buttons, each an icon over its label. Labels wrap at large text sizes.
        void ProfileActions()
        {
            var row=new UniformGrid{Columns=3,Margin=new Thickness(0,8,0,2)};
            bool contrast=SystemParameters.HighContrast;
            Action<string,string,string,Action> add=(glyph,label,hint,action)=>{
                var content=new StackPanel{HorizontalAlignment=HorizontalAlignment.Center};
                var icon=new TextBlock{Text=glyph,FontFamily=StudioIcons.Font,FontSize=16,HorizontalAlignment=HorizontalAlignment.Center,Margin=new Thickness(0,1,0,4)};
                var caption=Text(label,12,false);caption.TextWrapping=TextWrapping.Wrap;caption.TextTrimming=TextTrimming.None;
                caption.TextAlignment=TextAlignment.Center;caption.HorizontalAlignment=HorizontalAlignment.Center;
                content.Children.Add(icon);content.Children.Add(caption);
                var button=new Button{Content=content,Padding=new Thickness(6,7,6,7),Margin=new Thickness(0,0,row.Children.Count<2?4:0,0),
                    HorizontalContentAlignment=HorizontalAlignment.Stretch,VerticalContentAlignment=VerticalAlignment.Top,ToolTip=hint};
                if(contrast){button.Background=SystemColors.ControlBrush;button.BorderBrush=SystemColors.WindowTextBrush;}
                else{
                    button.Background=Brush("#212121");button.BorderBrush=Brush("#5A5A5A");
                    icon.Foreground=Brush("#DADADA");caption.Foreground=Brush("#F2F2F2");
                }
                AutomationProperties.SetName(button,label);AutomationProperties.SetHelpText(button,hint);
                button.Click+=delegate{action();};
                row.Children.Add(button);
            };
            add("",SaveProfileLabel,"Save this profile to a .json file you choose",SaveProfile);
            add("",LoadProfileLabel,"Replace this profile with a .json file you choose (Ctrl+Z to go back)",LoadProfile);
            add("",EditProfileLabel,"Open "+Path.GetFileName(path)+" in your text editor. Studio reloads it when you save",EditProfile);
            AutomationProperties.SetName(row,"Profile actions");
            Side.Children.Add(row);
        }

        // Runs after a text field that still has focus (Profile name) has committed its value.
        void AfterPendingEdits(Action action)
        {
            CommitFocusedField();
            window.Dispatcher.BeginInvoke(DispatcherPriority.Background,action);
        }

        void SaveProfile()
        {
            AfterPendingEdits(delegate{
                var dialog=new SaveFileDialog{Filter="Desktop Studio profile (*.json)|*.json",Title="Save Profile",DefaultExt=".json",
                    FileName=ProfileFileName(Format.S(layout,"name")),AddExtension=true,OverwritePrompt=true,InitialDirectory=ProfileSaveFolder()};
                if(dialog.ShowDialog(window)!=true)return;
                try{Format.Write(dialog.FileName,Format.JsonText(layout));ProfileUsed(dialog.FileName);RebuildInspector();Note("Saved the profile as "+Path.GetFileName(dialog.FileName)+".");}
                catch(Exception e){NoteError("Could not save the profile. "+e.GetBaseException().Message);}
            });
        }

        // "My layout: v2" becomes "My layout_ v2.json"; an empty name falls back to desktop-layout.json.
        internal static string ProfileFileName(string name)
        {
            var invalid=Path.GetInvalidFileNameChars();
            string clean=new string((name??"").Select(c=>invalid.Contains(c)?'_':c).ToArray()).Trim().TrimEnd('.');
            return (clean.Length==0?"desktop-layout":clean)+".json";
        }

        void LoadProfile()
        {
            AfterPendingEdits(delegate{
                var dialog=new OpenFileDialog{Filter="Desktop Studio profile (*.json)|*.json",Title="Load Profile",CheckFileExists=true};
                if(dialog.ShowDialog(window)!=true)return;
                LoadProfileFrom(dialog.FileName);
            });
        }

        // Validates the file before anything changes; the replaced profile is one Undo step.
        internal bool LoadProfileFrom(string file)
        {
            Json next;
            try{next=Format.Parse(File.ReadAllText(file));}
            catch(Exception e){NoteError("Could not load "+Path.GetFileName(file)+". "+e.GetBaseException().Message);return false;}
            if(!ConfirmReplace("“"+Format.S(next,"name")+"” from "+Path.GetFileName(file),LoadProfileLabel))return false;
            ProfileUsed(file);
            Change(()=>{layout=next;selected="";},"Loaded "+Format.S(next,"name")+". Press Ctrl+Z to go back.");
            return true;
        }

        // Opens the live profile in the default .json editor (Notepad when none is set). The profile
        // watcher (Editor.Watch) and window activation (CheckDiskSync) reload it when it is saved, and
        // a file that does not validate is kept out with a note.
        void EditProfile()
        {
            AfterPendingEdits(delegate{
                if(!File.Exists(path) && !Save())return;
                string message="Opened "+Path.GetFileName(path)+" for editing. Studio reloads it when you save.";
                if(test){Note(message);return;}
                try{using(Process.Start(new ProcessStartInfo(path){UseShellExecute=true})){}Note(message);return;}
                catch(Win32Exception){}catch(InvalidOperationException){}
                try{using(Process.Start(new ProcessStartInfo(Path.Combine(Environment.SystemDirectory,"notepad.exe"),"\""+path+"\""){UseShellExecute=false})){}Note(message);}
                catch(Exception e){NoteError("Could not open "+path+". "+e.GetBaseException().Message);}
            });
        }

        // Asks before a whole profile is replaced. Self-tests and renders never block on a dialog.
        bool ConfirmReplace(string what,string title)
        {
            if(test)return true;
            return MessageBox.Show(window,"Replace “"+Format.S(layout,"name")+"” with "+what+"?\n\nThe desktop changes right away. You can go back with Undo or Ctrl+Z.",
                title,MessageBoxButton.YesNo,MessageBoxImage.Question,MessageBoxResult.No)==MessageBoxResult.Yes;
        }
    }
}
