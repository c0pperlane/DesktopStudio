using System;
using System.Collections.Generic;
using System.IO;
using System.Linq;
using System.Windows;
using System.Windows.Automation;
using System.Windows.Automation.Peers;
using System.Windows.Automation.Provider;
using System.Windows.Controls;
using System.Windows.Input;
using Json=System.Collections.Generic.Dictionary<string,object>;

namespace DesktopStudio
{
    internal static class AccessibilityTests
    {
        static void Check(bool ok,string message){if(!ok)throw new InvalidOperationException("Accessibility: "+message);}

        internal static void Run(string root)
        {
            // WCAG contrast arithmetic.
            Check(Math.Abs(Wcag.Ratio("#000000","#FFFFFF")-21)<.01,"black on white is 21:1");
            Check(Math.Abs(Wcag.Ratio("#777777","#FFFFFF")-4.48)<.02,"#777 on white is 4.48:1");
            Check(Math.Abs(Wcag.Ratio("#6E6E6E","#1C1C1C")-Wcag.Ratio("#1C1C1C","#6E6E6E"))<1e-9,"contrast is symmetric");
            Check(Math.Abs(Wcag.Ratio("#FF0000","#000000")-Format.Contrast("#FF0000","#000000"))<1e-9,"matches the palette checker");
            // A dark accent on the selected-tab fill becomes readable, a readable one is kept.
            foreach(string accent in new[]{"#202060","#000000","#3A0D0D","#7A7A7A","#CECECE","#FFD700"}){
                string fill=Palette.TintHex("#262626",accent,.17);
                string ink=Wcag.Readable(accent,Wcag.Text,fill);
                Check(Wcag.Ratio(ink,fill)>=Wcag.Text,"selected tab text for accent "+accent+" reaches 4.5:1 ("+ink+" on "+fill+")");
            }
            Check(Wcag.Readable("#CECECE",Wcag.Text,"#262626")=="#CECECE","a passing colour is left alone");
            Check(Wcag.Ratio(Wcag.Ink("#7A7A7A"),"#7A7A7A")>=4.5 && Wcag.Ratio(Wcag.Ink("#202060"),"#202060")>=4.5,"accent button ink");
            // Two backgrounds at once (bars and cards).
            string both=Wcag.Readable("#555555",Wcag.Text,"#111111","#2A2A2A");
            Check(Wcag.Ratio(both,"#111111")>=4.5 && Wcag.Ratio(both,"#2A2A2A")>=4.5,"readable on every background");
            Check(Wcag.Ratio("#6E6E6E","#1C1C1C")>=3,"input borders reach 3:1");
            Check(Wcag.Ratio("#7A7A7A","#1C1C1C")>=3,"scrollbar thumb reaches 3:1");
            Check(Wcag.Ratio("#DEDEDE","#5A5A5A")>=3,"dropdown highlight marker reaches 3:1");
            Check(Wcag.Ratio("#FF99A4","#111111")>=4.5,"error status text reaches 4.5:1");

            // Custom palettes: low-contrast text is reported with a fix that passes.
            var theme=Format.Skin(Format.SkinNames[0]);
            theme["text"]="#3A3A3A";theme["muted"]="#2E2E2E";
            var problems=new List<string>();
            var fixes=Editor.PaletteContrastFixes(theme,problems);
            Check(fixes.ContainsKey("text") && fixes.ContainsKey("muted") && problems.Count>0,"palette contrast problems found");
            foreach(var fix in fixes)foreach(string ground in new[]{"background","panel"})
                Check(Wcag.Ratio(fix.Value,Format.S(theme,ground))>=4.5,"palette fix for "+fix.Key+" passes on "+ground);
            Check(Editor.PaletteContrastFixes(Format.Skin(Format.SkinNames[0]),null).Count==0,"stock palettes need no fix");

            // Closed dropdowns: arrows open the list instead of committing a value.
            foreach(var key in new[]{Key.Up,Key.Down,Key.Home,Key.End,Key.PageUp,Key.PageDown})
                Check(ComboKeys.OpensInstead(key,ModifierKeys.None,false,false),"closed dropdown ignores "+key);
            Check(!ComboKeys.OpensInstead(Key.Down,ModifierKeys.None,true,false),"an open dropdown still navigates");
            Check(!ComboKeys.OpensInstead(Key.Down,ModifierKeys.Alt,false,false),"Alt+Down keeps its meaning");
            Check(!ComboKeys.OpensInstead(Key.Tab,ModifierKeys.None,false,false),"Tab still moves on");

            // Profile readers share delete access, so an atomic replace succeeds while the file is open.
            string file=Path.Combine(root,"shared.json"),other=Path.Combine(root,"next.json");
            File.WriteAllText(file,"one");File.WriteAllText(other,"two");
            using(var reader=new FileStream(file,FileMode.Open,FileAccess.Read,FileShare.ReadWrite|FileShare.Delete)){
                Check(Format.ReadShared(file)=="one","shared read");
                Format.Retry(()=>File.Replace(other,file,null));
            }
            Check(Format.ReadShared(file)=="two","replace while a shared reader is open");
            File.Delete(file);
            int attempts=0;
            Format.Retry(()=>{if(++attempts<3)throw new IOException("busy");});
            Check(attempts==3,"writes retry brief sharing failures");
            bool gaveUp=false;
            try{Format.Retry(()=>{throw new IOException("locked");});}catch(IOException){gaveUp=true;}
            Check(gaveUp,"a persistent failure is still reported");

            // Crash log: written, rotated, never throws.
            string saved=CrashLog.Path;
            try{
                string log=Path.Combine(root,"logs","studio.log");
                CrashLog.Path=log;
                CrashLog.Write("Self-test",new InvalidOperationException("example failure"));
                Check(File.ReadAllText(log).Contains("example failure"),"crash log records the exception");
                File.AppendAllText(log,new string('x',(int)CrashLog.Limit));
                CrashLog.Write("Self-test",new Exception("after rotation"));
                Check(File.Exists(log+".1") && new FileInfo(log).Length<CrashLog.Limit && File.ReadAllText(log).Contains("after rotation"),"crash log rotates");
                string blocker=Path.Combine(root,"blocker");File.WriteAllText(blocker,"");
                CrashLog.Path=Path.Combine(blocker,"x.log");
                CrashLog.Write("Self-test",null);
                File.Delete(blocker);
                foreach(string f in Directory.GetFiles(Path.Combine(root,"logs")))File.Delete(f);
                Directory.Delete(Path.Combine(root,"logs"));
            }finally{CrashLog.Path=saved;}

            // Text size: local sizes scale once and follow later changes.
            TextScale.Override(1.5);
            try{
                var window=new Window{FontSize=13};
                var panel=new StackPanel();window.Content=panel;
                var caption=new TextBlock{Text="Label",FontSize=12};panel.Children.Add(caption);
                var inherited=new TextBlock{Text="Inherited"};panel.Children.Add(inherited);
                TextScale.Install(window);
                Check(Math.Abs(window.FontSize-19.5)<.01,"window text scales");
                Check(Math.Abs(caption.FontSize-18)<.01,"explicit sizes scale");
                TextScale.ApplyTree(window);
                Check(Math.Abs(caption.FontSize-18)<.01,"scaling is applied once");
                Check(inherited.ReadLocalValue(TextBlock.FontSizeProperty)==DependencyProperty.UnsetValue,"inherited sizes stay inherited");
                TextScale.Override(1);TextScale.Update(window);
                Check(Math.Abs(caption.FontSize-12)<.01 && Math.Abs(window.FontSize-13)<.01,"returning to 100% restores sizes");
                window.Close();
            }finally{TextScale.Override(1);}
        }
    }

