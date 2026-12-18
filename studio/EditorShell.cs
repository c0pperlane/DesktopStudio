using System;
using System.Collections.Generic;
using System.ComponentModel;
using System.Diagnostics;
using System.IO;
using System.Linq;
using System.Windows;
using System.Windows.Automation;
using System.Windows.Controls;
using System.Windows.Controls.Primitives;
using System.Windows.Input;
using System.Windows.Interop;
using System.Windows.Media;
using System.Windows.Threading;
using System.Web.Script.Serialization;
using Json=System.Collections.Generic.Dictionary<string,object>;

namespace DesktopStudio
{
    // The editor window around the preview: one header row (views, runtime status, undo/redo, help,
    // caption buttons), columns that follow the window size, keyboard shortcuts, the F1 sheet, the
    // first-run taskbar choice and a status line that settles back to the saved state.
    internal sealed partial class Editor
    {
        static readonly string[] ViewNames={"layout","theme","performance"};
        static readonly string[] ViewTabs={"LayoutTab","ThemeTab","PerfTab"};
        bool firstRun,recovering,restoredWide,modeChosen,modeSwitcherOpen;
        string headerAccent="#CECECE",lastWidgetMode="layout";

        internal static bool ShouldOpenSwitcherOnLaunch(bool testMode,bool autoStart,bool hasSelectArg,bool savedModeChosen)
        {
            return !testMode && !autoStart && !hasSelectArg && !savedModeChosen;
        }

        EditorPlacement.StudioUiState BuildUiState()
        {
            return new EditorPlacement.StudioUiState{
                ModeChosen=modeChosen,
                LastMode=mode=="qml"?"qml":"widgets",
                LastWidgetView=lastWidgetMode,
                LastQmlSelected=qmlSelected??""
            };
        }

        void SaveUiState()
        {
            if(test)return;
            EditorPlacement.SaveState(EditorPlacement.FileFor(path),BuildUiState());
        }

        internal void ShowModeSwitcher(bool show)
        {
            if(modeSwitcherOpen==show)return;
            modeSwitcherOpen=show;
            PaintHeader(headerAccent);
            if(show){
                var target=window.FindName(mode=="qml"?"SwitcherQmlBtn":"SwitcherWidgetsBtn") as Button;
                if(target!=null)target.Focus();
            }
        }

        internal void ChooseAppMode(string target)
        {
            modeSwitcherOpen=false;
            modeChosen=true;
            if(target=="qml"){
                if(mode!="qml")mode="qml";
            }else{
                if(mode=="qml")mode=lastWidgetMode;
            }
            SaveUiState();
            Refresh();
            if(target!="qml")StartReplacementDock();
        }

        void HookShell()
        {
            if(!test){
                var ui=EditorPlacement.ReadState(EditorPlacement.FileFor(path));
                modeChosen=ui.ModeChosen;
                if(!String.IsNullOrEmpty(ui.LastWidgetView) && ViewNames.Contains(ui.LastWidgetView))lastWidgetMode=ui.LastWidgetView;
                if(!String.IsNullOrEmpty(ui.LastQmlSelected))qmlSelected=ui.LastQmlSelected;
                if(modeChosen)mode=ui.LastMode=="qml"?"qml":lastWidgetMode;
                modeSwitcherOpen=ShouldOpenSwitcherOnLaunch(test,autoStartLaunch,launchedWithSelect,modeChosen);
            }
            var modeSwitcherBtn=window.FindName("ModeSwitcherBtn") as Button;
            if(modeSwitcherBtn!=null)modeSwitcherBtn.Click+=delegate{ShowModeSwitcher(!modeSwitcherOpen);};
            var swWidgets=window.FindName("SwitcherWidgetsBtn") as Button;
            if(swWidgets!=null)swWidgets.Click+=delegate{ChooseAppMode("widgets");};
            var swQml=window.FindName("SwitcherQmlBtn") as Button;
            if(swQml!=null)swQml.Click+=delegate{ChooseAppMode("qml");};
            var widgetsMode=window.FindName("WidgetsModeTab") as RadioButton;
            var qmlMode=window.FindName("QmlModeTab") as RadioButton;
            if(widgetsMode!=null){
                widgetsMode.Click+=delegate{if(mode=="qml")ShowView(lastWidgetMode,true);};
                widgetsMode.Checked+=delegate{
                    if(building || mode!="qml")return;
                    window.Dispatcher.BeginInvoke((Action)delegate{if(mode=="qml")ShowView(lastWidgetMode,false);},DispatcherPriority.Input);
                };
            }
            if(qmlMode!=null){
                qmlMode.Click+=delegate{ShowView("qml",true);};
                qmlMode.Checked+=delegate{
                    if(building || mode=="qml")return;
                    window.Dispatcher.BeginInvoke((Action)delegate{if(mode!="qml")ShowView("qml",false);},DispatcherPriority.Input);
                };
            }
            if(window.FindName("QmlQuickImportZipBtn") is Button)Get<Button>("QmlQuickImportZipBtn").Click+=delegate{QmlImportZip();};
            if(window.FindName("QmlQuickImportFolderBtn") is Button)Get<Button>("QmlQuickImportFolderBtn").Click+=delegate{QmlImportFolder();};
            if(window.FindName("QmlQuickNewCustomBtn") is Button)Get<Button>("QmlQuickNewCustomBtn").Click+=delegate{QmlNewCustomDialog();};
            for(int i=0;i<ViewTabs.Length;i++){
                var tab=window.FindName(ViewTabs[i]) as ButtonBase;if(tab==null)continue;
                string view=ViewNames[i];
                tab.Click+=delegate{ShowView(view,true);};
                // Selecting a view through UI Automation checks it without a click.
                var toggle=tab as ToggleButton;
                if(toggle!=null)toggle.Checked+=delegate{
                    if(building)return;
                    window.Dispatcher.BeginInvoke((Action)delegate{ShowView(view,false);},DispatcherPriority.Input);
                };
            }
            Get<Button>("ApplyBtn").Click+=delegate{
                if(mode!="qml" || !File.Exists(path)){if(!Save())return;}
                StartTool("Runtime.exe","--profile "+Q(path),runtimeRunning?"Reloading the desktop with this layout.":"Starting the desktop with this layout.");
                ExpectRuntime();
            };
            Get<Button>("AddonBtn").Click+=delegate{StartTool("Addons.exe","--profile "+Q(path),"Opening addons in a separate window.");};
            HookLiveEditor();
            Get<Button>("UndoBtn").Click+=delegate{Undo();};
            Get<Button>("RedoBtn").Click+=delegate{Redo();};
            Get<Button>("HelpBtn").Click+=delegate{ShowHelp(true);};
            Get<Button>("ShortcutsLink").Click+=delegate{ShowHelp(true);};
            Get<Button>("CloseHelpBtn").Click+=delegate{ShowHelp(false);};
            Get<Grid>("HelpOverlay").MouseLeftButtonDown+=delegate(object sender,MouseButtonEventArgs e){if(e.OriginalSource==sender)ShowHelp(false);};
            Get<Button>("UpdateBtn").Click+=delegate{CheckForUpdates();};
            Get<Button>("WelcomeDockBtn").Click+=delegate{ChooseTaskbar(true);};
            Get<Button>("WelcomeTaskbarBtn").Click+=delegate{ChooseTaskbar(false);};
            Get<Button>("WidgetBackBtn").Click+=delegate{Choose("");};
            Get<Button>("RemoveWidgetBtn").Click+=delegate{RemoveSelection();};
            Get<Button>("DuplicateWidgetBtn").Click+=delegate{DuplicateSelection();};
            Get<Grid>("Root").SizeChanged+=delegate{ApplyShellLayout();};
            Get<Border>("PlacedCard").SizeChanged+=delegate{FitPlacedHeader();};
            foreach(string name in new[]{"UndoBtn","RedoBtn","UpdateBtn"})ToolTipService.SetShowOnDisabled(Get<Button>(name),true);
            BuildShortcutSheet();
            Get<TextBlock>("VersionText").Text=VersionLine();
            var update=Get<Button>("UpdateBtn");
            update.IsEnabled=SignInStartup.Installed;
            update.ToolTip=update.IsEnabled?"Ask the installer to look for a newer version now":"This portable copy does not update itself. Install it with DesktopStudioSetup.exe to get updates.";
            AutomationProperties.SetHelpText(update,(string)update.ToolTip);
            if(test)return;
            bool wide;
            EditorPlacement.Restore(window,EditorPlacement.FileFor(path),out wide);
            restoredWide=wide;
            window.Loaded+=delegate{if(restoredWide && !wideInspector)SetWideInspector(true);UpdateRuntimeState();if(modeSwitcherOpen){var b=window.FindName(mode=="qml"?"SwitcherQmlBtn":"SwitcherWidgetsBtn") as Button;if(b!=null)b.Focus();}};
            window.Closing+=delegate{EditorPlacement.Save(window,EditorPlacement.FileFor(path),wideInspector,BuildUiState());};
            runtimeTimer=new DispatcherTimer{Interval=TimeSpan.FromSeconds(2)};
            runtimeTimer.Tick+=delegate{RuntimeTick();};
            statusTimer=new DispatcherTimer();
            statusTimer.Tick+=delegate{statusTimer.Stop();SettleStatus();};
            // Every status message (Note) sets the line's accessible name: settle it after a few seconds.
            DependencyPropertyDescriptor.FromProperty(AutomationProperties.NameProperty,typeof(TextBlock))
                .AddValueChanged(Get<TextBlock>("Status"),delegate{StatusShown();});
            window.IsVisibleChanged+=delegate{SyncRuntimeTimer();};
            window.StateChanged+=delegate{SyncRuntimeTimer();};
            window.Activated+=delegate{UpdateRuntimeState();CheckDiskSync();};
            window.Closed+=delegate{
                runtimeTimer.Stop();statusTimer.Stop();
                DisposeQmlWatches();
            };
        }

