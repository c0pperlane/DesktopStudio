using System;
using System.Collections.Generic;
using System.IO;
using System.Linq;
using System.Windows;
using System.Windows.Automation;
using System.Windows.Automation.Peers;
using System.Windows.Controls;
using System.Windows.Controls.Primitives;
using System.Windows.Input;
using Json=System.Collections.Generic.Dictionary<string,object>;

namespace DesktopStudio
{
    // Self-tests for the editor window: responsive columns, header, views, undo/redo, shortcuts,
    // cross-view search, first-run choice, window placement and profile recovery.
    internal sealed partial class Editor
    {
        static void Expect(bool ok,string message){if(!ok)throw new InvalidOperationException("Editor window: "+message);}

        static IEnumerable<DependencyObject> Tree(DependencyObject root)
        {
            yield return root;
            foreach(object child in LogicalTreeHelper.GetChildren(root)){
                var node=child as DependencyObject;
                if(node==null)continue;
                foreach(var nested in Tree(node))yield return nested;
            }
        }

        internal bool? ReserveEdgeChecked
        {
            get{
                var box=Tree(Side).OfType<CheckBox>().FirstOrDefault(b=>Equals(b.Content,"Reserve bar edges"));
                return box==null?null:box.IsChecked;
            }
        }

        internal void TestEditorWindow()
        {
            string saved=Format.JsonText(layout),oldMode=mode;var oldHistory=history.ToArray();var oldIds=selectedIds.ToList();
            bool oldFirst=firstRun;
            try{
                TestColumnPlans();
                TestPlacement();
                Expect(window.Topmost,"Studio main window must start always on top (Topmost == true)");
                // Real layout at the narrowest window: the wide panel still leaves the preview and its button.
                mode="layout";selected="";layoutPage="general";Refresh();
                foreach(bool wide in new[]{false,true}){
                    SetWideInspector(wide);
                    var root=Get<Grid>("Root");
                    LayOut(root,928,620);ApplyShellLayout();LayOut(root,928,620);
                    double used=((ColumnDefinition)window.FindName("LibraryColumn")).Width.Value+((ColumnDefinition)window.FindName("InspectorColumn")).Width.Value;
                    Expect(used+ColumnGaps+MinPreviewWidth<=root.ActualWidth+1,"columns overflow a 960 DIP window (wide "+wide+"): "+used+" of "+root.ActualWidth+" window "+window.ActualWidth);
                    var wideButton=Get<Button>("WideBtn");
                    var corner=wideButton.TranslatePoint(new Point(wideButton.ActualWidth,0),root);
                    Expect(corner.X<=root.ActualWidth+1,"the narrow-panel button left the window");
                }
                SetWideInspector(false);
                LayOut(Get<Grid>("Root"),1118,730);ApplyShellLayout();LayOut(Get<Grid>("Root"),1118,730);

                // View tabs are one radio group with names; the selected one is checked for assistive technology.
                foreach(int i in new[]{1,2,0}){
                    Expect(Shortcut(i==0?Key.D1:i==1?Key.D2:Key.D3,ModifierKeys.Control,null),"Ctrl+"+(i+1)+" was not handled");
                    Expect(mode==ViewNames[i],"Ctrl+"+(i+1)+" did not open "+ViewNames[i]);
                    for(int j=0;j<ViewTabs.Length;j++){
                        var tab=(RadioButton)window.FindName(ViewTabs[j]);
                        Expect(tab.IsChecked==(i==j),ViewTabs[j]+" checked state does not follow the view");
                        var peer=UIElementAutomationPeer.CreatePeerForElement(tab);
                        Expect(peer.GetPattern(PatternInterface.SelectionItem)!=null && peer.GetName().Length>0,ViewTabs[j]+" lacks selection state or a name");
                    }
                    Expect(Get<Border>("LibraryCard").Visibility==(i==0?Visibility.Visible:Visibility.Collapsed),"the widget library belongs to the Layout view only");
                }
                // Top-level mode switcher ("Windows Ricing" vs "QML Dotfiles") and Ctrl+4 shortcut.
                var widgetsModeTab=(RadioButton)window.FindName("WidgetsModeTab");
                var qmlModeTab=(RadioButton)window.FindName("QmlModeTab");
                Expect(widgetsModeTab!=null && qmlModeTab!=null && widgetsModeTab.IsChecked==true && qmlModeTab.IsChecked==false,"Windows Ricing mode starts active");
                Expect(Shortcut(Key.D4,ModifierKeys.Control,null) && mode=="qml" && qmlModeTab.IsChecked==true && widgetsModeTab.IsChecked==false,"Ctrl+4 switches to QML Dotfiles mode");
                Expect(Get<Border>("QmlSelectorCard").Visibility==Visibility.Visible && Get<Grid>("QmlCenter").Visibility==Visibility.Visible &&
                    Get<Grid>("Center").Visibility==Visibility.Collapsed && Get<Border>("ViewTabs").Visibility==Visibility.Collapsed,"QML Dotfiles mode shows its dedicated workspace and hides widget views");
                Expect(Shortcut(Key.D1,ModifierKeys.Control,null) && mode=="layout" && widgetsModeTab.IsChecked==true && qmlModeTab.IsChecked==false,"Ctrl+1 returns to Windows Widgets Layout");

                // Every button in the window's own chrome has an accessible name.
                var skip=new HashSet<DependencyObject>(new DependencyObject[]{Side,Get<StackPanel>("Library"),Get<WrapPanel>("Placed"),Get<StackPanel>("QmlSelectorList"),Get<StackPanel>("QmlOverviewHost")});
                Func<DependencyObject,IEnumerable<DependencyObject>> chrome=null;
                chrome=node=>{
                    var found=new List<DependencyObject>();
                    if(skip.Contains(node))return found;
                    found.Add(node);
                    foreach(object child in LogicalTreeHelper.GetChildren(node)){var d=child as DependencyObject;if(d!=null)found.AddRange(chrome(d));}
                    return found;
                };
                foreach(var button in chrome((DependencyObject)window.Content).OfType<ButtonBase>()){
                    var peer=UIElementAutomationPeer.CreatePeerForElement(button);
                    Expect(!String.IsNullOrWhiteSpace(peer.GetName()),"button "+button.Name+" has no accessible name");
                }
                SetRuntimeStateForTest(false);
                Expect(AutomationProperties.GetName(Get<Button>("ApplyBtn"))=="Start desktop" && Get<TextBlock>("RuntimeText").Text=="Desktop stopped","stopped runtime state");
                SetRuntimeStateForTest(true);
                Expect(AutomationProperties.GetName(Get<Button>("ApplyBtn"))=="Reload desktop" && Get<TextBlock>("RuntimeText").Text=="Desktop running","running runtime state");
                SetRuntimeStateForTest(false);

                // Undo and redo with labels; arrow-key nudges share one step.
                future.Clear();
                var clock=Format.Each(layout).FirstOrDefault(w=>!Format.IsBar(Format.S(w,"surface")));
                if(clock==null){AddAt("clock",null);clock=Choice;}
                string id=Format.S(clock,"id");int x=Format.N(clock,"x",0);
                int steps=history.Count;
                Change(()=>clock["x"]=x+1,"Nudged widget.","nudge:"+id);
                Change(()=>clock["x"]=x+2,"Nudged widget.","nudge:"+id);
                Change(()=>clock["x"]=x+3,"Nudged widget.","nudge:"+id);
                Expect(history.Count==steps+1,"three quick nudges must be one undo step, got "+(history.Count-steps));
                Change(()=>layout["name"]="Window test","Renamed profile.");
                Refresh();
                Expect((string)Get<Button>("UndoBtn").ToolTip=="Undo: Renamed profile (Ctrl+Z)","undo tooltip names the action: "+Get<Button>("UndoBtn").ToolTip);
                Expect(Shortcut(Key.Z,ModifierKeys.Control,null) && Format.S(layout,"name")!="Window test","Ctrl+Z");
                Expect(Get<Button>("RedoBtn").IsEnabled && (string)Get<Button>("RedoBtn").ToolTip=="Redo: Renamed profile (Ctrl+Y)","redo is offered with its label");
                Expect(Shortcut(Key.Y,ModifierKeys.Control,null) && Format.S(layout,"name")=="Window test","Ctrl+Y redoes");
                Undo();
                Expect(Shortcut(Key.Z,ModifierKeys.Control|ModifierKeys.Shift,null) && Format.S(layout,"name")=="Window test","Ctrl+Shift+Z redoes");
                Undo();Undo();
                clock=Format.Each(layout).First(w=>Format.S(w,"id")==id);
                Expect(Format.N(clock,"x",0)==x,"one undo restores the position before the nudges");
                Expect(!Shortcut(Key.Z,ModifierKeys.Control,new TextBox()),"Ctrl+Z inside a text field belongs to the field");

                // Delete and Ctrl+D act on the selection; the action bar shows them at the top of the inspector.
                Choose(id);
                Expect(Get<Border>("WidgetActions").Visibility==Visibility.Visible && Get<TextBlock>("WidgetActionsTitle").Text==Format.Label(Format.S(clock,"type")),"widget action bar");
                int count=Format.Each(layout).Count();
                Expect(Shortcut(Key.D,ModifierKeys.Control,null),"Ctrl+D");
                Expect(Format.Each(layout).Count()==count+1 && selectedIds.Count==1 && !selectedIds.Contains(id),"duplicate adds and selects a copy");
                var copy=Choice;
                Expect(Format.N(copy,"x",0)==Math.Min(32768,x+24) && Format.S(copy,"type")==Format.S(clock,"type"),"the copy is offset");
                Expect(!Shortcut(Key.Delete,ModifierKeys.None,new ComboBoxItem()),"Delete in a list must not remove widgets");
                Expect(Shortcut(Key.Delete,ModifierKeys.None,null) && Format.Each(layout).Count()==count,"Delete removes the selection");
                Undo();Undo();
                Expect(Format.Each(layout).Count()==count,"undo restores duplicate and delete");
                Choose("");
                Expect(Get<Border>("WidgetActions").Visibility==Visibility.Collapsed,"no action bar without a selection");

                // F1 sheet.
                Expect(Shortcut(Key.F1,ModifierKeys.None,null) && HelpVisible && Get<Grid>("ShortcutList").Children.Count>=ShortcutTable.Length*2,"F1 shows the shortcut sheet");
                Expect(Get<TextBlock>("VersionText").Text.Length>0,"the sheet names the version");
                Expect(Shortcut(Key.Escape,ModifierKeys.None,null) && !HelpVisible,"Esc closes the sheet");

                // Settings search reaches the other views.
                mode="layout";selected="";Refresh();
                Get<TextBox>("SettingsSearch").Text="blur";
                var link=Tree(Side).OfType<Button>().FirstOrDefault(b=>AutomationProperties.GetName(b)=="Show matches in Appearance");
                Expect(link!=null,"a search in Layout must offer Appearance's blur settings");
                link.RaiseEvent(new RoutedEventArgs(ButtonBase.ClickEvent));
                Expect(mode=="theme" && Get<TextBox>("SettingsSearch").Text=="blur","the link opens Appearance with the same search");
                Get<TextBox>("SettingsSearch").Text="";
                mode="layout";Refresh();

                // Profile actions replace the preset gallery: three named buttons with an icon and a tooltip.
                Expect(!Format.Presets.Any(p=>Tree(Side).OfType<Button>().Any(b=>(AutomationProperties.GetName(b)??"").Contains(p))),"no preset cards on the General page");
                foreach(string action in new[]{SaveProfileLabel,LoadProfileLabel,EditProfileLabel}){
                    var button=Tree(Side).OfType<Button>().SingleOrDefault(b=>AutomationProperties.GetName(b)==action);
                    Expect(button!=null && button.ToolTip is string && ((string)button.ToolTip).Length>0,action+" needs a name and a tooltip");
                    Expect(Tree(button).OfType<TextBlock>().Any(t=>Equals(t.FontFamily,StudioIcons.Font)),action+" needs an icon");
                }
                Expect(ProfileFileName("My layout: v2")=="My layout_ v2.json" && ProfileFileName("  ")=="desktop-layout.json","Save Profile file name follows the profile name");
                Expect(ReserveEdgeChecked==Format.B(layout,"reserveEdge",false),"Reserve bar edges follows the profile");

                // First run: the dock waits for a choice, which is stored in the profile.
                Change(()=>{layout=Format.Preset(Format.Presets[0]);selected="";},"test preset");
                firstRun=true;Refresh();
                Expect(Get<Border>("WelcomeBanner").Visibility==Visibility.Visible,"a new profile shows the taskbar choice");
                ChooseTaskbar(false);
                Expect(Format.S(layout,"taskbarChoice")=="windows" && !Format.B(layout,"hideWindowsTaskbar",true) &&
                    Get<Border>("WelcomeBanner").Visibility==Visibility.Collapsed,"keeping the Windows taskbar is stored");
                Format.Parse(Format.JsonText(layout));
                bool refused=false;var bad=Format.Parse(Format.JsonText(layout));bad["taskbarChoice"]="maybe";
                try{Format.Parse(Format.JsonText(bad));}catch(FormatException){refused=true;}
                Expect(refused,"an unknown taskbarChoice is refused");
                firstRun=true;Change(()=>layout.Remove("taskbarChoice"),"test");Refresh();
                ChooseTaskbar(true);
                Expect(Format.S(layout,"taskbarChoice")=="dock" && Format.B(layout,"hideWindowsTaskbar",false),"choosing the dock is stored");

                // Status messages settle back to the saved state.
                Note("Something happened.");
                SettleStatusForTest();
                Expect(StatusText=="All changes saved." && !StatusIsError,"status settles: "+StatusText);

                // The detail card: long strips keep their size, small widgets may grow up to twice.
                ShowDetail(new Border(),1200,36);
                Expect(Get<Viewbox>("DetailHost").Stretch==System.Windows.Media.Stretch.None,"long bar strips are not shrunk");
                ShowDetail(new Border(),108,36);
                var host=Get<Viewbox>("DetailHost");
                Expect(host.StretchDirection==StretchDirection.Both && host.MaxWidth==216 && host.MaxHeight==72,"small widgets grow up to twice");

                // --select <widgetId> ("Edit in Desktop Studio"), at start and forwarded to a running editor.
                Expect(Program.SelectArgument(new[]{"--profile","x.json","--select","clock-1a2b3c4d"})=="clock-1a2b3c4d","--select is read");
                Expect(Program.SelectArgument(new[]{"--select"})==null && Program.SelectArgument(new[]{"--select","a b"})==null &&
                    Program.SelectArgument(new[]{"--select",new string('a',129)})==null && Program.SelectArgument(new string[0])==null,"bad --select values are ignored");
                IntPtr packed=StudioTray.PackSelect("tasks-0011aabb");
                try{Expect(StudioTray.UnpackSelect(packed)=="tasks-0011aabb","the forwarded selection survives WM_COPYDATA packing");}
                finally{StudioTray.FreeSelect(packed);}
                packed=StudioTray.PackSelect("bad id!");
                try{Expect(StudioTray.UnpackSelect(packed)==null,"a forwarded ID is validated");}finally{StudioTray.FreeSelect(packed);}
                Expect(StudioTray.UnpackSelect(IntPtr.Zero)==null,"no data, no selection");
                var target=Format.Each(layout).First();
                mode="theme";selected="";Refresh();ShowHelp(true);
                Expect(SelectFromCommandLine(Format.S(target,"id")) && mode=="layout" && selected==Format.S(target,"id") && !HelpVisible &&
                    MonitorIndex==DisplayOf(target),"--select opens the widget's settings");
                Expect(!SelectFromCommandLine("missing-00000000") && StatusIsError && selected==Format.S(target,"id"),"an unknown widget is reported and the selection kept");
                Choose("");

                TestStylingPreviews();
                TestGpuModeSettings();
                TestDesktopSwitchAnimationSettings();
                TestMultiMonitorIsland();
                TestAllDisplaysWidgetAssignment();
                TestQmlMultiMonitorTemplate();
                TestModeSwitcher();

                // 150% Windows text: the side panels widen and still leave the preview its room at 1190.
                var scaled=PlanColumns(1158,778,true,false,false,16/9.0,1.5);
                Expect(scaled.Library>=250 && scaled.Inspector>=400 && scaled.Library+scaled.Inspector+ColumnGaps+MinPreviewWidth<=1158.5,
                    "150% text plan at 1190: "+scaled.Library+"/"+scaled.Inspector);
            }finally{
                layout=Format.Parse(saved);history.Clear();history.AddRange(oldHistory);historyNotes.Clear();future.Clear();
                selectedIds.Clear();selectedIds.UnionWith(oldIds);mode=oldMode;firstRun=oldFirst;ShowHelp(false);SetWideInspector(false);
                Save();Refresh();
            }
        }