    internal sealed partial class Editor
    {
        internal void TestAccessibility()
        {
            string oldMode=mode,oldSelected=selected;
            try{
                // Focus memory: a rebuilt inspector resolves the control that had focus.
                mode="layout";selected="";Refresh();
                var check=MergedElements(Side).OfType<CheckBox>().First(c=>Equals(c.Content,"Reserve bar edges"));
                var snap=FocusMemory.Capture(Side,check);
                check.IsChecked=!(check.IsChecked==true);
                check.RaiseEvent(new RoutedEventArgs(CheckBox.ClickEvent));
                var again=FocusMemory.Resolve(Side,snap) as CheckBox;
                if(again==null || again==check || !Equals(again.Content,"Reserve bar edges"))throw new Exception("Focus must return to the rebuilt checkbox.");
                Undo();
                // Page tabs are radio buttons in one group; the chosen one is checked and keeps focus.
                var tab=MergedElements(Side).OfType<RadioButton>().First(b=>AutomationProperties.GetName(b)=="Layout page, Snap");
                snap=FocusMemory.Capture(Side,tab);
                tab.IsChecked=true;
                var chosenTab=FocusMemory.Resolve(Side,snap) as RadioButton;
                if(chosenTab==null || AutomationProperties.GetName(chosenTab)!="Layout page, Snap" || chosenTab.IsChecked!=true)
                    throw new Exception("Focus must stay on the chosen page tab, got "+(chosenTab==null?"nothing":AutomationProperties.GetName(chosenTab)));
                if(MergedElements(Side).OfType<RadioButton>().Count(b=>AutomationProperties.GetName(b).StartsWith("Layout page, ",StringComparison.Ordinal) && b.IsChecked==true)!=1)
                    throw new Exception("Exactly one page tab is selected.");
                layoutPage="general";Refresh();
                // A text field that commits keeps focus on the same field.
                var name=MergedElements(Side).OfType<TextBox>().First(t=>AutomationProperties.GetName(t)=="Profile name");
                snap=FocusMemory.Capture(Side,name);
                Refresh();
                var field=FocusMemory.Resolve(Side,snap) as TextBox;
                if(field==null || field==name || AutomationProperties.GetName(field)!="Profile name")throw new Exception("Focus must return to the rebuilt text field.");
                // The owner of a focused element inside a control is the control.
                if(FocusMemory.Owner(Side,field)!=field)throw new Exception("A focused control owns itself.");

                // Profile actions: Save, Load and Edit Profile follow the profile name in keyboard order.
                var stops=FocusMemory.Stops(Side).Select(c=>AutomationProperties.GetName(c)).ToList();
                int nameAt=stops.IndexOf("Profile name"),saveAt=stops.IndexOf(SaveProfileLabel),loadAt=stops.IndexOf(LoadProfileLabel),editAt=stops.IndexOf(EditProfileLabel);
                if(nameAt<0 || !(nameAt<saveAt && saveAt<loadAt && loadAt<editAt))throw new Exception("Profile actions must follow the profile name in tab order: "+String.Join(", ",stops.Take(12)));
                // Load Profile validates the file, replaces the profile as one Undo step and explains a bad file as an error.
                string before=Format.JsonText(layout);int edits=history.Count;
                string other=System.IO.Path.Combine(System.IO.Path.GetTempPath(),"studio-load-"+Guid.NewGuid().ToString("N")+".json");
                try{
                    var preset=Format.Preset(Format.Presets[1]);
                    System.IO.File.WriteAllText(other,Format.JsonText(preset));
                    if(!LoadProfileFrom(other) || Format.S(layout,"name")!=Format.Presets[1] || history.Count!=edits+1)throw new Exception("Load Profile must load the chosen file.");
                    Undo();
                    if(Format.JsonText(layout)!=before)throw new Exception("Undo must restore the layout after Load Profile.");
                    System.IO.File.WriteAllText(other,"{\"version\":1,\"widgets\":");
                    if(LoadProfileFrom(other) || !statusError || Format.JsonText(layout)!=before)throw new Exception("An invalid profile file must be refused with an error.");
                }finally{try{System.IO.File.Delete(other);}catch(System.IO.IOException){}}

                // Status: errors are marked and announced with an Error prefix.
                Note("Ready for the next edit.");
                var line=Get<TextBlock>("Status");
                if(statusError || AutomationProperties.GetName(line)!="Ready for the next edit.")throw new Exception("Plain status must not be an error.");
                Note("Could not save. Disk full.");
                if(!statusError || !AutomationProperties.GetName(line).StartsWith("Error: ",StringComparison.Ordinal))throw new Exception("Errors must be announced as errors.");
                if(AutomationProperties.GetLiveSetting(line)!=AutomationLiveSetting.Assertive)throw new Exception("Errors must interrupt.");
                Note("Updated.");

                // Placed chips and canvas items carry unambiguous names.
                var widgets=Format.Each(layout).Where(w=>DisplayOf(w)==MonitorIndex).ToArray();
                var chips=Get<WrapPanel>("Placed").Children.OfType<Button>().ToList();
                if(chips.Count!=widgets.Length || chips.Any(c=>!AutomationProperties.GetName(c).Contains(", ")))throw new Exception("Placed widgets need names with their place.");
                var canvas=Get<Canvas>("PreviewCanvas") as PreviewCanvas;
                if(canvas==null)throw new Exception("The preview canvas must expose its widgets to UI Automation.");
                Paint();
                var peer=(PreviewCanvasPeer)UIElementAutomationPeer.CreatePeerForElement(canvas);
                if(peer.GetAutomationControlType()!=AutomationControlType.List)throw new Exception("The canvas is a list.");
                var items=peer.GetChildren();
                if(items==null || items.Count==0 || items.Any(i=>i.GetAutomationControlType()!=AutomationControlType.ListItem || String.IsNullOrEmpty(i.GetName())))
                    throw new Exception("Every placed widget is a named list item.");
                var first=(ISelectionItemProvider)items[0].GetPattern(PatternInterface.SelectionItem);
                first.Select();
                if(selectedIds.Count!=1 || !first.IsSelected)throw new Exception("Selecting a canvas item through UI Automation selects the widget.");
                var selection=(ISelectionProvider)peer.GetPattern(PatternInterface.Selection);
                if(selection.GetSelection().Length!=1)throw new Exception("The canvas reports its selection.");
                first.RemoveFromSelection();
                if(selectedIds.Count!=0)throw new Exception("Removing a canvas item from the selection clears it.");
                // Reading order is stable and covers every drawn widget.
                if(ReadingOrder().Count!=items.Count)throw new Exception("Keyboard order must cover every drawn widget.");
            }finally{mode=oldMode;selected=oldSelected;layoutPage="general";Refresh();}
        }
    }
}