        void DisposeQmlWatches()
        {
            if(qmlTimer!=null)qmlTimer.Stop();
            if(qmlWatch!=null){qmlWatch.Dispose();qmlWatch=null;}
            if(savedProfilesTimer!=null)savedProfilesTimer.Stop();
            if(savedProfilesWatch!=null){savedProfilesWatch.Dispose();savedProfilesWatch=null;}
            if(savedShellsWatch!=null){savedShellsWatch.Dispose();savedShellsWatch=null;}
        }

        // ---------------------------------------------------------------- Views
        internal void ShowView(string view,bool clicked)
        {
            if(view!="qml" && !ViewNames.Contains(view))return;
            bool wasSwitcher=modeSwitcherOpen;
            if(modeSwitcherOpen){modeSwitcherOpen=false;modeChosen=true;}
            bool changed=mode!=view;
            if(!changed && !wasSwitcher){
                if(clicked && view=="layout" && selectedIds.Count>0){selected="";Refresh();}
                else if(clicked && view=="performance")Inspect();
                return;
            }
            CommitFocusedField();
            if(view=="layout")selected="";
            if(view!="qml")lastWidgetMode=view;
            if(changed && (view=="qml" || mode=="qml"))modeChosen=true;
            mode=view;
            if(modeChosen)SaveUiState();
            Refresh();
            if(view=="performance")Inspect();
        }

        void PaintHeader(string accent)
        {
            headerAccent=accent;
            bool inQml=mode=="qml";
            bool switcher=modeSwitcherOpen;
            var overlay=window.FindName("ModeSwitcherOverlay") as UIElement;
            if(overlay!=null)Show(overlay,switcher);
            var body=window.FindName("Body") as UIElement;
            if(body!=null)Show(body,!switcher);
            var modeTabs=window.FindName("ModeTabs") as FrameworkElement;
            if(modeTabs!=null)Show(modeTabs,!switcher);
            var actions=window.FindName("HeaderActions") as FrameworkElement;
            if(actions!=null)Show(actions,!switcher);
            foreach(string modeTab in new[]{"WidgetsModeTab","QmlModeTab"}){
                var rb=window.FindName(modeTab) as RadioButton;
                if(rb==null)continue;
                bool active=(modeTab=="QmlModeTab")==inQml;
                rb.IsChecked=active;
                if(!SystemParameters.HighContrast){
                    string fill=active?Palette.TintHex("#282828",accent,.20):"Transparent";
                    rb.Background=active?Brush(fill):Brushes.Transparent;
                    rb.Foreground=active?Brush(ReadableAccent(accent,"#282828",Wcag.Text)):Brush("#C8C8C8");
                    rb.BorderBrush=active?Brush(ReadableAccent(accent,"#282828",Wcag.NonText)):Brushes.Transparent;
                    rb.BorderThickness=new Thickness(active?1.5:0);
                }
                rb.FontWeight=active?FontWeights.SemiBold:FontWeights.Normal;
            }
            var viewTabs=window.FindName("ViewTabs") as FrameworkElement;
            if(viewTabs!=null)Show(viewTabs,!switcher && !inQml);
            for(int i=0;i<ViewTabs.Length;i++){
                var toggle=window.FindName(ViewTabs[i]) as ToggleButton;
                if(toggle!=null)toggle.IsChecked=!inQml && mode==ViewNames[i];
            }
            foreach(string widgetBtn in new[]{"UndoBtn","RedoBtn","LiveEditBtn","AddonBtn"}){
                var el=window.FindName(widgetBtn) as UIElement;
                if(el!=null)Show(el,!inQml);
            }
            var caption=window.FindName("ViewCaption") as TextBlock;
            if(caption!=null)caption.Text=mode=="theme"?"Appearance":mode=="performance"?"Performance":"Layout";
            if(switcher){
                var activeQml=QmlActiveShells().FirstOrDefault();
                var wBadge=window.FindName("SwitcherWidgetsBadgeText") as TextBlock;
                var qBadge=window.FindName("SwitcherQmlBadgeText") as TextBlock;
                if(wBadge!=null)wBadge.Text=activeQml!=null?"Paused · QML active":runtimeRunning?"Active · Running":"Preset · "+Format.S(layout,"name");
                if(qBadge!=null)qBadge.Text=activeQml!=null?"Active · "+activeQml.Name:"Quickshell & Hyprland";
                var hint=window.FindName("SwitcherHintText") as TextBlock;
                if(hint!=null)hint.Text=modeChosen?"Your choice is remembered when you reopen Desktop Studio · Press Esc to go back":
                    "Your choice is remembered when you reopen Desktop Studio · Switch anytime from the top bar";
            }
            PaintUndoRedo();
            PaintRuntimeState();
            Get<Border>("WelcomeBanner").Visibility=!switcher && !inQml && WelcomeNeeded?Visibility.Visible:Visibility.Collapsed;
            PaintWidgetActions();
            ApplyShellLayout();
        }

        void PaintUndoRedo()
        {
            var undo=Get<Button>("UndoBtn");var redo=Get<Button>("RedoBtn");
            undo.IsEnabled=history.Count>0;redo.IsEnabled=future.Count>0;
            undo.ToolTip=undo.IsEnabled?"Undo: "+UndoLabel+" (Ctrl+Z)":"Nothing to undo";
            redo.ToolTip=redo.IsEnabled?"Redo: "+RedoLabel+" (Ctrl+Y)":"Nothing to redo";
            AutomationProperties.SetHelpText(undo,undo.IsEnabled?UndoLabel:"Nothing to undo");
            AutomationProperties.SetHelpText(redo,redo.IsEnabled?RedoLabel:"Nothing to redo");
        }

        void PaintWidgetActions()
        {
            var bar=Get<Border>("WidgetActions");
            var items=mode=="layout"?SelectedWidgets:new Json[0];
            bar.Visibility=items.Length>0?Visibility.Visible:Visibility.Collapsed;
            if(items.Length==0)return;
            bool one=items.Length==1;
            Get<TextBlock>("WidgetActionsTitle").Text=one?Format.Label(Format.S(items[0],"type")):items.Length+" widgets";
            var remove=Get<Button>("RemoveWidgetBtn");var duplicate=Get<Button>("DuplicateWidgetBtn");
            AutomationProperties.SetName(remove,one?"Remove widget":"Remove "+items.Length+" widgets");
            AutomationProperties.SetName(duplicate,one?"Duplicate widget":"Duplicate "+items.Length+" widgets");
            remove.ToolTip=(one?"Remove":"Remove "+items.Length+" widgets")+" (Delete)";
            duplicate.ToolTip=(one?"Duplicate":"Duplicate "+items.Length+" widgets")+" (Ctrl+D)";
        }