        void TestGpuModeSettings()
        {
            Expect(GpuSettings.Mode(layout)==GpuSettings.Dgpu && GpuSettings.ModeIndex(layout)==1,"default GPU mode must be Use dGPU when available");
            bool badRefused=false;
            var invalid=Format.Parse(Format.JsonText(layout));
            invalid["gpuMode"]="auto-invalid";
            try{Format.Parse(Format.JsonText(invalid));}catch(FormatException){badRefused=true;}
            Expect(badRefused,"invalid gpuMode string must be rejected");

            // Performance view exposes Compute GPU ("iGPU Only" | "Use dGPU when available") and writes gpu-mode.json
            mode="performance";selected="";Refresh();
            var perfCombo=Tree(Side).OfType<ComboBox>().SingleOrDefault(c=>AutomationProperties.GetName(c)==GpuSettings.ControlName);
            Expect(perfCombo!=null && perfCombo.Items.Count==2 && Equals(perfCombo.Items[0],"iGPU Only") && Equals(perfCombo.Items[1],"Use dGPU when available"),
                "Performance view must expose Compute GPU options");
            perfCombo.SelectedIndex=0;
            Expect(GpuSettings.Mode(layout)==GpuSettings.Igpu && GpuSettings.ReadSidecarMode(path)==GpuSettings.Igpu,
                "Selecting iGPU Only must persist to layout.json and gpu-mode.json");

            // Appearance -> Theme reflects the same Compute GPU setting
            ShowAppearancePage("desktop");
            var themeCombo=Tree(Side).OfType<ComboBox>().SingleOrDefault(c=>AutomationProperties.GetName(c)==GpuSettings.ControlName && IsShownInTree(c));
            Expect(themeCombo!=null && themeCombo.SelectedIndex==0,"Appearance Theme must reflect iGPU Only");

            // QML Dotfiles -> General exposes the same Compute GPU setting and switches back to Use dGPU when available
            mode="qml";qmlPage="overview";Refresh();
            var qmlCombo=Tree(Side).OfType<ComboBox>().SingleOrDefault(c=>AutomationProperties.GetName(c)==GpuSettings.ControlName && IsShownInTree(c));
            Expect(qmlCombo!=null && qmlCombo.SelectedIndex==0,"QML Dotfiles General must expose Compute GPU");
            qmlCombo.SelectedIndex=1;
            Expect(GpuSettings.Mode(layout)==GpuSettings.Dgpu && GpuSettings.ReadSidecarMode(path)==GpuSettings.Dgpu,
                "Switching back to Use dGPU when available in QML Dotfiles must persist to layout.json and gpu-mode.json");

            // Undo & Redo round-trip gpuMode
            Undo();
            Expect(GpuSettings.Mode(layout)==GpuSettings.Igpu && GpuSettings.ReadSidecarMode(path)==GpuSettings.Igpu,"Undo must restore igpu mode");
            Undo();
            Expect(GpuSettings.Mode(layout)==GpuSettings.Dgpu && GpuSettings.ReadSidecarMode(path)==GpuSettings.Dgpu,"Second undo must restore dgpu mode");

            // Settings search finds Compute GPU from Layout view
            mode="layout";layoutPage="general";selected="";Refresh();
            Get<TextBox>("SettingsSearch").Text="dgpu";
            var perfLink=Tree(Side).OfType<Button>().FirstOrDefault(b=>AutomationProperties.GetName(b)=="Show matches in Performance");
            Expect(perfLink!=null,"Searching 'dgpu' in Layout must offer Performance matches");
            Get<TextBox>("SettingsSearch").Text="";
            Refresh();

            // SyncSidecar preserves forceIgpu: true in gpu-mode.json
            string sidecarPath=GpuSettings.SidecarPathFor(path);
            File.WriteAllText(sidecarPath,"{\"gpuMode\":\"dgpu\",\"forceIgpu\":true}\n");
            GpuSettings.SyncSidecar(path,layout,true);
            var sidecarObj=new System.Web.Script.Serialization.JavaScriptSerializer().DeserializeObject(Format.ReadShared(sidecarPath)) as Json;
            Expect(sidecarObj!=null && Format.B(sidecarObj,"forceIgpu",false) && Format.S(sidecarObj,GpuSettings.Key)==GpuSettings.Mode(layout) &&
                Format.S(sidecarObj,GpuSettings.FpsKey)==GpuSettings.QmlFpsCap(layout),
                "GpuSettings.SyncSidecar must preserve forceIgpu: true in gpu-mode.json");
            File.Delete(sidecarPath);
            GpuSettings.SyncSidecar(path,layout,true);

            // QML frame rate selector: default auto (omitted from layout), validation, cross-view sync, and Undo/Redo
            Expect(GpuSettings.QmlFpsCap(layout)==GpuSettings.FpsAuto && GpuSettings.QmlFpsCapIndex(layout)==0 && !layout.ContainsKey(GpuSettings.FpsKey),
                "default QML frame rate must be auto and omitted from layout");
            bool badFpsRefused=false;
            var invalidFps=Format.Parse(Format.JsonText(layout));
            invalidFps[GpuSettings.FpsKey]="999";
            try{Format.Parse(Format.JsonText(invalidFps));}catch(FormatException){badFpsRefused=true;}
            Expect(badFpsRefused,"invalid qmlFpsCap string must be rejected");

            mode="performance";selected="";Refresh();
            var perfFpsCombo=Tree(Side).OfType<ComboBox>().SingleOrDefault(c=>AutomationProperties.GetName(c)==GpuSettings.FpsControlName);
            Expect(perfFpsCombo!=null && perfFpsCombo.Items.Count==5 && Equals(perfFpsCombo.Items[0],"Auto (60 FPS on dGPU)") &&
                Equals(perfFpsCombo.Items[1],"60 FPS") && Equals(perfFpsCombo.Items[2],"30 FPS") &&
                Equals(perfFpsCombo.Items[3],"120 FPS") && Equals(perfFpsCombo.Items[4],"Display refresh"),
                "Performance view must expose QML frame rate options");
            perfFpsCombo.SelectedIndex=2;
            Expect(GpuSettings.QmlFpsCap(layout)=="30" && Format.S(layout,GpuSettings.FpsKey)=="30" && GpuSettings.ReadSidecarQmlFpsCap(path)=="30",
                "Selecting 30 FPS must persist to layout.json and gpu-mode.json");

            ShowAppearancePage("desktop");
            var themeFpsCombo=Tree(Side).OfType<ComboBox>().SingleOrDefault(c=>AutomationProperties.GetName(c)==GpuSettings.FpsControlName && IsShownInTree(c));
            Expect(themeFpsCombo!=null && themeFpsCombo.SelectedIndex==2,"Appearance Theme must reflect 30 FPS");

            mode="qml";qmlPage="overview";Refresh();
            var qmlFpsCombo=Tree(Side).OfType<ComboBox>().SingleOrDefault(c=>AutomationProperties.GetName(c)==GpuSettings.FpsControlName && IsShownInTree(c));
            Expect(qmlFpsCombo!=null && qmlFpsCombo.SelectedIndex==2,"QML Dotfiles Overview must expose QML frame rate");
            qmlFpsCombo.SelectedIndex=4;
            Expect(GpuSettings.QmlFpsCap(layout)=="0" && Format.S(layout,GpuSettings.FpsKey)=="0" && GpuSettings.ReadSidecarQmlFpsCap(path)=="0",
                "Selecting Display refresh in QML Dotfiles must persist '0' to layout.json and gpu-mode.json");

            Undo();
            Expect(GpuSettings.QmlFpsCap(layout)=="30" && GpuSettings.ReadSidecarQmlFpsCap(path)=="30","Undo must restore 30 FPS");
            Redo();
            Expect(GpuSettings.QmlFpsCap(layout)=="0" && GpuSettings.ReadSidecarQmlFpsCap(path)=="0","Redo must restore Display refresh");
            Undo();
            Undo();
            Expect(GpuSettings.QmlFpsCap(layout)==GpuSettings.FpsAuto && !layout.ContainsKey(GpuSettings.FpsKey) &&
                GpuSettings.ReadSidecarQmlFpsCap(path)==GpuSettings.FpsAuto,"Second undo must restore auto and omit qmlFpsCap from layout");
        }

