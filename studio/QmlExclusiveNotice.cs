using System;
using System.Collections.Generic;
using System.IO;
using System.Linq;
using System.Windows;
using System.Windows.Automation;
using System.Windows.Controls;
using Json = System.Collections.Generic.Dictionary<string, object>;

namespace DesktopStudio
{
    // QML shells' exclusive mode (runtime\qml_exclusive.hpp, qmlhost\CONTRACT.md "Exclusive mode"): while a
    // shell is enabled and trusted the runtime applies an empty layout in place of layout.json. Studio says so
    // at the top of the Layout view, with buttons to turn the shell off or open QML Dotfiles mode, and the
    // QML Dotfiles settings carry the explanation and each shell's "hideWindowsTaskbar" switch.
    internal sealed partial class Editor
    {
        internal const string QmlExclusiveLine="While a QML shell is on, Desktop Studio's bars, dock, widgets, island and indicators are off.";
        internal const string QmlActiveNoticeText="A QML shell is active — Desktop Studio surfaces are paused";
        internal const string QmlHideTaskbarLabel="Hide Windows taskbar while this shell runs";

        // The shells the runtime runs (enabled and trusted). Tests see only their own temporary root.
        List<QmlShell> QmlActiveShells()
        {
            if(test && String.IsNullOrEmpty(QmlShells.RootOverride))return new List<QmlShell>();
            try{return QmlShells.List().Where(s=>s.Enabled && s.Acknowledged).ToList();}
            catch(Exception){return new List<QmlShell>();}
        }

        void QmlActiveNotice()
        {
            var active=QmlActiveShells();
            if(active.Count==0)return;
            var panel=new StackPanel();
            var text=new TextBlock{Text=QmlActiveNoticeText,TextWrapping=TextWrapping.Wrap,FontSize=12,Margin=new Thickness(0,0,0,4)};
            var names=new TextBlock{Text="Running: "+String.Join(", ",active.Select(s=>s.Name)),
                TextWrapping=TextWrapping.Wrap,FontSize=12};
            string label=active.Count==1?"Turn off "+active[0].Name:"Turn off QML shells";
            var actions=new WrapPanel{Margin=new Thickness(0,6,0,0)};
            var off=new Button{Content=label,HorizontalAlignment=HorizontalAlignment.Left,Margin=new Thickness(0,0,6,4),Padding=new Thickness(8,3,8,3)};
            AutomationProperties.SetName(off,label);
            AutomationProperties.SetHelpText(off,"Turns the QML shell off; Desktop Studio's bars, dock and widgets come back.");
            off.Click+=delegate{
                try{
                    QmlShells.SetActive(null);
                    Note((active.Count==1?"Turned off "+active[0].Name:"Turned off the QML shells")+". Desktop Studio's surfaces come back.");
                }catch(Exception e){NoteError("Could not turn the QML shell off. "+e.GetBaseException().Message);}
                RebuildInspector();
            };
            var openQml=new Button{Content="Open QML Dotfiles",HorizontalAlignment=HorizontalAlignment.Left,Margin=new Thickness(0,0,0,4),Padding=new Thickness(8,3,8,3)};
            AutomationProperties.SetName(openQml,"Open QML Dotfiles");
            AutomationProperties.SetHelpText(openQml,"Switches to QML Dotfiles mode to configure or change the active dotfile.");
            openQml.Click+=delegate{
                if(active.Count>0)qmlSelected=active[0].Id;
                ShowView("qml",true);
            };
            actions.Children.Add(off);
            actions.Children.Add(openQml);
            panel.Children.Add(text);panel.Children.Add(names);panel.Children.Add(actions);
            var box=new Border{Child=panel,Padding=new Thickness(10,8,10,8),Margin=new Thickness(0,0,0,10),BorderThickness=new Thickness(1),
                CornerRadius=new CornerRadius(8),Tag="qml-active"};
            if(!SystemParameters.HighContrast){
                box.Background=Brush("#2B2A22");box.BorderBrush=Brush("#7A6A2E");
                text.Foreground=Brush("#F2F2F2");names.Foreground=Brush("#BDBDBD");
            }
            AutomationProperties.SetName(box,QmlActiveNoticeText);
            AutomationProperties.SetLiveSetting(box,AutomationLiveSetting.Polite);
            Side.Children.Add(box);
        }