        // ---------------------------------------------------------------- Responsive columns
        internal struct ColumnPlan{internal double Library,Inspector,Detail;}
        static double Clamp(double value,double min,double max){return Math.Max(min,Math.Min(max,value));}
        const double MinPreviewWidth=380,ColumnGaps=32,HeaderRow=56,StatusRow=34,NameRow=46;

        // Side columns grow with the window between fixed limits; the preview keeps at least
        // MinPreviewWidth; once the preview is wider than the display's shape at its height, the extra
        // width goes to the settings panel and the library instead of empty well.
        internal static ColumnPlan PlanColumns(double width,double height,bool library,bool wide,bool styling,double aspect,double textScale=1)
        {
            // Larger Windows text sizes widen the side panels so their labels still fit.
            double k=Math.Max(1,Math.Min(2.25,textScale));
            double lib=library?Clamp(width*.14*k,190*k,300*k):0;
            double inspector=wide?Clamp(width*.34*k,420*k,640*k):styling?Clamp(width*.24*k,320*k,520*k):Clamp(width*.22*k,290*k,480*k);
            double detail=Clamp((height-HeaderRow-StatusRow)*.22,120,260);
            double over=lib+inspector+ColumnGaps+MinPreviewWidth-width;
            if(over>0){
                double floor=styling?300:280,cut=Math.Max(0,Math.Min(over,inspector-floor));
                inspector-=cut;over-=cut;
            }
            if(over>0 && library){double cut=Math.Max(0,Math.Min(over,lib-170));lib-=cut;}
            if(aspect>0){
                double well=Math.Max(100,height-HeaderRow-StatusRow-NameRow-detail-12-22);
                double spare=width-lib-inspector-ColumnGaps-(well*aspect+22);
                if(spare>0){
                    double add=Math.Max(0,Math.Min(spare,(wide?640:styling?560:480)-inspector));inspector+=add;spare-=add;
                    if(library && spare>0)lib+=Math.Max(0,Math.Min(spare,320-lib));
                }
            }
            return new ColumnPlan{Library=Math.Round(lib),Inspector=Math.Round(inspector),Detail=Math.Round(detail)};
        }

        double PreviewAspect
        {
            get{
                int i=MonitorIndex;
                if(i<0 || i>=displaySizes.Count || displaySizes[i].Item3<=0)return 16/9.0;
                return (double)displaySizes[i].Item2/displaySizes[i].Item3;
            }
        }

        void ApplyShellLayout()
        {
            var root=window.FindName("Root") as Grid;
            if(root==null)return;
            double width=root.ActualWidth,height=root.ActualHeight;
            // Before the first layout pass, plan from the window's own size.
            if(width<=0 || height<=0){
                width=(window.ActualWidth>0?window.ActualWidth:window.Width)-root.Margin.Left-root.Margin.Right;
                height=window.ActualHeight>0?window.ActualHeight:window.Height;
                if(Double.IsNaN(width) || Double.IsNaN(height) || width<=0 || height<=0)return;
            }
            bool inQml=mode=="qml";
            bool library=mode=="layout";
            double k=Math.Max(1,TextScale.Factor);
            var plan=PlanColumns(width,height,library || inQml,wideInspector,!library && !inQml,PreviewAspect,k);
            double leftWidth=plan.Library;
            if(inQml){
                double maxLeft=Math.Max(plan.Library,width-plan.Inspector-ColumnGaps-MinPreviewWidth);
                leftWidth=Math.Round(Math.Min(maxLeft,Math.Max(plan.Library,Math.Min(250*k,width*0.21))));
            }
            SetLength(window.FindName("LibraryColumn") as ColumnDefinition,leftWidth);
            SetLength(window.FindName("InspectorColumn") as ColumnDefinition,plan.Inspector);
            var qmlSelector=window.FindName("QmlSelectorCard") as UIElement;
            var qmlCenter=window.FindName("QmlCenter") as UIElement;
            if(qmlSelector!=null)Show(qmlSelector,inQml);
            if(qmlCenter!=null)Show(qmlCenter,inQml);
            Show(Get<Grid>("Center"),!inQml);
            if(!inQml){
                var detailRow=window.FindName("DetailRow") as RowDefinition;
                // Appearance > Panels previews a whole panel below the monitor: give it more of the height.
                // A Windows-provided panel has no mock to show, so the monitor keeps its usual size.
                // At large text sizes the note and its button need the taller card as well.
                double detail=mode=="theme" && appearancePage=="panels" && (SelectedPanelIsOwn() || TextScale.Factor>1.25)?PanelDetailHeight(height,plan.Detail):plan.Detail;
                // On Appearance only Start & panels has a detail to show (the panel); elsewhere the monitor takes the height.
                bool noDetail=mode=="theme" && appearancePage!="panels";
                if(noDetail)detail=0;
                Show(Get<Grid>("DetailRowGrid"),!noDetail);
                if(detailRow!=null && (!detailRow.Height.IsAbsolute || detailRow.Height.Value!=detail))detailRow.Height=new GridLength(detail);
                // Appearance and Performance style the whole desktop: no widget library or placed list.
                Get<Border>("LibraryCard").Visibility=library?Visibility.Visible:Visibility.Collapsed;
                Get<Border>("PlacedCard").Visibility=library?Visibility.Visible:Visibility.Collapsed;
                Grid.SetColumnSpan(Get<Border>("DetailCard"),library?1:3);
                var center=Get<Grid>("Center");
                var margin=new Thickness(library?16:0,0,16,0);
                if(center.Margin!=margin)center.Margin=margin;
            }else{
                Get<Border>("LibraryCard").Visibility=Visibility.Collapsed;
                Get<Border>("PlacedCard").Visibility=Visibility.Collapsed;
            }
            // Narrow windows keep every action in the header by dropping words, not buttons.
            Show(Get<TextBlock>("AppTitle"),modeSwitcherOpen || width>=(inQml?980:1040)*k);
            Show(Get<TextBlock>("AddonText"),width>=1420*k);
            if(window.FindName("LiveEditText") is TextBlock)Show(Get<TextBlock>("LiveEditText"),width>=1500*k);
            Show(Get<TextBlock>("RuntimeText"),width>=(inQml?1040:1120)*k);
            Show(Get<TextBlock>("ViewCaption"),width>=1060*k);
            if(window.FindName("QmlViewCaption") is TextBlock)Show(Get<TextBlock>("QmlViewCaption"),width>=1060*k);
        }
        internal static double PanelDetailHeight(double height,double detail)
        {
            return Math.Max(detail,Math.Round(Math.Min(560,(height-HeaderRow-StatusRow)*.45)));
        }

        // "Placed widgets", its count and the sort button share one row while they fit; otherwise
        // (narrow window, large Windows text) the count and sort move below so the title never trims.
        void FitPlacedHeader()
        {
            var card=Get<Border>("PlacedCard");var title=Get<TextBlock>("PlacedTitle");
            var count=Get<TextBlock>("PlacedCount");var sort=Get<Button>("PlacedSort");var header=Get<Grid>("PlacedHeader");
            if(card==null || title==null || header==null || card.ActualWidth<=0)return;
            double room=card.ActualWidth-card.Padding.Left-card.Padding.Right-card.BorderThickness.Left-card.BorderThickness.Right-header.Margin.Left-header.Margin.Right;
            var free=new Size(Double.PositiveInfinity,Double.PositiveInfinity);
            var text=new FormattedText(title.Text,System.Globalization.CultureInfo.CurrentUICulture,title.FlowDirection,
                new Typeface(title.FontFamily,title.FontStyle,title.FontWeight,title.FontStretch),title.FontSize,Brushes.White,VisualTreeHelper.GetDpi(title).PixelsPerDip);
            count.Measure(free);sort.Measure(free);
            bool stack=text.WidthIncludingTrailingWhitespace+title.Margin.Left+title.Margin.Right+count.DesiredSize.Width+sort.DesiredSize.Width>room+.5;
            Grid.SetColumnSpan(title,stack?3:1);
            Grid.SetRow(count,stack?1:0);Grid.SetRow(sort,stack?1:0);
            sort.Margin=new Thickness(0,stack?3:0,0,0);
            title.TextWrapping=stack?TextWrapping.Wrap:TextWrapping.NoWrap;
            title.TextTrimming=stack?TextTrimming.None:TextTrimming.CharacterEllipsis;
        }
        internal bool PlacedHeaderStacked{get{return Grid.GetRow(Get<Button>("PlacedSort"))==1;}}