        void TestDesktopSwitchAnimationSettings()
        {
            Expect(DesktopSwitchSettings.Enabled(layout),"default desktop switch animation must be enabled");
            bool badRefused=false;
            var invalid=Format.Parse(Format.JsonText(layout));
            invalid["desktopSwitchAnimation"]="invalid-string";
            try{Format.Parse(Format.JsonText(invalid));}catch(FormatException){badRefused=true;}
            Expect(badRefused,"non-boolean desktopSwitchAnimation must be rejected");

            // Windows Widgets -> Appearance -> Theme exposes Enable Desktop Switch Animation and syncs sidecar
            ShowAppearancePage("desktop");
            var themeCheck=Tree(Side).OfType<CheckBox>().SingleOrDefault(c=>Equals(c.Content,DesktopSwitchSettings.ControlName) && IsShownInTree(c));
            Expect(themeCheck!=null && themeCheck.IsChecked==true,"Appearance Theme must expose Enable Desktop Switch Animation checked by default");
            themeCheck.IsChecked=false;
            themeCheck.RaiseEvent(new RoutedEventArgs(CheckBox.ClickEvent));
            Expect(!DesktopSwitchSettings.Enabled(layout) && !DesktopSwitchSettings.ReadSidecarEnabled(path),
                "Unchecking Enable Desktop Switch Animation must persist false to layout.json and desktop-switch-animation.json");

            // QML Dotfiles -> General reflects the same setting and can re-enable it live
            mode="qml";qmlPage="overview";Refresh();
            var qmlCheck=Tree(Side).OfType<CheckBox>().SingleOrDefault(c=>Equals(c.Content,DesktopSwitchSettings.ControlName) && IsShownInTree(c));
            Expect(qmlCheck!=null && qmlCheck.IsChecked==false,"QML Dotfiles must reflect unchecked Enable Desktop Switch Animation");
            qmlCheck.IsChecked=true;
            qmlCheck.RaiseEvent(new RoutedEventArgs(CheckBox.ClickEvent));
            Expect(DesktopSwitchSettings.Enabled(layout) && DesktopSwitchSettings.ReadSidecarEnabled(path),
                "Re-enabling Enable Desktop Switch Animation in QML Dotfiles must sync layout.json and sidecar");

            // Undo & Redo round-trip desktopSwitchAnimation
            Undo();
            Expect(!DesktopSwitchSettings.Enabled(layout) && !DesktopSwitchSettings.ReadSidecarEnabled(path),"Undo must restore disabled desktop switch animation");
            Undo();
            Expect(DesktopSwitchSettings.Enabled(layout) && DesktopSwitchSettings.ReadSidecarEnabled(path),"Second undo must restore enabled desktop switch animation");

            // Settings search finds Enable Desktop Switch Animation from Layout view
            mode="layout";layoutPage="general";selected="";Refresh();
            Get<TextBox>("SettingsSearch").Text="desktop switch";
            var appLink=Tree(Side).OfType<Button>().FirstOrDefault(b=>AutomationProperties.GetName(b)=="Show matches in Appearance");
            Expect(appLink!=null,"Searching 'desktop switch' in Layout must offer Appearance matches");
            Get<TextBox>("SettingsSearch").Text="";
            Refresh();
        }