        // On the QML Dotfiles Appearance subsection.
        void QmlTaskbarCheck(QmlShell shell)
        {
            Check(QmlHideTaskbarLabel,Format.B(shell.Manifest,"hideWindowsTaskbar",true),v=>{
                try{QmlShells.SetHideWindowsTaskbar(shell,v);Note(v?"Windows' taskbar is hidden while "+shell.Name+" runs.":"Windows' taskbar stays while "+shell.Name+" runs.");}
                catch(Exception e){NoteError("Could not save "+shell.Name+". "+e.GetBaseException().Message);}
            });
            Explain("A screen reader keeps Windows' taskbar visible.");
        }

        // Called from TestQmlShells (QmlShellsTests.cs) on its own temporary root.
        internal void TestQmlExclusiveNotice(string root)
        {
            Action<string,string> make=(id,manifest)=>{
                Directory.CreateDirectory(Path.Combine(root,id));
                File.WriteAllText(Path.Combine(root,id,"shell.json"),manifest);
            };
            make("zz-live","{\"version\":1,\"id\":\"zz-live\",\"name\":\"Zz live\",\"enabled\":true,\"acknowledged\":true}");
            make("zz-off","{\"version\":1,\"id\":\"zz-off\",\"name\":\"Zz off\",\"enabled\":false,\"acknowledged\":true}");
            Func<IEnumerable<QmlShell>> others=()=>QmlShells.List().Where(s=>s.Enabled && s.Acknowledged && s.Id!="zz-live");
            var keep=others().ToList();
            foreach(var s in keep)QmlShells.SetEnabled(s,false);
            try{
                Func<Border> notice=()=>MergedElements(Side).OfType<Border>().FirstOrDefault(b=>b.Tag as string=="qml-active");
                ShowLayoutPage("general");
                var box=notice();
                QmlCheck(box!=null && MergedElements(box).OfType<TextBlock>().Any(t=>t.Text==QmlActiveNoticeText),"Layout view shows the active-shell notice");
                QmlCheck(Side.Children.IndexOf(box)<=1,"the notice sits at the top of the Layout view");
                var off=MergedElements(box).OfType<Button>().Single(b=>Equals(b.Content,"Turn off Zz live"));
                QmlCheck(MergedElements(box).OfType<Button>().Any(b=>Equals(b.Content,"Open QML Dotfiles")),"the notice offers a button to open QML Dotfiles mode");
                off.RaiseEvent(new RoutedEventArgs(System.Windows.Controls.Primitives.ButtonBase.ClickEvent));
                QmlCheck(!QmlShells.Find("zz-live").Enabled && notice()==null,"turning the shell off removes the notice");

                ShowLayoutPage("qml");qmlSelected="zz-off";qmlPage="appearance";RebuildInspector();
                var page=MergedElements(Side).ToList();
                QmlCheck(page.OfType<TextBlock>().Any(t=>t.Text==QmlExclusiveLine),"the QML Dotfiles view explains exclusive mode");
                var hide=page.OfType<CheckBox>().Single(c=>Equals(c.Content,QmlHideTaskbarLabel));
                QmlCheck(hide.IsChecked==true,"hideWindowsTaskbar defaults to on");
                hide.IsChecked=false;hide.RaiseEvent(new RoutedEventArgs(CheckBox.ClickEvent));
                var saved=QmlShells.Load(Path.Combine(root,"zz-off")).Manifest;
                QmlCheck(saved.ContainsKey("hideWindowsTaskbar") && !Format.B(saved,"hideWindowsTaskbar",true),"hideWindowsTaskbar is saved to shell.json");
            }finally{
                qmlPage="overview";
                foreach(var s in keep){var again=QmlShells.Find(s.Id);if(again!=null)QmlShells.SetEnabled(again,true);}
                foreach(var id in new[]{"zz-live","zz-off"})try{Directory.Delete(Path.Combine(root,id),true);}catch(Exception){}
            }
        }
    }
}