        static void SetLength(ColumnDefinition column,double value)
        {
            if(column!=null && (!column.Width.IsAbsolute || column.Width.Value!=value))column.Width=new GridLength(value);
        }

        // ---------------------------------------------------------------- Detail card
        // Small widgets grow to fill the card (up to twice their size); long bar strips such as Running
        // apps stay at their real size and show their start instead of shrinking into unreadable lines.
        void ShowDetail(FrameworkElement child,double width,double height)
        {
            var host=Get<Viewbox>("DetailHost");
            host.Child=child;
            host.Stretch=Stretch.Uniform;host.StretchDirection=StretchDirection.Both;
            host.MaxWidth=Double.PositiveInfinity;host.MaxHeight=Double.PositiveInfinity;
            if(child==null)return;
            if(width<=0){host.MaxHeight=height*1.6;return;}
            if(width>height*5 && width>360){host.Stretch=Stretch.None;return;}
            host.MaxWidth=width*2;host.MaxHeight=height*2;
        }

        // ---------------------------------------------------------------- Undo and redo
        const int HistoryLimit=60;
        readonly List<string> historyNotes=new List<string>();
        readonly List<Tuple<string,string>> future=new List<Tuple<string,string>>();
        string coalesceKey;
        DateTime coalesceUntil;

        void Remember(string before,string message)
        {
            // Tests restore history directly; keep the labels aligned with it.
            while(historyNotes.Count<history.Count)historyNotes.Insert(0,"");
            while(historyNotes.Count>history.Count)historyNotes.RemoveAt(0);
            history.Add(before);historyNotes.Add(message??"");
            while(history.Count>HistoryLimit){history.RemoveAt(0);historyNotes.RemoveAt(0);}
            future.Clear();
        }
        static string ActionName(string message)
        {
            string text=(message??"").Trim();
            while(text.EndsWith("."))text=text.Substring(0,text.Length-1);
            return text.Length==0?"last change":text;
        }
        internal string UndoLabel
        {
            get{return history.Count==0?"":ActionName(historyNotes.Count==history.Count?historyNotes[historyNotes.Count-1]:"");}
        }
        internal string RedoLabel{get{return future.Count==0?"":future[future.Count-1].Item2;}}

        void Redo()
        {
            if(future.Count==0)return;
            var next=future[future.Count-1];
            string before=Format.JsonText(layout);var current=layout;
            layout=Format.Parse(next.Item1);if(!Save()){layout=current;return;}
            future.RemoveAt(future.Count-1);
            while(historyNotes.Count<history.Count)historyNotes.Insert(0,"");
            history.Add(before);historyNotes.Add(next.Item2);
            while(history.Count>HistoryLimit){history.RemoveAt(0);historyNotes.RemoveAt(0);}
            coalesceKey=null;
            Refresh();Note("Redid: "+next.Item2+".");SyncDynamicWallpaper();SyncAppThemes();
        }

        // ---------------------------------------------------------------- Keyboard shortcuts
        internal static readonly string[][] ShortcutTable={
            new[]{"Ctrl+Z","Undo"},
            new[]{"Ctrl+Y  or  Ctrl+Shift+Z","Redo"},
            new[]{"Ctrl+S","Save now (every edit is saved automatically)"},
            new[]{"Ctrl+F","Search settings in every view"},
            new[]{"Ctrl+Shift+F","Find a widget in the library"},
            new[]{"Ctrl+1  Ctrl+2  Ctrl+3","Windows Ricing: Layout, Appearance, Performance"},
            new[]{"Ctrl+4","Switch to QML Dotfiles mode"},
            new[]{"Ctrl+PgDn  Ctrl+PgUp","Next or previous page / subsection"},
            new[]{"Ctrl+A","Select every widget on the preview"},
            new[]{"Delete","Remove the selected widgets"},
            new[]{"Ctrl+D","Duplicate the selected widgets"},
            new[]{"Arrow keys","Nudge 1 DIP, with Shift 12 DIP; reorder in a bar"},
            new[]{"Ctrl+arrow keys","Select the next widget on the preview"},
            new[]{"Esc","Back to layout settings, or close this sheet"},
            new[]{"F11","Live edit (demo mode): place widgets on the full-size desktop"},
            new[]{"F1","Show this sheet"}
        };

        static bool IsTyping(object focused)
        {
            return focused is TextBoxBase || focused is ComboBox || focused is ComboBoxItem;
        }

        internal bool Shortcut(Key key,ModifierKeys modifiers,object focused)
        {
            bool ctrl=modifiers==ModifierKeys.Control,ctrlShift=modifiers==(ModifierKeys.Control|ModifierKeys.Shift),plain=modifiers==ModifierKeys.None;
            if(HelpVisible){
                if((key==Key.Escape || key==Key.F1) && plain){ShowHelp(false);return true;}
                return false;
            }
            if(key==Key.F1 && plain){ShowHelp(true);return true;}
            if(modeSwitcherOpen){
                if(key==Key.Escape && plain && modeChosen){ShowModeSwitcher(false);return true;}
                if((key==Key.Left || key==Key.Right) && plain){
                    var target=window.FindName(key==Key.Left?"SwitcherWidgetsBtn":"SwitcherQmlBtn") as Button;
                    if(target!=null){target.Focus();return true;}
                }
                return false;
            }
            if(key==Key.F11 && plain){OpenLiveEditor();return true;}
            bool typing=focused is TextBoxBase;
            if(key==Key.Z && ctrl && !typing){Undo();return true;}
            if((key==Key.Y && ctrl || key==Key.Z && ctrlShift) && !typing){Redo();return true;}
            if(key==Key.S && ctrl){CommitFocusedField();if(Save())Note("Saved. Every edit is also saved as you make it.");return true;}
            if(key==Key.F && ctrl){FocusBox("SettingsSearch");return true;}
            if(key==Key.F && ctrlShift){if(mode!="layout")ShowView("layout",false);FocusBox("Filter");return true;}
            if(ctrl){
                if(key==Key.D4 || key==Key.NumPad4){ShowView("qml",false);return true;}
                int view=key==Key.D1 || key==Key.NumPad1?0:key==Key.D2 || key==Key.NumPad2?1:key==Key.D3 || key==Key.NumPad3?2:-1;
                if(view>=0){ShowView(ViewNames[view],false);return true;}
                // Ctrl+PageDown / Ctrl+PageUp step through the pages of the current view, like browser tabs.
                if((key==Key.PageDown || key==Key.PageUp) && (mode=="theme" || mode=="layout" || mode=="qml") && !IsTyping(focused)){
                    if(Get<TextBox>("SettingsSearch").Text.Length>0){Note("Clear the search to switch pages.");return true;}
                    var keys=mode=="theme"?AppearancePages:mode=="qml"?QmlPages:LayoutPages;
                    string current=mode=="theme"?appearancePage:mode=="qml"?qmlPage:layoutPage;
                    int next=(Math.Max(0,Array.IndexOf(keys,current))+(key==Key.PageDown?1:keys.Length-1))%keys.Length;
                    if(mode=="theme")appearancePage=keys[next];
                    else if(mode=="qml")qmlPage=keys[next];
                    else layoutPage=keys[next];
                    Refresh();
                    Note((mode=="theme"?AppearancePageLabels:mode=="qml"?QmlPageLabels:LayoutPageLabels)[next]+" page");
                    return true;
                }
            }
            if(mode!="layout" || IsTyping(focused) || selectedIds.Count==0)return false;
            if(key==Key.Delete && plain){RemoveSelection();return true;}
            if(key==Key.D && ctrl){DuplicateSelection();return true;}
            if(key==Key.Escape && plain){Choose("");return true;}
            return false;
        }