        // Appearance and Performance show what they style: the chosen shell panel, and each widget's
        // measured cost. The placed-widgets title never trims in a narrow card.
        void TestStylingPreviews()
        {
            var root=Get<Grid>("Root");
            mode="layout";selected="";Refresh();
            LayOut(root,1118,730);
            var card=Get<Border>("PlacedCard");var title=Get<TextBlock>("PlacedTitle");
            try{
                card.Width=150;LayOut(root,1118,730);FitPlacedHeader();LayOut(root,1118,730);
                var text=new System.Windows.Media.FormattedText(title.Text,System.Globalization.CultureInfo.CurrentUICulture,title.FlowDirection,
                    new System.Windows.Media.Typeface(title.FontFamily,title.FontStyle,title.FontWeight,title.FontStretch),title.FontSize,System.Windows.Media.Brushes.White,1);
                Expect(PlacedHeaderStacked && title.TextTrimming==TextTrimming.None && title.ActualWidth+.5>=text.Width,
                    "a narrow placed card moves count and sort below an untrimmed title ("+title.ActualWidth+" of "+text.Width+")");
            }finally{card.Width=Double.NaN;}
            LayOut(root,1118,730);FitPlacedHeader();
            Expect(!PlacedHeaderStacked,"a roomy placed card keeps its header on one row");

            // Appearance > Panels: the detail card pictures the chosen panel with Panels' own values.
            mode="theme";appearancePage="panels";selectedPanel=0;
            Change(()=>{var start=PanelPreferences.Get(layout,"start",true);start["host"]="studio";start["radius"]=30;start["panel"]="#123456";start["opacity"]=40;},"test panel");
            Refresh();
            Expect(Get<Border>("LibraryCard").Visibility==Visibility.Collapsed && Get<Border>("PlacedCard").Visibility==Visibility.Collapsed,
                "Appearance has no widget library or placed list");
            var scene=Get<Viewbox>("DetailHost").Child as FrameworkElement;
            Expect(scene!=null && Equals(scene.Tag,PanelPreviewTag),"Appearance > Panels previews the panel, not a widget");
            var frame=Tree(scene).OfType<Border>().FirstOrDefault(b=>Equals(b.Tag,PanelFrameTag));
            var look=PanelLook.For(layout,"start",SurfaceMaterial.WindowsBlurEnabled());
            Expect(frame!=null && look.Radius==30 && frame.CornerRadius.TopLeft==30,"the panel preview uses the panel's corner radius");
            var fill=frame.Background as System.Windows.Media.SolidColorBrush;
            Expect(fill!=null && Math.Abs(fill.Opacity-look.Opacity/100.0)<.001 &&
                (SystemParameters.HighContrast || fill.Color==System.Windows.Media.Color.FromRgb(0x12,0x34,0x56)),"the panel preview uses the panel's colour and opacity");
            Expect(SystemParameters.HighContrast || PanelLook.For(layout,"start",true).Opacity==40 && PanelLook.For(layout,"start",false).Opacity==100,
                "panel opacity follows Windows' transparency effects as Panels does");
            Expect(Get<TextBlock>("DetailTitle").Text.StartsWith("Start menu",StringComparison.Ordinal),"the detail title names the panel");
            Expect(PanelDetailHeight(900,175)>175 && PanelDetailHeight(500,175)>=175,"the panels page gives the preview more height");
            appearancePage="bars";Refresh();
            scene=Get<Viewbox>("DetailHost").Child as FrameworkElement;
            Expect(scene==null || !Equals(scene.Tag,PanelPreviewTag),"other Appearance pages preview widgets again");
            appearancePage="panels";selectedPanel=1;Refresh();
            Expect(Get<TextBlock>("DetailTitle").Text.Contains("Windows"),"a panel left to Windows says so instead of a mock");
            selectedPanel=0;appearancePage="bars";Undo();

            // Performance: each preview widget carries its measured redraws and samples.
            var target=Format.Each(layout).First(w=>DisplayOf(w)==MonitorIndex && Format.B(w,"enabled",true));
            string id=Format.S(target,"id");
            mode="performance";selected="";
            performance=new Json{{"running",true},{"widgets",new object[]{new Json{{"id",id},{"type",Format.S(target,"type")},{"visible",true},{"redraws",12},{"samples",3},{"intervalMs",1000}}}}};
            try{
                Refresh();
                var badge=Get<Canvas>("PreviewCanvas").Children.OfType<Border>().FirstOrDefault(b=>Equals(b.Tag,CostBadgeTag+id));
                Expect(badge!=null && ((TextBlock)badge.Child).Text.StartsWith("12 ",StringComparison.Ordinal) &&
                    AutomationProperties.GetName(badge).Contains("12 redraws · 3 samples"),"Performance labels the widget with its cost");
                mode="layout";Refresh();
                Expect(!Get<Canvas>("PreviewCanvas").Children.OfType<Border>().Any(b=>(b.Tag as string??"").StartsWith(CostBadgeTag,StringComparison.Ordinal)),
                    "cost labels belong to the Performance view");
            }finally{performance=null;}
        }