        void FocusBox(string name)
        {
            var box=Get<TextBox>(name);if(box==null)return;
            box.Focus();Keyboard.Focus(box);box.SelectAll();
        }

        // Moves focus off a text field so its pending value is committed before a view change or save.
        void CommitFocusedField()
        {
            var box=Keyboard.FocusedElement as TextBox;
            if(box==null || box.Name=="SettingsSearch" || box.Name=="Filter")return;
            var canvas=Get<Canvas>("PreviewCanvas");
            if(canvas!=null)canvas.Focus();
        }

        // ---------------------------------------------------------------- Selection commands
        void RemoveSelection()
        {
            var items=SelectedWidgets;
            if(items.Length==0)return;
            if(items.Length==1){Remove(items[0]);return;}
            Change(()=>{var list=Format.Widgets(layout);foreach(var item in items)list.Remove(item);selected="";},"Removed "+items.Length+" widgets.");
        }

        void DuplicateSelection()
        {
            var items=SelectedWidgets;
            if(items.Length==0)return;
            var serializer=new JavaScriptSerializer();
            var copies=new List<string>();
            Change(()=>{
                var list=Format.Widgets(layout);
                foreach(var item in items){
                    var copy=serializer.DeserializeObject(serializer.Serialize(item)) as Json;
                    if(copy==null)continue;
                    string type=Format.S(copy,"type");
                    copy["id"]=type+"-"+Guid.NewGuid().ToString("N").Substring(0,8);
                    if(!Format.IsBar(Format.S(copy,"surface"))){
                        copy["x"]=Math.Min(32768,Format.N(copy,"x",0)+24);
                        copy["y"]=Math.Min(32768,Format.N(copy,"y",0)+24);
                    }
                    int at=list.IndexOf(item);
                    list.Insert(at<0?list.Count:at+1,copy);
                    copies.Add(Format.S(copy,"id"));
                }
                selectedIds.Clear();selectedIds.UnionWith(copies);
            },items.Length==1?"Duplicated "+Format.Label(Format.S(items[0],"type"))+".":"Duplicated "+items.Length+" widgets.");
        }

        // ---------------------------------------------------------------- Help sheet
        internal bool HelpVisible{get{return Get<Grid>("HelpOverlay").Visibility==Visibility.Visible;}}

        internal void ShowHelp(bool show)
        {
            var overlay=Get<Grid>("HelpOverlay");
            overlay.Visibility=show?Visibility.Visible:Visibility.Collapsed;
            if(show){var close=Get<Button>("CloseHelpBtn");close.Focus();}
            else{var help=Get<Button>("HelpBtn");if(help.IsVisible)help.Focus();}
        }

        void BuildShortcutSheet()
        {
            var grid=Get<Grid>("ShortcutList");
            grid.Children.Clear();grid.RowDefinitions.Clear();grid.ColumnDefinitions.Clear();
            grid.ColumnDefinitions.Add(new ColumnDefinition{Width=new GridLength(190)});
            grid.ColumnDefinitions.Add(new ColumnDefinition());
            for(int i=0;i<ShortcutTable.Length;i++){
                grid.RowDefinitions.Add(new RowDefinition{Height=GridLength.Auto});
                var keys=new Border{Background=Brush("#2E2E2E"),BorderBrush=Brush("#4A4A4A"),BorderThickness=new Thickness(1),CornerRadius=new CornerRadius(7),
                    Padding=new Thickness(8,3,8,3),Margin=new Thickness(0,4,12,4),HorizontalAlignment=HorizontalAlignment.Left,
                    Child=Text(ShortcutTable[i][0],12,true)};
                Grid.SetRow(keys,i);grid.Children.Add(keys);
                var what=Text(ShortcutTable[i][1],13,false);what.TextWrapping=TextWrapping.Wrap;what.TextTrimming=TextTrimming.None;
                Grid.SetRow(what,i);Grid.SetColumn(what,1);grid.Children.Add(what);
                AutomationProperties.SetName(keys,ShortcutTable[i][0]+": "+ShortcutTable[i][1]);
            }
        }

        static string VersionLine()
        {
            try{
                string file=System.IO.Path.Combine(AppDomain.CurrentDomain.BaseDirectory,"version.txt");
                if(File.Exists(file)){string v=File.ReadAllText(file).Trim();if(v.Length>0)return "Version "+v;}
                string exe=System.Reflection.Assembly.GetExecutingAssembly().Location;
                return "Development build of "+File.GetLastWriteTime(exe).ToString("d MMMM yyyy");
            }catch(IOException){}catch(UnauthorizedAccessException){}
            return "Version information is not available";
        }

        void CheckForUpdates()
        {
            if(!SignInStartup.Installed){Note("This portable copy does not update itself.");return;}
            if(test){Note("Checking for updates\u2026");return;}
            try{Process.Start(new ProcessStartInfo(System.IO.Path.Combine(SignInStartup.Folder,"Setup.exe"),"--check-for-updates"){UseShellExecute=false});Note("Checking for updates\u2026");}
            catch(Exception e){NoteError("Could not start the update check. "+e.GetBaseException().Message);}
        }

        // ---------------------------------------------------------------- First run
        // A new profile's dock would hide the Windows taskbar. Studio asks first and records the answer
        // in the profile ("taskbarChoice"), so it is asked once per profile.
        bool WelcomeNeeded{get{return firstRun && !layout.ContainsKey("taskbarChoice") && Format.StartsReplacementDock(layout);}}

        void ChooseTaskbar(bool dock)
        {
            if(dock){
                Change(()=>{layout["taskbarChoice"]="dock";layout["hideWindowsTaskbar"]=true;},"The dock replaces the Windows taskbar.");
                StartReplacementDock();
            }else{
                Change(()=>{layout["taskbarChoice"]="windows";layout["hideWindowsTaskbar"]=false;},"Kept the Windows taskbar. Press Start desktop to show your widgets.");
            }
            firstRun=false;
            Get<Border>("WelcomeBanner").Visibility=Visibility.Collapsed;
        }

        // ---------------------------------------------------------------- Desktop runtime status
        DispatcherTimer runtimeTimer,statusTimer;
        bool runtimeRunning;
        DateTime runtimeExpectedUntil;

        void SyncRuntimeTimer()
        {
            if(runtimeTimer==null)return;
            bool shown=window.IsVisible && window.WindowState!=WindowState.Minimized;
            if(shown){if(!runtimeTimer.IsEnabled){UpdateRuntimeState();runtimeTimer.Start();}}
            else runtimeTimer.Stop();
        }

        void RuntimeTick()
        {
            bool was=runtimeRunning;
            UpdateRuntimeState();
            if(runtimeExpectedUntil==DateTime.MinValue)return;
            if(runtimeRunning){
                runtimeExpectedUntil=DateTime.MinValue;runtimeTimer.Interval=TimeSpan.FromSeconds(2);
                if(!was || status.StartsWith("Starting",StringComparison.Ordinal) || status.StartsWith("Reloading",StringComparison.Ordinal))
                    Note("The desktop is running this layout.");
            }else if(DateTime.UtcNow>runtimeExpectedUntil){
                runtimeExpectedUntil=DateTime.MinValue;runtimeTimer.Interval=TimeSpan.FromSeconds(2);
                NoteError("The desktop runtime did not start. Press Start desktop to try again.");
            }
        }

        // Called after Studio starts the runtime: watch closely until it appears, then report it.
        void ExpectRuntime()
        {
            if(test || runtimeTimer==null)return;
            runtimeExpectedUntil=DateTime.UtcNow.AddSeconds(10);
            runtimeTimer.Interval=TimeSpan.FromMilliseconds(500);
            runtimeTimer.Stop();runtimeTimer.Start();
        }

        void UpdateRuntimeState()
        {
            bool running=!test && StudioTray.RuntimeRunning();
            if(running==runtimeRunning)return;
            runtimeRunning=running;
            PaintRuntimeState();
            if(String.IsNullOrEmpty(status) || status==IdleStatus(!running))SettleStatus();
        }

        internal void SetRuntimeStateForTest(bool running){runtimeRunning=running;PaintRuntimeState();}

        void PaintRuntimeState()
        {
            var dot=Get<System.Windows.Shapes.Ellipse>("RuntimeDot");var text=Get<TextBlock>("RuntimeText");var chip=Get<Border>("RuntimeChip");
            dot.Fill=Brush(runtimeRunning?"#6CCB5F":"#8A8A8A");
            text.Text=runtimeRunning?"Desktop running":"Desktop stopped";
            chip.ToolTip=runtimeRunning?"The desktop runtime is running. Your edits appear on the desktop as you make them.":
                "The desktop runtime is not running. Your edits are saved and appear once it starts.";
            AutomationProperties.SetName(chip,text.Text);AutomationProperties.SetHelpText(chip,(string)chip.ToolTip);
            AutomationProperties.SetLiveSetting(text,AutomationLiveSetting.Polite);
            var apply=Get<Button>("ApplyBtn");
            Get<TextBlock>("ApplyText").Text=runtimeRunning?"Reload desktop":"Start desktop";
            Get<TextBlock>("ApplyGlyph").Text=runtimeRunning?"\uE72C":"\uE768";
            AutomationProperties.SetName(apply,runtimeRunning?"Reload desktop":"Start desktop");
            AutomationProperties.SetHelpText(apply,runtimeRunning?"Restarts the desktop runtime with this layout. Edits already appear on the desktop as you make them.":
                "Starts the desktop runtime with this layout.");
            apply.ToolTip=runtimeRunning?"Edits are already live. Reload restarts the desktop runtime.":"Start the desktop runtime with this layout";
            if(runtimeRunning){apply.Background=Brush("#2C2C2C");apply.Foreground=Brush("#F2F2F2");apply.FontWeight=FontWeights.Normal;}
            else{apply.Background=Brush(headerAccent);apply.Foreground=Brush(Wcag.Ink(headerAccent));apply.FontWeight=FontWeights.SemiBold;}
        }

        // ---------------------------------------------------------------- Status line
        string IdleStatus(bool running)
        {
            if(mode=="qml")return running?"QML Dotfiles mode · desktop runtime running.":"QML Dotfiles mode · start desktop or preview a shell.";
            return running?"All changes saved and live on the desktop.":"All changes saved.";
        }

        void StatusShown()
        {
            if(statusTimer==null || String.IsNullOrEmpty(status) || status==IdleStatus(runtimeRunning))return;
            statusTimer.Stop();
            statusTimer.Interval=TimeSpan.FromSeconds(StatusIsError?14:6);
            statusTimer.Start();
        }

        // Messages clear after a few seconds; the line then shows the saved and runtime state.
        void SettleStatus()
        {
            status=IdleStatus(runtimeRunning);statusError=false;
            RenderStatus();
        }
        internal void SettleStatusForTest(){SettleStatus();}

        // ---------------------------------------------------------------- Profile file
        internal static string ReadProfileText(string file)
        {
            for(int attempt=0;;attempt++){
                try{
                    string text=Format.ReadShared(file);
                    // A writer may be halfway through the file: read again before calling it broken.
                    if(attempt<3){
                        try{Format.Parse(text);}
                        catch(ArgumentException){System.Threading.Thread.Sleep(80);continue;}
                        catch(FormatException){System.Threading.Thread.Sleep(80);continue;}
                    }
                    return text;
                }catch(IOException){
                    if(attempt>=6 || !File.Exists(file))throw;
                    System.Threading.Thread.Sleep(60+attempt*40);
                }
            }
        }

        // The file watcher can miss events (buffer overflow, a writer that replaced the file while the
        // watcher restarted): compare with the file whenever the window is activated.
        void CheckDiskSync()
        {
            if(reloadTimer==null || !File.Exists(path))return;
            try{if(Format.ReadShared(path)!=diskText){reloadTimer.Stop();reloadTimer.Start();}}
            catch(IOException){}catch(UnauthorizedAccessException){}
        }

        // --select <widgetId>: open that widget's settings, on its display, with the inspector at the top.
        // Returns whether the widget was found.
        internal bool SelectFromCommandLine(string id)
        {
            CheckDiskSync();
            var widget=Format.Each(layout).FirstOrDefault(w=>Format.S(w,"id")==id);
            if(widget==null){NoteError("Could not find that widget in this layout. It may have been removed.");return false;}
            ShowHelp(false);
            modeSwitcherOpen=false;modeChosen=true;lastWidgetMode="layout";
            var displays=Get<ComboBox>("Displays");
            int display=DisplayOf(widget);
            if(display>=0 && display<displays.Items.Count && displays.SelectedIndex!=display){
                building=true;try{displays.SelectedIndex=display;}finally{building=false;}
            }
            mode="layout";selected=id;Refresh();
            var scroll=window.FindName("InspectorScroll") as ScrollViewer;
            if(scroll!=null)scroll.ScrollToTop();
            Note("Editing "+DescribeWidget(widget)+".",false);
            return true;
        }

        internal bool Recovering{get{return recovering;}}
        internal void ResyncFromDisk(){Reload();recovering=false;}
    }

    // Studio's window size, position and wide settings panel, kept beside the profile in
    // studio-window.json (never in layout.json, which the runtime watches).
    internal static class EditorPlacement
    {
        [System.Runtime.InteropServices.StructLayout(System.Runtime.InteropServices.LayoutKind.Sequential)]
        struct NativeRect{public int Left,Top,Right,Bottom;}
        [System.Runtime.InteropServices.DllImport("user32.dll")]
        static extern bool GetWindowRect(IntPtr hwnd,out NativeRect rect);
        [System.Runtime.InteropServices.DllImport("user32.dll")]
        static extern bool SetWindowPos(IntPtr hwnd,IntPtr after,int x,int y,int width,int height,uint flags);
        [System.Runtime.InteropServices.DllImport("user32.dll")]
        static extern bool IsZoomed(IntPtr hwnd);
        [System.Runtime.InteropServices.DllImport("user32.dll")]
        static extern bool IsIconic(IntPtr hwnd);
        [System.Runtime.InteropServices.DllImport("user32.dll")]
        static extern IntPtr MonitorFromPoint(System.Drawing.Point pt,uint flags);
        [System.Runtime.InteropServices.DllImport("shcore.dll")]
        static extern int GetDpiForMonitor(IntPtr monitor,int type,out uint x,out uint y);

        sealed class WindowTrack
        {
            internal Rect NormalPixels=Rect.Empty;
            internal bool Hooked;
            internal bool Restoring;
        }
        static readonly System.Runtime.CompilerServices.ConditionalWeakTable<Window,WindowTrack> Tracks=
            new System.Runtime.CompilerServices.ConditionalWeakTable<Window,WindowTrack>();

        internal static string FileFor(string profile){return Path.Combine(Path.GetDirectoryName(profile),"studio-window.json");}

        // The first window fills most of a large monitor and fits inside a small one.
        internal static Rect DefaultBounds(Rect work){return DefaultBounds(work,1,1);}
        internal static Rect DefaultBounds(Rect work,double scaleX,double scaleY)
        {
            double sx=scaleX>0?scaleX:1,sy=scaleY>0?scaleY:1;
            double w=Math.Min(work.Width*.94,Math.Max(1190*sx,work.Width*.72));
            double h=Math.Min(work.Height*.94,Math.Max(778*sy,work.Height*.84));
            return new Rect(work.Left+(work.Width-w)/2,work.Top+(work.Height-h)/2,w,h);
        }

        internal static Rect BestWorkArea(Rect rect,IList<Rect> works,out double bestArea)
        {
            bestArea=0;
            if(works==null || works.Count==0)return rect;
            Rect best=works[0];
            foreach(var work in works){
                var overlap=Rect.Intersect(rect,work);
                double area=overlap.IsEmpty?0:overlap.Width*overlap.Height;
                if(area>bestArea){bestArea=area;best=work;}
            }
            return best;
        }