        // The root grid on its own: other tests may have measured the hidden window at other sizes.
        static void LayOut(FrameworkElement root,double width,double height)
        {
            root.Measure(new Size(width,height));root.Arrange(new Rect(0,0,width,height));root.UpdateLayout();
        }

        static void TestColumnPlans()
        {
            double aspect=16/9.0;
            var sizes=new[]{new Size(968,700),new Size(1408,868),new Size(1888,1040),new Size(2528,1400)};
            ColumnPlan previous=new ColumnPlan();
            foreach(var size in sizes){
                foreach(bool wide in new[]{false,true}){
                    foreach(bool styling in new[]{false,true}){
                        var plan=PlanColumns(size.Width,size.Height,!styling,wide,styling,aspect);
                        Expect(plan.Library+plan.Inspector+ColumnGaps+MinPreviewWidth<=size.Width+.5,"plan overflows at "+size.Width);
                        Expect(styling?plan.Library==0:plan.Library>=170 && plan.Library<=320,"library width "+plan.Library+" at "+size.Width);
                        Expect(plan.Inspector>=280 && plan.Inspector<=640,"inspector width "+plan.Inspector+" at "+size.Width);
                        Expect(plan.Detail>=120 && plan.Detail<=260,"detail row "+plan.Detail);
                    }
                }
                var normal=PlanColumns(size.Width,size.Height,true,false,false,aspect);
                Expect(normal.Inspector>=previous.Inspector && normal.Library>=previous.Library,"columns must grow with the window");
                previous=normal;
            }
            var large=PlanColumns(2528,1400,true,false,false,aspect);
            Expect(large.Inspector>=440 && large.Library>=280,"a 2560 DIP window gives the side panels room");
            // A short, very wide window: the preview is capped by the display's shape and the panel takes the rest.
            var ultra=PlanColumns(3400,900,true,false,false,aspect);
            Expect(ultra.Inspector==480 && ultra.Library>300,"ultra-wide windows widen the side panels");
        }