        // A saved rectangle moved fully onto the work area it overlaps most, shrunk to fit it.
        internal static Rect Fit(Rect saved,IList<Rect> works,Size minimum)
        {
            if(works==null || works.Count==0)return saved;
            double bestArea;
            Rect best=BestWorkArea(saved,works,out bestArea);
            if(bestArea<=0 || saved.Width<=0 || saved.Height<=0)return DefaultBounds(works[0]);
            double width=Math.Min(best.Width,Math.Max(Math.Min(minimum.Width,best.Width),saved.Width));
            double height=Math.Min(best.Height,Math.Max(Math.Min(minimum.Height,best.Height),saved.Height));
            double left=Math.Max(best.Left,Math.Min(saved.Left,best.Right-width));
            double top=Math.Max(best.Top,Math.Min(saved.Top,best.Bottom-height));
            return new Rect(left,top,width,height);
        }

        // Work areas in physical pixels, primary display first.
        internal static List<Rect> WorkAreas()
        {
            var list=new List<Rect>();
            try{
                var screens=System.Windows.Forms.Screen.AllScreens
                    .OrderByDescending(s=>s.Primary)
                    .ThenBy(s=>s.DeviceName,StringComparer.Ordinal);
                foreach(var s in screens){
                    var w=s.WorkingArea;
                    if(w.Width>0 && w.Height>0)list.Add(new Rect(w.Left,w.Top,w.Width,w.Height));
                }
            }catch(Exception){}
            if(list.Count==0){
                Rect primary=SystemParameters.WorkArea;
                list.Add(primary);
            }
            return list;
        }

        internal static void ScaleForWork(Rect work,out double scaleX,out double scaleY)
        {
            scaleX=1;scaleY=1;
            try{
                var pt=new System.Drawing.Point((int)Math.Round(work.Left+work.Width/2),(int)Math.Round(work.Top+work.Height/2));
                uint dx,dy;
                if(GetDpiForMonitor(MonitorFromPoint(pt,2),0,out dx,out dy)==0 && dx>0 && dy>0){
                    scaleX=dx/96.0;scaleY=dy/96.0;return;
                }
            }catch(DllNotFoundException){}catch(EntryPointNotFoundException){}
        }

        internal static void PrimaryScale(out double scaleX,out double scaleY)
        {
            scaleX=1;scaleY=1;
            try{
                uint dx,dy;
                if(GetDpiForMonitor(MonitorFromPoint(new System.Drawing.Point(0,0),1),0,out dx,out dy)==0 && dx>0 && dy>0){
                    scaleX=dx/96.0;scaleY=dy/96.0;return;
                }
            }catch(DllNotFoundException){}catch(EntryPointNotFoundException){}
            try{
                var main=System.Windows.Forms.Screen.PrimaryScreen;
                Rect primary=SystemParameters.WorkArea;
                if(main!=null && primary.Width>0 && primary.Height>0){
                    scaleX=main.WorkingArea.Width/primary.Width;
                    scaleY=main.WorkingArea.Height/primary.Height;
                }
            }catch(Exception){}
            if(scaleX<=0)scaleX=1;
            if(scaleY<=0)scaleY=1;
        }

        internal static Size TargetMinimumDip(Rect targetWork,double scaleX,double scaleY)
        {
            double sx=scaleX>0?scaleX:1,sy=scaleY>0?scaleY:1;
            return new Size(Math.Min(960,targetWork.Width/sx),Math.Min(540,targetWork.Height/sy));
        }

        internal static Rect FitPhysical(Rect candidate,IList<Rect> works,out Rect targetWork,out double scaleX,out double scaleY)
        {
            double bestArea;
            targetWork=BestWorkArea(candidate,works,out bestArea);
            if(bestArea<=0 || candidate.Width<=0 || candidate.Height<=0){
                targetWork=works[0];
                ScaleForWork(targetWork,out scaleX,out scaleY);
                return DefaultBounds(targetWork,scaleX,scaleY);
            }
            ScaleForWork(targetWork,out scaleX,out scaleY);
            var minDip=TargetMinimumDip(targetWork,scaleX,scaleY);
            return Fit(candidate,works,new Size(minDip.Width*scaleX,minDip.Height*scaleY));
        }

        internal static Rect ResolveSavedBounds(Json saved,IList<Rect> works,double primaryScaleX,double primaryScaleY,out bool maximized,out bool wide,out Rect targetWork,out double targetScaleX,out double targetScaleY)
        {
            maximized=false;wide=false;
            targetWork=works[0];
            ScaleForWork(targetWork,out targetScaleX,out targetScaleY);
            Rect bounds=DefaultBounds(targetWork,targetScaleX,targetScaleY);
            if(saved==null)return bounds;
            double l=Number(saved,"left"),t=Number(saved,"top"),w=Number(saved,"width"),h=Number(saved,"height");
            if(w>0 && h>0 && !Double.IsNaN(l) && !Double.IsNaN(t)){
                object unitsObj;
                bool isPx=saved.TryGetValue("units",out unitsObj) && String.Equals(unitsObj as string,"px",StringComparison.OrdinalIgnoreCase);
                if(!isPx){
                    double px=primaryScaleX>0?primaryScaleX:1,py=primaryScaleY>0?primaryScaleY:1;
                    l*=px;t*=py;w*=px;h*=py;
                }
                bounds=FitPhysical(new Rect(l,t,w,h),works,out targetWork,out targetScaleX,out targetScaleY);
            }
            maximized=saved.ContainsKey("maximized") && saved["maximized"] is bool && (bool)saved["maximized"];
            wide=saved.ContainsKey("wideInspector") && saved["wideInspector"] is bool && (bool)saved["wideInspector"];
            return bounds;
        }

        static WindowTrack Track(Window window)
        {
            var track=Tracks.GetOrCreateValue(window);
            if(!track.Hooked){
                track.Hooked=true;
                Action record=()=>{
                    if(track.Restoring || !window.IsLoaded || !window.IsVisible || window.WindowState!=WindowState.Normal)return;
                    var hwnd=new WindowInteropHelper(window).Handle;
                    if(hwnd==IntPtr.Zero || IsIconic(hwnd) || IsZoomed(hwnd))return;
                    NativeRect nr;
                    if(GetWindowRect(hwnd,out nr) && nr.Right>nr.Left && nr.Bottom>nr.Top)
                        track.NormalPixels=new Rect(nr.Left,nr.Top,nr.Right-nr.Left,nr.Bottom-nr.Top);
                };
                window.LocationChanged+=delegate{record();};
                window.SizeChanged+=delegate{record();};
                window.StateChanged+=delegate{record();};
            }
            return track;
        }

        static void ApplyPixelBounds(IntPtr hwnd,Rect r)
        {
            if(hwnd==IntPtr.Zero || r.IsEmpty || r.Width<=0 || r.Height<=0)return;
            const uint flags=0x0004|0x0010|0x0200; // SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOOWNERZORDER
            SetWindowPos(hwnd,IntPtr.Zero,(int)Math.Round(r.Left),(int)Math.Round(r.Top),
                Math.Max(1,(int)Math.Round(r.Width)),Math.Max(1,(int)Math.Round(r.Height)),flags);
        }

        internal static void Restore(Window window,string file,out bool wide)
        {
            wide=false;
            var works=WorkAreas();
            double primaryX,primaryY;PrimaryScale(out primaryX,out primaryY);
            Json saved=null;
            try{
                if(File.Exists(file))saved=new JavaScriptSerializer().DeserializeObject(File.ReadAllText(file)) as Json;
            }catch(Exception){/* A damaged file falls back to the default size. */}
            bool maximized;Rect targetWork;double targetX,targetY;
            Rect bounds=ResolveSavedBounds(saved,works,primaryX,primaryY,out maximized,out wide,out targetWork,out targetX,out targetY);
            var minDip=TargetMinimumDip(targetWork,targetX,targetY);
            window.MinWidth=minDip.Width;window.MinHeight=minDip.Height;
            var track=Track(window);
            track.NormalPixels=bounds;
            window.WindowStartupLocation=WindowStartupLocation.Manual;
            window.Left=bounds.Left/primaryX;window.Top=bounds.Top/primaryY;
            window.Width=bounds.Width/targetX;window.Height=bounds.Height/targetY;
            EventHandler onDpi=null;
            onDpi=delegate{
                if(track.Restoring){
                    var h=new WindowInteropHelper(window).Handle;
                    ApplyPixelBounds(h,bounds);
                }
            };
            window.DpiChanged+=(s,e)=>onDpi(s,e);
            window.SourceInitialized+=delegate{
                var hwnd=new WindowInteropHelper(window).Handle;
                if(hwnd==IntPtr.Zero)return;
                track.Restoring=true;
                try{
                    ApplyPixelBounds(hwnd,bounds);
                    ApplyPixelBounds(hwnd,bounds);
                }finally{track.Restoring=false;}
                if(maximized)window.WindowState=WindowState.Maximized;
            };
            if(maximized)window.WindowState=WindowState.Maximized;
        }