        static void TestPlacement()
        {
            var big=new Rect(0,0,2560,1400);
            var first=EditorPlacement.DefaultBounds(big);
            Expect(first.Width>1600 && first.Height>1000 && big.Contains(first),"default size uses a large monitor");
            var small=new Rect(0,0,1280,680);
            var cramped=EditorPlacement.DefaultBounds(small);
            Expect(small.Contains(cramped),"default size fits a small work area");
            var works=new List<Rect>{new Rect(0,0,1920,1040),new Rect(1920,0,1920,1040)};
            var lost=EditorPlacement.Fit(new Rect(5000,4000,1200,800),works,new Size(960,540));
            Expect(works[0].Contains(lost),"a window from an unplugged display returns to the primary one");
            var right=EditorPlacement.Fit(new Rect(3500,100,1200,800),works,new Size(960,540));
            Expect(works[1].Contains(right) && right.Width==1200,"a window on the second display stays there, moved inside");
            var huge=EditorPlacement.Fit(new Rect(10,10,4000,3000),works,new Size(960,540));
            Expect(huge.Width<=1920 && huge.Height<=1040,"a saved size larger than the display shrinks");

            // Negative-coordinate & mixed-DPI physical-pixel placement.
            var mixed=new List<Rect>{new Rect(0,0,3840,2080),new Rect(-1920,-120,1920,1040)};
            var negIn=EditorPlacement.Fit(new Rect(-1800,-80,1200,800),mixed,new Size(960,540));
            Expect(mixed[1].Contains(negIn) && negIn.Left==-1800 && negIn.Top==-80 && negIn.Width==1200,
                "negative-coordinate monitor preserves window position");
            var negClamp=EditorPlacement.Fit(new Rect(-2600,-400,1200,800),mixed,new Size(960,540));
            Expect(mixed[1].Contains(negClamp) && negClamp.Left==-1920 && negClamp.Top==-120,
                "partially off-screen negative-coordinate window clamps to target monitor work area");
            var smallMin=EditorPlacement.TargetMinimumDip(new Rect(0,0,1024,600),1.25,1.25);
            Expect(Math.Abs(smallMin.Width-819.2)<0.01 && Math.Abs(smallMin.Height-480)<0.01,
                "minimum DIP size clamps against target monitor rather than primary");
            var largeMin=EditorPlacement.TargetMinimumDip(new Rect(0,0,3840,2080),2.0,2.0);
            Expect(largeMin.Width==960 && largeMin.Height==540,"4K 200% target monitor keeps 960x540 DIP minimum");

            bool max,wide;Rect targetWork;double sx,sy;
            var pxSaved=new Json{{"left",-1700},{"top",-60},{"width",1280},{"height",820},{"units","px"},{"maximized",false},{"wideInspector",true}};
            var pxBounds=EditorPlacement.ResolveSavedBounds(pxSaved,mixed,2.0,2.0,out max,out wide,out targetWork,out sx,out sy);
            Expect(pxBounds==new Rect(-1700,-60,1280,820) && targetWork==mixed[1] && wide && !max,
                "physical-pixel placement round-trips across mixed-DPI negative coordinates without primary-DPI distortion");

            var dipLegacy=new Json{{"left",100},{"top",80},{"width",1200},{"height",700},{"maximized",false},{"wideInspector",false}};
            var legacyBounds=EditorPlacement.ResolveSavedBounds(dipLegacy,mixed,1.5,1.5,out max,out wide,out targetWork,out sx,out sy);
            Expect(legacyBounds==new Rect(150,120,1800,1050) && targetWork==mixed[0],
                "legacy DIP-based placement converts using primary scale for backward compatibility");

            var liveWorks=EditorPlacement.WorkAreas();
            Expect(liveWorks.Count>=1,"WorkAreas must report at least one physical work area");
            var primaryScreen=System.Windows.Forms.Screen.PrimaryScreen;
            if(primaryScreen!=null){
                var pw=primaryScreen.WorkingArea;
                Expect(liveWorks[0]==new Rect(pw.Left,pw.Top,pw.Width,pw.Height),"WorkAreas must report physical pixels");
            }
        }

        void TestMultiMonitorIsland()
        {
            var probe=Format.Preset(Format.Presets[0]);
            probe.Remove("dynamicIsland");
            Expect(IslandPreferences.Monitor(probe)=="primary","default island monitor must be primary");
            IslandPreferences.SetMonitor(probe,"primary");
            Expect(!probe.ContainsKey("dynamicIsland"),"setting primary default must not materialize dynamicIsland");

            IslandPreferences.SetMonitor(probe,"all");
            var parsed=Format.Parse(Format.JsonText(probe));
            Expect(IslandPreferences.Monitor(parsed)=="all","island monitor 'all' must survive round-trip");

            IslandPreferences.SetMonitor(parsed,@"\\.\DISPLAY2");
            parsed=Format.Parse(Format.JsonText(parsed));
            Expect(IslandPreferences.Monitor(parsed)==@"\\.\DISPLAY2","island monitor device name must survive round-trip");

            IslandPreferences.SetMonitor(parsed,"1");
            parsed=Format.Parse(Format.JsonText(parsed));
            Expect(IslandPreferences.Monitor(parsed)=="1","island monitor index string must survive round-trip");

            IslandPreferences.SetMonitor(parsed,"primary");
            Expect(!((Json)parsed["dynamicIsland"]).ContainsKey("monitor"),"setting primary must omit dynamicIsland.monitor");

            foreach(var bad in new object[]{123,true,"","bad-monitor"}){
                var invalid=Format.Parse(Format.JsonText(probe));
                invalid["dynamicIsland"]=new Json{{"enabled",true},{"monitor",bad}};
                bool refused=false;
                try{Format.Parse(Format.JsonText(invalid));}catch(FormatException){refused=true;}
                Expect(refused,"invalid dynamicIsland.monitor must be rejected: "+bad);
            }

            // Island inspector Display selector round-trip & Undo.
            string oldAppearancePage=appearancePage;
            try{
                IslandPreferences.Set(layout,"enabled",true);
                ShowAppearancePage("extras");
                var combo=Tree(Side).OfType<ComboBox>().SingleOrDefault(c=>AutomationProperties.GetName(c)=="Display" && IsShownInTree(c));
                Expect(combo!=null && combo.Items.Count>=2 && Equals(combo.Items[0],"Primary display") && Equals(combo.Items[1],"All displays"),
                    "Island inspector must expose Display selector");
                combo.SelectedIndex=1;
                Expect(IslandPreferences.Monitor(layout)=="all","selecting All displays in Island inspector must persist 'all'");
                Undo();
                Expect(IslandPreferences.Monitor(layout)=="primary","Undo must restore Island display");
            }finally{appearancePage=oldAppearancePage;}
        }

        void TestAllDisplaysWidgetAssignment()
        {
            var w=Format.Widget("clock","desktop","left",240,120);
            var w2=Format.Widget("date","desktop","left",200,80);
            Format.Widgets(layout).Add(w);Format.Widgets(layout).Add(w2);
            string id=Format.S(w,"id"),id2=Format.S(w2,"id");
            Choose(id);
            var combo=Tree(Side).OfType<ComboBox>().SingleOrDefault(c=>AutomationProperties.GetName(c)=="Display");
            Expect(combo!=null && combo.Items.Count>=2 && Equals(combo.Items[combo.Items.Count-1],"All displays"),
                "Widget Display dropdown must include All displays");
            combo.SelectedIndex=combo.Items.Count-1;
            var current=Format.Each(layout).First(x=>Format.S(x,"id")==id);
            Expect(Format.S(current,"monitor")=="all" && !current.ContainsKey("monitorDevice") && DisplayChoiceOf(current)==displaySizes.Count,
                "Selecting All displays on a widget must assign monitor='all' and clear monitorDevice");
            Undo();
            current=Format.Each(layout).First(x=>Format.S(x,"id")==id);
            Expect(Format.N(current,"monitor",-1)==0,"Undo must restore single-display widget assignment");

            // Merged inspector All displays assignment.
            SetSelectedIds(new[]{id,id2});
            var mergedCombo=Tree(Side).OfType<ComboBox>().SingleOrDefault(c=>AutomationProperties.GetName(c)=="Display");
            Expect(mergedCombo!=null && Equals(mergedCombo.Items[mergedCombo.Items.Count-1],"All displays"),
                "Merged inspector Display dropdown must include All displays");
            mergedCombo.SelectedIndex=mergedCombo.Items.Count-1;
            foreach(string wid in new[]{id,id2}){
                var item=Format.Each(layout).First(x=>Format.S(x,"id")==wid);
                Expect(Format.S(item,"monitor")=="all" && !item.ContainsKey("monitorDevice"),
                    "Merged All displays assignment must apply to all selected widgets");
            }
            Undo();

            // Moving a selected widget to another display switches preview MonitorIndex and preserves selection.
            var remote=Format.Widget("cpu","desktop","left",200,90);
            remote["monitor"]=Math.Max(1,displaySizes.Count);
            Format.Widgets(layout).Add(remote);
            Refresh();
            Choose(id);
            var dispCombo=Tree(Side).OfType<ComboBox>().Single(c=>AutomationProperties.GetName(c)=="Display");
            if(dispCombo.Items.Count>=3){
                dispCombo.SelectedIndex=1;
                Expect(MonitorIndex==1 && selectedIds.Contains(id) && Choice!=null,
                    "Moving a widget to another display must switch preview MonitorIndex and preserve selection");
            }
            Get<ComboBox>("Displays").SelectedIndex=0;
            Choose("");
        }