        static double Number(Json data,string key)
        {
            object v;
            if(!data.TryGetValue(key,out v) || v==null)return Double.NaN;
            try{return Convert.ToDouble(v,System.Globalization.CultureInfo.InvariantCulture);}catch(Exception){return Double.NaN;}
        }

        internal sealed class StudioUiState
        {
            internal bool ModeChosen;
            internal string LastMode="widgets",LastWidgetView="layout",LastQmlSelected="";
        }

        internal static StudioUiState ReadState(string file)
        {
            var state=new StudioUiState();
            try{
                if(!File.Exists(file))return state;
                var saved=new JavaScriptSerializer().DeserializeObject(File.ReadAllText(file)) as Json;
                if(saved==null)return state;
                state.ModeChosen=saved.ContainsKey("modeChosen") && saved["modeChosen"] is bool && (bool)saved["modeChosen"];
                string lm=Format.S(saved,"lastMode");
                if(lm=="qml" || lm=="widgets")state.LastMode=lm;
                string lv=Format.S(saved,"lastWidgetView");
                if(lv=="layout" || lv=="theme" || lv=="performance")state.LastWidgetView=lv;
                state.LastQmlSelected=Format.S(saved,"lastQmlSelected");
            }catch(Exception){}
            return state;
        }

        internal static void SaveState(string file,StudioUiState state)
        {
            if(state==null)return;
            try{
                Json data=null;
                if(File.Exists(file))try{data=new JavaScriptSerializer().DeserializeObject(File.ReadAllText(file)) as Json;}catch(Exception){}
                if(data==null)data=new Json();
                ApplyState(data,state);
                Directory.CreateDirectory(Path.GetDirectoryName(file));
                File.WriteAllText(file,new JavaScriptSerializer().Serialize(data),new System.Text.UTF8Encoding(false));
            }catch(Exception){}
        }

        static void ApplyState(Json data,StudioUiState state)
        {
            if(data==null || state==null)return;
            data["modeChosen"]=state.ModeChosen;
            data["lastMode"]=state.LastMode=="qml"?"qml":"widgets";
            data["lastWidgetView"]=state.LastWidgetView=="theme"||state.LastWidgetView=="performance"?state.LastWidgetView:"layout";
            if(!String.IsNullOrEmpty(state.LastQmlSelected))data["lastQmlSelected"]=state.LastQmlSelected;
            else data.Remove("lastQmlSelected");
        }

        internal static void Save(Window window,string file,bool wide,StudioUiState state=null)
        {
            try{
                Rect r=Rect.Empty;
                var hwnd=new WindowInteropHelper(window).Handle;
                if(hwnd!=IntPtr.Zero && window.WindowState==WindowState.Normal && !IsIconic(hwnd) && !IsZoomed(hwnd)){
                    NativeRect nr;
                    if(GetWindowRect(hwnd,out nr) && nr.Right>nr.Left && nr.Bottom>nr.Top)
                        r=new Rect(nr.Left,nr.Top,nr.Right-nr.Left,nr.Bottom-nr.Top);
                }
                WindowTrack track;
                if((r.IsEmpty || r.Width<=0) && Tracks.TryGetValue(window,out track) && !track.NormalPixels.IsEmpty)
                    r=track.NormalPixels;
                if(r.IsEmpty || r.Width<=0){
                    Rect dip=window.WindowState==WindowState.Normal?new Rect(window.Left,window.Top,window.ActualWidth>0?window.ActualWidth:window.Width,window.ActualHeight>0?window.ActualHeight:window.Height):window.RestoreBounds;
                    if(dip.IsEmpty || dip.Width<=0 || Double.IsInfinity(dip.Width))return;
                    double sx,sy;PrimaryScale(out sx,out sy);
                    r=new Rect(dip.Left*sx,dip.Top*sy,dip.Width*sx,dip.Height*sy);
                }
                if(r.IsEmpty || r.Width<=0 || Double.IsInfinity(r.Width))return;
                var preserved=state??ReadState(file);
                var data=new Json{{"left",Math.Round(r.Left)},{"top",Math.Round(r.Top)},{"width",Math.Round(r.Width)},{"height",Math.Round(r.Height)},
                    {"units","px"},{"maximized",window.WindowState==WindowState.Maximized},{"wideInspector",wide}};
                ApplyState(data,preserved);
                Directory.CreateDirectory(Path.GetDirectoryName(file));
                File.WriteAllText(file,new JavaScriptSerializer().Serialize(data),new System.Text.UTF8Encoding(false));
            }catch(Exception){/* Losing the window size is not worth an error at exit. */}
        }

        // Moves a restored or maximized window back onto a connected display.
        internal static void KeepOnScreen(Window window)
        {
            try{
                var works=WorkAreas();
                var track=Track(window);
                var hwnd=new WindowInteropHelper(window).Handle;
                if(hwnd==IntPtr.Zero){
                    var current=new Rect(window.Left,window.Top,window.ActualWidth>0?window.ActualWidth:window.Width,window.ActualHeight>0?window.ActualHeight:window.Height);
                    double sx,sy;ScaleForWork(works[0],out sx,out sy);
                    var minDip=TargetMinimumDip(works[0],sx,sy);
                    window.MinWidth=minDip.Width;window.MinHeight=minDip.Height;
                    var fitted=Fit(current,works,minDip);
                    if(fitted==current)return;
                    window.Left=fitted.Left;window.Top=fitted.Top;window.Width=fitted.Width;window.Height=fitted.Height;
                    return;
                }
                if(!track.NormalPixels.IsEmpty){
                    Rect normWork;double nsx,nsy;
                    track.NormalPixels=FitPhysical(track.NormalPixels,works,out normWork,out nsx,out nsy);
                }
                if(IsIconic(hwnd) || window.WindowState==WindowState.Minimized)return;
                NativeRect nr;
                if(!GetWindowRect(hwnd,out nr) || nr.Right<=nr.Left || nr.Bottom<=nr.Top)return;
                var px=new Rect(nr.Left,nr.Top,nr.Right-nr.Left,nr.Bottom-nr.Top);
                bool zoomed=window.WindowState==WindowState.Maximized || IsZoomed(hwnd);
                if(zoomed){
                    double overlap;
                    var targetWork=BestWorkArea(px,works,out overlap);
                    if(overlap<=0)targetWork=works[0];
                    double sx,sy;ScaleForWork(targetWork,out sx,out sy);
                    var minDip=TargetMinimumDip(targetWork,sx,sy);
                    window.MinWidth=minDip.Width;window.MinHeight=minDip.Height;
                    if(Math.Abs(px.Left-targetWork.Left)>.5 || Math.Abs(px.Top-targetWork.Top)>.5 ||
                       Math.Abs(px.Width-targetWork.Width)>.5 || Math.Abs(px.Height-targetWork.Height)>.5){
                        ApplyPixelBounds(hwnd,targetWork);
                    }
                    return;
                }
                Rect work;double wsx,wsy;
                var fit=FitPhysical(px,works,out work,out wsx,out wsy);
                var dip=TargetMinimumDip(work,wsx,wsy);
                window.MinWidth=dip.Width;window.MinHeight=dip.Height;
                track.NormalPixels=fit;
                if(Math.Abs(fit.Left-px.Left)>.5 || Math.Abs(fit.Top-px.Top)>.5 ||
                   Math.Abs(fit.Width-px.Width)>.5 || Math.Abs(fit.Height-px.Height)>.5){
                    track.Restoring=true;
                    try{
                        ApplyPixelBounds(hwnd,fit);
                        ApplyPixelBounds(hwnd,fit);
                    }finally{track.Restoring=false;}
                }
            }catch(Exception){}
        }
    }
}