        void TestQmlMultiMonitorTemplate()
        {
            foreach(string qml in new[]{QmlShells.TemplateQml,QmlShells.WorkspaceBarTemplateQml,QmlShells.DesktopCardTemplateQml,QmlShells.TemplateCode("desktop-card")}){
                Expect(qml.Contains("Variants") && qml.Contains("Quickshell.screens") && qml.Contains("screen: modelData"),
                    "QML starter templates must use Variants with Quickshell.screens");
            }
            string keepRoot=QmlShells.RootOverride;
            string tempRoot=Path.Combine(Path.GetTempPath(),"ds-qml-card-"+Guid.NewGuid().ToString("N"));
            try{
                QmlShells.RootOverride=tempRoot;
                mode="qml";selected="";Refresh();
                var overview=Get<StackPanel>("QmlOverviewHost");
                Expect(Tree(overview).OfType<TextBlock>().Any(t=>t.Text=="Connected Displays"),
                    "QML Dotfiles workspace must display Connected Displays card");
            }finally{
                QmlShells.RootOverride=keepRoot;
                try{if(Directory.Exists(tempRoot))Directory.Delete(tempRoot,true);}catch(Exception){}
            }
        }

        void TestModeSwitcher()
        {
            Expect(ShouldOpenSwitcherOnLaunch(false,false,false,false),"first manual launch must open mode switcher");
            Expect(!ShouldOpenSwitcherOnLaunch(false,true,false,false),"auto-start must skip mode switcher");
            Expect(!ShouldOpenSwitcherOnLaunch(false,false,true,false),"--select launch must skip mode switcher");
            Expect(!ShouldOpenSwitcherOnLaunch(false,false,false,true),"subsequent manual launches must restore saved mode instead of switcher");

            string stateFile=Path.Combine(Path.GetDirectoryName(path),"test-ui-state.json");
            try{
                File.WriteAllText(stateFile,"{\"left\":120,\"top\":90,\"width\":1280,\"height\":800,\"units\":\"px\",\"maximized\":false,\"wideInspector\":true}");
                EditorPlacement.SaveState(stateFile,new EditorPlacement.StudioUiState{
                    ModeChosen=true,LastMode="qml",LastWidgetView="theme",LastQmlSelected="caelestia"
                });
                var restored=EditorPlacement.ReadState(stateFile);
                Expect(restored.ModeChosen && restored.LastMode=="qml" && restored.LastWidgetView=="theme" && restored.LastQmlSelected=="caelestia",
                    "StudioUiState must round-trip through studio-window.json");
                bool max,wide;Rect work;double sx,sy;
                var savedJson=new System.Web.Script.Serialization.JavaScriptSerializer().DeserializeObject(File.ReadAllText(stateFile)) as Json;
                var bounds=EditorPlacement.ResolveSavedBounds(savedJson,EditorPlacement.WorkAreas(),1,1,out max,out wide,out work,out sx,out sy);
                Expect(wide && !max && bounds.Width>0,"SaveState must preserve existing window placement keys");
            }finally{
                try{if(File.Exists(stateFile))File.Delete(stateFile);}catch(Exception){}
            }

            string oldMode=mode;bool oldChosen=modeChosen,oldOpen=modeSwitcherOpen;
            try{
                mode="layout";modeChosen=false;modeSwitcherOpen=false;Refresh();
                ShowModeSwitcher(true);
                var overlay=window.FindName("ModeSwitcherOverlay") as Grid;
                var swWidgets=window.FindName("SwitcherWidgetsBtn") as Button;
                var swQml=window.FindName("SwitcherQmlBtn") as Button;
                var swBtn=window.FindName("ModeSwitcherBtn") as Button;
                Expect(overlay!=null && overlay.Visibility==Visibility.Visible && Get<Grid>("Body").Visibility==Visibility.Collapsed,
                    "ShowModeSwitcher(true) must display full-window switcher and hide workspace body");

                swQml.RaiseEvent(new RoutedEventArgs(ButtonBase.ClickEvent));
                Expect(!modeSwitcherOpen && modeChosen && mode=="qml" && overlay.Visibility==Visibility.Collapsed &&
                    Get<Grid>("Body").Visibility==Visibility.Visible && Get<Button>("ApplyBtn").Visibility==Visibility.Visible,
                    "Selecting QML Dotfiles from switcher must enter QML mode and keep ApplyBtn visible");

                swBtn.RaiseEvent(new RoutedEventArgs(ButtonBase.ClickEvent));
                Expect(modeSwitcherOpen && overlay.Visibility==Visibility.Visible,"Clicking top-left brand button must reopen mode switcher");
                Expect(Shortcut(Key.Escape,ModifierKeys.None,null) && !modeSwitcherOpen && mode=="qml",
                    "Esc in reopened switcher must return to previous mode");

                ShowModeSwitcher(true);
                swWidgets.RaiseEvent(new RoutedEventArgs(ButtonBase.ClickEvent));
                Expect(!modeSwitcherOpen && modeChosen && mode=="layout" && overlay.Visibility==Visibility.Collapsed,
                    "Selecting Windows Ricing from switcher must enter Windows Ricing layout mode");
            }finally{
                modeSwitcherOpen=oldOpen;modeChosen=oldChosen;mode=oldMode;Refresh();
            }
        }
    }

    internal static class EditorWindowTests
    {
        // Live finding: Studio showed "Reserve bar edges" unchecked while layout.json had it on. When the
        // profile could not be read at start (held by another process), Studio opened the older
        // .lastgood copy and never looked at the real file again.
        internal static void RecoveredProfileResyncs(string root)
        {
            string file=Path.Combine(root,"recover-layout.json");
            var stale=Format.Preset(Format.Presets[1]);
            Format.Write(file+".lastgood",Format.JsonText(stale));
            var live=Format.Preset(Format.Presets[1]);live["reserveEdge"]=true;
            File.WriteAllText(file,Format.JsonText(live));
            // The runtime or another writer may hold the file open for writing: reading must still work.
            using(new FileStream(file,FileMode.Open,FileAccess.ReadWrite,FileShare.ReadWrite))
                if(!Format.B(Format.Parse(Editor.ReadProfileText(file)),"reserveEdge",false))
                    throw new InvalidOperationException("Studio could not read a profile another process has open.");
            Editor editor;
            using(new FileStream(file,FileMode.Open,FileAccess.ReadWrite,FileShare.None))
                editor=new Editor(Program.LoadWindow(),file,true);
            if(!editor.Recovering)throw new InvalidOperationException("A locked profile must open the recovery copy.");
            editor.ResyncFromDisk();
            if(editor.Recovering || editor.ReserveEdgeChecked!=true)
                throw new InvalidOperationException("Reserve bar edges must follow layout.json once it can be read again.");
            foreach(string f in new[]{file,file+".lastgood"})if(File.Exists(f))File.Delete(f);
        }
    }
}
