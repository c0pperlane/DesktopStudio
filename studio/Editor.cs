using System;
using System.IO;
using System.Linq;
using System.Diagnostics;
using System.Collections.Generic;
using System.Windows;
using System.Windows.Input;
using System.Windows.Controls;
using System.Windows.Media;
using System.Windows.Threading;
using Microsoft.Win32;
using Json = System.Collections.Generic.Dictionary<string, object>;
using Forms = System.Windows.Forms;

namespace DesktopStudio
{
    internal sealed partial class Editor
    {
        readonly Window window;
        readonly string path, backup;
        readonly bool test;
        readonly List<string> history=new List<string>();
        Json layout;
        string mode="layout", diskText=null, status="";
        FileSystemWatcher watch;
        DispatcherTimer reloadTimer,clockTimer;
        Forms.Screen[] monitors;
        private bool building;
        readonly List<Tuple<string,int,int,double>> displaySizes=new List<Tuple<string,int,int,double>>();
        readonly List<int> displayOrdinals=new List<int>();
        readonly Dictionary<string,PreviewDisplayAreas> displayAreas=new Dictionary<string,PreviewDisplayAreas>(StringComparer.OrdinalIgnoreCase);
        readonly Dictionary<string,MonitorContact> displaySides=new Dictionary<string,MonitorContact>(StringComparer.OrdinalIgnoreCase);
        readonly Action<int> publishInspectorDemand;
        System.Windows.Interop.HwndSource displaySource;
        System.Windows.Interop.HwndSourceHook displayHook;
        bool displayRefreshQueued,displayRefreshKeepOnScreen;
        readonly bool autoStartLaunch,launchedWithSelect;
        internal Window ActiveWindow{get{return live!=null && live.Window!=null?live.Window:window;}}
        internal IntPtr ActiveWindowHandle{get{return new System.Windows.Interop.WindowInteropHelper(ActiveWindow).Handle;}}
        internal Editor(Window window,string profile,bool test,Action<int> publishInspectorDemand=null,bool autoStart=false,bool hasSelectArg=false)
        {
            this.window=window;this.path=profile;this.backup=profile+".lastgood";this.test=test;
            this.autoStartLaunch=autoStart;this.launchedWithSelect=hasSelectArg;
            editorMaterial=new SurfaceMaterial(window,()=>EditorChrome.Contour(window),ApplyEditorMaterial);
            this.publishInspectorDemand=publishInspectorDemand;
            layout=Format.Preset(Format.Presets[0]);
            LoadInitial();
            LoadMonitors();
            RegisterDisplays();
            Get<ComboBox>("Displays").SelectionChanged+=delegate{if(!building){RefreshPreviewTaskCount();Refresh();}};
            Get<TextBox>("Filter").TextChanged+=delegate{Library();};
            // Views, header actions, runtime status, help, welcome and the responsive columns: EditorShell.cs.
            HookShell();
            Get<Grid>("CanvasSpace").SizeChanged+=delegate{Paint();};
            Get<Canvas>("PreviewCanvas").PreviewKeyDown+=CanvasKey;
            var pc=Get<Canvas>("PreviewCanvas");
            System.Windows.Automation.AutomationProperties.SetHelpText(pc,"Drag on empty space to select widgets. Ctrl-click to toggle a widget. Shift-click to add it. Drag a selected widget’s corner to resize. Hold Alt to move or resize freely. Hold Shift during a move to stay on the desktop. Hold Ctrl while dropping a bar widget onto another to combine them.");
            pc.ToolTip="Drag to box-select · Ctrl-click to toggle · Shift-click to add\nDrag the corner to resize · Alt to move or resize freely · Shift to stay on desktop\nHold Ctrl while dropping a bar widget onto another to combine them";
            pc.PreviewMouseLeftButtonDown+=BeginDrag;
            pc.PreviewMouseMove+=DragMove;
            pc.MouseLeave+=delegate{ShowPointedItem(pc,null);};
            pc.PreviewMouseLeftButtonUp+=EndDrag;
            pc.LostMouseCapture+=delegate{CancelPreviewDrag();};
            window.Deactivated+=delegate{CancelPreviewDrag();};
            pc.DragOver+=delegate(object sender,DragEventArgs e){e.Effects=e.Data.GetDataPresent("DesktopStudio.WidgetType")?DragDropEffects.Copy:DragDropEffects.None;e.Handled=true;};
            pc.Drop+=delegate(object sender,DragEventArgs e){if(e.Data.GetDataPresent("DesktopStudio.WidgetType")){e.Handled=true;var pt=e.GetPosition(pc);AddAt((string)e.Data.GetData("DesktopStudio.WidgetType"),pt);}};
            window.PreviewKeyDown+=delegate(object sender,KeyEventArgs e){
                if(drag!=null||marquee!=null){
                    if(e.Key==Key.Escape)CancelPreviewDrag();else UpdateGuideModifier(e);
                    e.Handled=true;return;
                }
                if(Shortcut(e.Key==Key.System?e.SystemKey:e.Key,Keyboard.Modifiers,Keyboard.FocusedElement))e.Handled=true;
            };
            window.PreviewKeyUp+=delegate(object sender,KeyEventArgs e){if(drag!=null && UpdateGuideModifier(e))e.Handled=true;};
            window.Closed+=delegate{
                if(clockTimer!=null)clockTimer.Stop();if(watch!=null)watch.Dispose();if(reloadTimer!=null)reloadTimer.Stop();StopMediaWatch();
                if(displaySource!=null && !displaySource.IsDisposed && displayHook!=null)displaySource.RemoveHook(displayHook);
                displaySource=null;
                if(!test){SystemEvents.DisplaySettingsChanged-=DisplayChanged;SystemEvents.UserPreferenceChanged-=WorkAreaChanged;}
            };
            HookNavigation();
            InstallAccessibility();
            Library();Refresh();
            // App themes are on by default: bring Discord and Spotify in line with the palette at start.
            SyncAppThemes();
            if(!test){Watch();SystemEvents.DisplaySettingsChanged+=DisplayChanged;SystemEvents.UserPreferenceChanged+=WorkAreaChanged;
                window.DpiChanged+=delegate{QueueDisplayRefresh(false);};
                displayHook=(IntPtr hwnd,int msg,IntPtr wp,IntPtr lp,ref bool handled)=>{
                    if(msg==0x007E)QueueDisplayRefresh(true); // WM_DISPLAYCHANGE
                    return IntPtr.Zero;
                };
                Action attachDisplayHook=()=>{
                    var hwnd=new System.Windows.Interop.WindowInteropHelper(window).Handle;
                    if(hwnd!=IntPtr.Zero && displaySource==null){
                        displaySource=System.Windows.Interop.HwndSource.FromHwnd(hwnd);
                        if(displaySource!=null)displaySource.AddHook(displayHook);
                    }
                };
                if(new System.Windows.Interop.WindowInteropHelper(window).Handle!=IntPtr.Zero)attachDisplayHook();
                else window.SourceInitialized+=delegate{attachDisplayHook();};
                window.Loaded+=StartDockOnLoad;
                clockTimer=new DispatcherTimer();clockTimer.Tick+=delegate{RefreshClockPreviews();};
                window.IsVisibleChanged+=delegate{
                    SyncInspectorDemand();
                    RefreshClockPreviews();
                    if(!window.IsVisible){StopMediaWatch();inventoryRequested=false;}
                    else {
                        if(MediaSelected)Refresh();
                        LoadPreviewInventory(Format.Each(layout).Where(w=>DisplayOf(w)==MonitorIndex && Format.B(w,"enabled",true)));
                    }
                };
                window.StateChanged+=delegate{RefreshClockPreviews();};
                window.Activated+=delegate{SyncInspectorDemand();if(RefreshPreviewTaskCount())Paint();};
                window.Deactivated+=delegate{SyncInspectorDemand();};
            }
        }
        void StartDockOnLoad(object sender,RoutedEventArgs e)
        {
            window.Loaded-=StartDockOnLoad;
            if(!modeSwitcherOpen && mode!="qml")StartReplacementDock();
        }
        void StartReplacementDock()
        {
            // A new profile waits for the welcome choice before the dock takes over the taskbar.
            if(!test && diskText!=null && !WelcomeNeeded && Format.StartsReplacementDock(layout)){
                StartTool("Runtime.exe","--profile "+Q(path),"Starting the replacement dock.");
                ExpectRuntime();
            }
        }
        void RefreshClockPreviews()
        {
            if(clockTimer==null)return;
            clockTimer.Stop();
            if(!window.IsVisible||window.WindowState==WindowState.Minimized)return;
            var list=Get<Canvas>("PreviewCanvas").Children.OfType<WidgetArt>().Where(x=>x.ShowsTime).ToList();
            var detail=Get<Viewbox>("DetailHost").Child;
            var single=detail as WidgetArt;
            if(single!=null&&single.ShowsTime)list.Add(single);
            var strip=detail as StackPanel;
            if(strip!=null)list.AddRange(strip.Children.OfType<Viewbox>().Select(v=>v.Child).OfType<WidgetArt>().Where(art=>art.ShowsTime));
            if(list.Count==0)return;
            var now=DateTime.Now;foreach(var art in list)art.UpdateTime(now);
            clockTimer.Interval=TimeSpan.FromMilliseconds(60000-now.Second*1000-now.Millisecond+15);
            clockTimer.Start();
        }
        [System.Runtime.InteropServices.DllImport("user32.dll")] static extern IntPtr MonitorFromPoint(System.Drawing.Point pt,uint flags);
        [System.Runtime.InteropServices.DllImport("shcore.dll")] static extern int GetDpiForMonitor(IntPtr h,int type,out uint x,out uint y);
        void LoadMonitors()
        {
            try{monitors=Forms.Screen.AllScreens.OrderByDescending(s=>s.Primary).ThenBy(s=>s.DeviceName,StringComparer.Ordinal).ToArray();}
            catch{monitors=new Forms.Screen[0];}
        }
        void QueueDisplayRefresh(bool keepOnScreen)
        {
            if(test)return;
            if(keepOnScreen)displayRefreshKeepOnScreen=true;
            if(displayRefreshQueued)return;
            displayRefreshQueued=true;
            window.Dispatcher.BeginInvoke((Action)delegate{
                bool keep=displayRefreshKeepOnScreen;
                displayRefreshQueued=false;displayRefreshKeepOnScreen=false;
                RefreshDisplays(keep);
            });
        }
        void RefreshDisplays(bool keepOnScreen=false)
        {
            ContentResizeMetrics.Invalidate();inventoryRequested=false;
            LoadMonitors();RegisterDisplays();
            if(keepOnScreen && !test)EditorPlacement.KeepOnScreen(window);
            Refresh();
        }
        void RegisterDisplays()
        {
            bool previousBuilding=building;building=true;
            var selector=Get<ComboBox>("Displays");int old=Math.Max(0,selector.SelectedIndex);
            string oldDevice=old<displaySizes.Count?displaySizes[old].Item1:"";
            displaySizes.Clear();displayOrdinals.Clear();displaySides.Clear();displayAreas.Clear();selector.Items.Clear();
            islandCenterOffset=0;islandTopOffset=0;
            foreach(var s in monitors){
                uint dx=96,dy=96;
                try { uint x,y; if(GetDpiForMonitor(MonitorFromPoint(new System.Drawing.Point(s.Bounds.Left+1,s.Bounds.Top+1),2),0,out x,out y)==0 && x>0&&y>0){dx=x;dy=y;} }catch(EntryPointNotFoundException){}catch(DllNotFoundException){}
                var work=MonitorWorkArea.BeforeStudio(s);
                displayAreas[s.DeviceName]=new PreviewDisplayAreas(s.Bounds,work,s.WorkingArea,dx,dy);
                displaySides[s.DeviceName]=MonitorWorkArea.Contact(s,work,dx);
                if(s.Primary){
                    islandCenterOffset=(s.Bounds.Left-work.Left+(s.Bounds.Width-work.Width)*.5)*96.0/dx;
                    islandTopOffset=(s.Bounds.Top-work.Top)*96.0/dy;
                }
                displayOrdinals.Add(displaySizes.Count);
                displaySizes.Add(Tuple.Create(s.DeviceName,Math.Max(1,(int)Math.Round(work.Width*96.0/dx,MidpointRounding.AwayFromZero)),
                    Math.Max(1,(int)Math.Round(work.Height*96.0/dy,MidpointRounding.AwayFromZero)),dx/96.0));
            }
            if(displaySizes.Count==0){displayOrdinals.Add(0);displaySizes.Add(Tuple.Create("Display",1920,1080,1.0));}
            int connected=displaySizes.Count;
            var unplugged=new SortedSet<int>();
            foreach(var w in Format.Each(layout)){
                if(IsAllDisplays(w))continue;
                string device=Format.S(w,"monitorDevice");int ordinal=Format.N(w,"monitor",0);
                // Same rule as the runtime's onDisplay: a device name no connected display uses any more
                // (Windows renumbered its displays) falls back to the widget's display number.
                if(device.Length>0&&displaySizes.Take(connected).Any(s=>String.Equals(s.Item1,device,StringComparison.OrdinalIgnoreCase)))continue;
                if(ordinal>=connected)unplugged.Add(ordinal);
            }
            foreach(int ordinal in unplugged){
                displayOrdinals.Add(ordinal);
                displaySizes.Add(Tuple.Create("Stored display "+(ordinal+1),1920,1080,1.0));
            }
            for(int i=0;i<displaySizes.Count;i++){
                if(i<connected){
                    string label="Display "+(i+1)+(i==0?" · Primary":"");
                    if(i<monitors.Length){
                        var b=monitors[i].Bounds;
                        int pct=(int)Math.Round(displaySizes[i].Item4*100);
                        label+=" · "+b.Width+"×"+b.Height+" · "+pct+"%";
                    }
                    selector.Items.Add(label);
                }else{
                    selector.Items.Add("Display "+(displayOrdinals[i]+1)+" · Unplugged");
                }
            }
            int restore=displaySizes.FindIndex(s=>String.Equals(s.Item1,oldDevice,StringComparison.OrdinalIgnoreCase));
            selector.SelectedIndex=restore>=0?restore:Math.Min(old,displaySizes.Count-1);
            building=previousBuilding;
        }
        void DisplayChanged(object o,EventArgs e){QueueDisplayRefresh(true);}
        void WorkAreaChanged(object sender,UserPreferenceChangedEventArgs e)
        {
            if(e.Category!=UserPreferenceCategory.Desktop)return;
            window.Dispatcher.BeginInvoke((Action)delegate{
                var previousCount=monitors==null?0:monitors.Length;
                LoadMonitors();
                if(monitors.Length!=previousCount){RefreshDisplays(true);return;}
                foreach(var screen in monitors){
                    PreviewDisplayAreas saved;
                    if(!displayAreas.TryGetValue(screen.DeviceName,out saved) || saved.WorkPixels!=screen.WorkingArea){
                        RegisterDisplays();
                        if(!test)EditorPlacement.KeepOnScreen(window);
                        Refresh();
                        return;
                    }
                }
            });
        }
        int MonitorIndex {get{return Math.Max(0,Get<ComboBox>("Displays").SelectedIndex);}}
        static bool IsAllDisplays(Json widget){return String.Equals(Format.S(widget,"monitor"),"all",StringComparison.OrdinalIgnoreCase);}
        int DisplayOf(Json widget){
            if(IsAllDisplays(widget))return MonitorIndex;
            string device=Format.S(widget,"monitorDevice");
            int connected=monitors!=null&&monitors.Length>0?Math.Min(monitors.Length,displaySizes.Count):displaySizes.Count;
            // A connected device name wins; otherwise the display number (see RegisterDisplays).
            if(device.Length>0){int i=displaySizes.FindIndex(0,connected,s=>String.Equals(s.Item1,device,StringComparison.OrdinalIgnoreCase));if(i>=0)return i;}
            int ordinal=Math.Max(0,Format.N(widget,"monitor",0));
            if(ordinal<connected)return ordinal;
            int mapped=displayOrdinals.IndexOf(ordinal);
            return mapped>=0?mapped:ordinal;
        }
        int DisplayChoiceOf(Json widget){return IsAllDisplays(widget)?displaySizes.Count:DisplayOf(widget);}
        void SetDisplay(Json widget,int i)
        {
            int ordinal=i>=0&&i<displayOrdinals.Count?displayOrdinals[i]:i;
            widget["monitor"]=ordinal;
            string name=i>=0&&i<displaySizes.Count?displaySizes[i].Item1:"";
            if(name.StartsWith(@"\\.\",StringComparison.Ordinal))widget["monitorDevice"]=name;
            else widget.Remove("monitorDevice");
        }
        void SetDisplayAll(Json widget)
        {
            widget["monitor"]="all";
            widget.Remove("monitorDevice");
        }
        void SelectPreviewDisplay(int index)
        {
            var displays=Get<ComboBox>("Displays");
            if(displays==null || index<0 || index>=displays.Items.Count || displays.SelectedIndex==index)return;
            bool was=building;building=true;
            try{displays.SelectedIndex=index;}finally{building=was;}
            RefreshPreviewTaskCount();
            if(live!=null && !live.Ended)live.RequestSwitchMonitor(index);
        }
        // While live edit is open its full-size canvas is the preview (LiveEditor.cs).
        T Get<T>(string name) where T:FrameworkElement{if(live!=null && name=="PreviewCanvas")return (T)(FrameworkElement)live.Canvas;return (T)window.FindName(name);}
        Json Choice {get{return selectedIds.Count==1?Format.Each(layout).FirstOrDefault(w=>selectedIds.Contains(Format.S(w,"id"))):null;}}
        static Brush Brush(string hex){return Palette.Get(hex);}
        static string Q(string text){return "\""+text.Replace("\"","")+"\"";}
        void LoadInitial()
        {
            try{if(File.Exists(path)){diskText=ReadProfileText(path);layout=Format.Parse(diskText);GpuSettings.SyncSidecar(path,layout,test);DesktopSwitchSettings.SyncSidecar(path,layout);status="Layout loaded.";return;}
                firstRun=true;
                if(!test){Save();}status=Format.S(layout,"name")+" is ready to edit.";
            }catch(Exception ex){
                // The recovery copy is only a stand-in: diskText stays unset, so the real file is loaded
                // as soon as it can be read (Watch, window activation) instead of the stale copy lingering.
                diskText=null;recovering=true;
                try{layout=Format.Parse(Format.ReadShared(backup));}catch{layout=Format.Preset(Format.Presets[0]);}
                status="Opened the recovery layout. "+ex.GetBaseException().Message;
            }
        }
        bool Save()
        {
            try{string text=Format.JsonText(layout);Format.Write(path,text);diskText=text;Format.Write(backup,text);GpuSettings.SyncSidecar(path,layout,test);DesktopSwitchSettings.SyncSidecar(path,layout);return true;}
            catch(Exception e){NoteError("Could not save. "+e.GetBaseException().Message);return false;}
        }
        void Watch()
        {
            try{
                var dir=Path.GetDirectoryName(path);Directory.CreateDirectory(dir);
                reloadTimer=new DispatcherTimer{Interval=TimeSpan.FromMilliseconds(250)};
                int retries=0;reloadTimer.Tick+=delegate{reloadTimer.Stop();try{Reload();retries=0;recovering=false;}catch(IOException){if(++retries<=5)reloadTimer.Start();else Note("The layout file is busy. The next edit will be checked again.");}
                    // A half-written file from another writer parses as invalid JSON: look again shortly before giving up.
                    catch(ArgumentException e){if(++retries<=4)reloadTimer.Start();else NoteError("Kept the current layout. "+e.GetBaseException().Message);}
                    catch(FormatException e){if(++retries<=4)reloadTimer.Start();else NoteError("Kept the current layout. "+e.GetBaseException().Message);}
                    catch(Exception e){NoteError("Kept the current layout. "+e.GetBaseException().Message);}};
                Action later=()=>window.Dispatcher.BeginInvoke((Action)delegate{retries=0;reloadTimer.Stop();reloadTimer.Start();});
                watch=new FileSystemWatcher(dir,Path.GetFileName(path));
                watch.NotifyFilter=NotifyFilters.LastWrite|NotifyFilters.Size|NotifyFilters.FileName;
                watch.Changed+=delegate{later();};watch.Created+=delegate{later();};watch.Renamed+=delegate{later();};
                // A full change buffer drops events: compare with the file instead of trusting the last one seen.
                watch.Error+=delegate{later();};
                watch.EnableRaisingEvents=true;
                if(recovering)later();
            }catch(Exception e){Note("File watching is unavailable. "+e.GetBaseException().Message);}
        }
        void Reload()
        {
            if(!File.Exists(path))return;
            string raw=Format.ReadShared(path);if(raw==diskText)return;
            var next=Format.Parse(raw); Push(); layout=next;diskText=raw;
            try{Format.Write(backup,Format.JsonText(next));}catch(IOException){}
            GpuSettings.SyncSidecar(path,layout,test);
            DesktopSwitchSettings.SyncSidecar(path,layout);
            Refresh();Note("Reloaded the layout from disk.");
        }
        void Push(){Remember(Format.JsonText(layout),"Reloaded the layout from disk.");coalesceKey=null;}
        void Change(Action edit,string message){Change(edit,message,null);}
        // Edits with the same coalesce key in quick succession (arrow-key nudges) share one undo step.
        void Change(Action edit,string message,string coalesce)
        {
            string before=Format.JsonText(layout);
            try{
                if(!test && File.Exists(path) && Format.ReadShared(path)!=diskText) {
                    try{Reload();Note("Loaded an external edit. Apply your change to this version.");return;}
                    catch(FormatException){/* keep the last valid model and repair the file on explicit edit */}
                    catch(ArgumentException){}
                    catch(InvalidOperationException){}
                }
                edit();Format.Parse(Format.JsonText(layout));
                if(before==Format.JsonText(layout)){Refresh();return;}
                if(!Save()){layout=Format.Parse(before);Refresh();return;}
                bool merge=coalesce!=null && coalesce==coalesceKey && DateTime.UtcNow<coalesceUntil && history.Count>0;
                if(merge)future.Clear();else Remember(before,message);
                coalesceKey=coalesce;coalesceUntil=DateTime.UtcNow.AddMilliseconds(1200);
                Refresh();Note(message);
                SyncDynamicWallpaper();SyncAppThemes();
            }catch(Exception e){layout=Format.Parse(before);Refresh();NoteError(e.GetBaseException().Message);}
        }
        void Undo()
        {
            if(history.Count==0)return;
            string label=UndoLabel,previous=history[history.Count-1],currentText=Format.JsonText(layout);var current=layout;
            layout=Format.Parse(previous);if(!Save()){layout=current;return;}
            history.RemoveAt(history.Count-1);if(historyNotes.Count>history.Count)historyNotes.RemoveAt(historyNotes.Count-1);
            future.Add(Tuple.Create(currentText,label));coalesceKey=null;
            Refresh();Note("Undid: "+label+".");SyncDynamicWallpaper();SyncAppThemes();
        }
        Json NewWidget(string type)
        {
            Json w=Format.Widget(type,"desktop","left",type=="clock"?352:type=="cores"?280:208,type=="clock"?152:type=="cores"?148:88,32,88);
            if(Format.S(w,"type")=="launcher"){w["surface"]="dock";w["width"]=96;w["height"]=36;}
            if(type=="notifications" || type=="brightness"){w["surface"]="dock";w["group"]="right";w["width"]=44;w["height"]=36;}
            if(type=="startMenu"){w["surface"]="dock";w["group"]="left";w["width"]=82;w["height"]=36;}
            if(type=="systemArea"){w["surface"]="dock";w["group"]="right";w["width"]=240;w["height"]=36;}
            // Two laptop fans side by side, each with its label and RPM.
            if(type=="fans"){w["width"]=260;w["height"]=120;}
            if(type=="bluetooth" || type=="wifi" || type=="microphone" || type=="vpn" || type=="privacy" || type=="lockKeys"){w["surface"]="dock";w["group"]="right";w["width"]=120;w["height"]=36;}
            w["widthMode"]=w["heightMode"]=w["barWidthMode"]=w["barHeightMode"]="content";
            if(type=="tasks")Format.FillBarLength(w,layout);
            BarThickness.Apply(w,layout);
            return w;
        }
        void AddAt(string type,Point? pt)
        {
            Json w=NewWidget(type);
            SetDisplay(w,MonitorIndex);
            selected=Format.S(w,"id");mode="layout";
            Change(delegate{
                Format.Widgets(layout).Add(w);
                if(pt.HasValue)PlaceNewWidget(w,pt.Value);
            },"Added "+Format.Label(type)+".");
        }
        void Refresh()
        {
            if(building)return;building=true;
            // Keyboard focus survives the inspector rebuild below.
            var focus=FocusMemory.Capture(Side);
            try {
                ApplyEditorMaterial();
                RegisterDisplays();
                PruneSelection();
                Get<TextBlock>("LayoutName").Text=Format.S(layout,"name");
                string accent=Format.S(Format.EffectiveTheme(layout,null),"accent");
                // Runtime chip and start button, undo/redo labels, view selection, columns: EditorShell.cs.
                PaintHeader(accent);
                if(mode!="qml"){
                    foreach(string tab in new[]{"LayoutTab","ThemeTab","PerfTab"}) {
                        bool current=tab==(mode=="theme"?"ThemeTab":mode=="performance"?"PerfTab":"LayoutTab");
                        // The accent is the user's; it is lightened or darkened until the label reads at 4.5:1.
                        string fill=current?Palette.TintHex("#262626",accent,.17):"#202020";
                        // Control: the view tabs may be buttons or radio buttons.
                        var b=Get<Control>(tab);b.Background=Brush(fill);b.Foreground=current?Brush(ReadableAccent(accent,fill,Wcag.Text)):Brush("#C5C5C5");b.BorderThickness=new Thickness(0);
                        b.FontWeight=current?FontWeights.SemiBold:FontWeights.Normal;
                        if(!(b is System.Windows.Controls.Primitives.ToggleButton))
                            System.Windows.Automation.AutomationProperties.SetName(b,Convert.ToString(((ContentControl)b).Content)+(current?", selected":""));
                    }
                    SyncMediaWatch();Placed(accent);Inspector();ApplySettingsFilter();Paint();RefreshClockPreviews();RenderStatus();
                }else{
                    StopMediaWatch();PaintQmlWorkspace(accent);Inspector();ApplySettingsFilter();RenderStatus();
                }
                TextScale.ApplyTree(window);
                FitPlacedHeader();
            }finally{building=false;}
            FocusMemory.Restore(Side,focus);
        }
        void Choose(string id)
        {
            selected=id;mode="layout";Refresh();
        }
        void Library()
        {
            var panel=Get<StackPanel>("Library");panel.Children.Clear();string group="";
            string term=Get<TextBox>("Filter").Text.Trim();
            Get<TextBox>("Filter").ToolTip=String.IsNullOrEmpty(term)?"Filter widgets by name":"Clear to show all widgets";
            var sort=Get<Button>("LibrarySort");
            sort.ToolTip=librarySort==0?"Sorted by group. Click for A to Z.":"Sorted A to Z. Click to group by category.";
            System.Windows.Automation.AutomationProperties.SetName(sort,"Sort widget library, now "+(librarySort==0?"by group":"A to Z"));
            foreach(int i in LibraryOrder()){
                string type=Format.Items[i,0],label=Format.Items[i,1],section=Format.Items[i,2];
                if(label.IndexOf(term,StringComparison.OrdinalIgnoreCase)<0 && section.IndexOf(term,StringComparison.OrdinalIgnoreCase)<0)continue;
                if(librarySort==0 && section!=group){group=section;var h=Text(section,11.5,true);h.Foreground=Brush("#B0B0B0");h.Margin=new Thickness(8,12,0,5);panel.Children.Add(h);}
                var row=new Grid();row.ColumnDefinitions.Add(new ColumnDefinition{Width=new GridLength(24)});row.ColumnDefinitions.Add(new ColumnDefinition());row.ColumnDefinitions.Add(new ColumnDefinition{Width=new GridLength(18)});
                string glyph=Icon(type);
                var symbol=Text(glyph,14,false);symbol.Foreground=Brush("#C5C5C5");symbol.FontFamily=StudioIcons.Font;row.Children.Add(symbol);
                var l=Text(label,13,false);Grid.SetColumn(l,1);row.Children.Add(l);
                var plus=Text("+",15,false);plus.Foreground=Brush("#909090");plus.HorizontalAlignment=HorizontalAlignment.Center;Grid.SetColumn(plus,2);row.Children.Add(plus);
                var b=new Button{Content=row,Padding=new Thickness(8,5,6,5),Margin=new Thickness(0,0,0,4),BorderThickness=new Thickness(0),Background=Brush("#1A1A1A"),HorizontalContentAlignment=HorizontalAlignment.Stretch,ToolTip="Add "+label+", drag it to the monitor, or drag it out onto the desktop"};
                System.Windows.Automation.AutomationProperties.SetName(b,"Add "+label);
                b.Click+=delegate{AddAt(type,null);};
                LibraryGesture.Attach(b,type,AddOnDesktop,LibraryHooks);
                panel.Children.Add(b);
            }
            if(panel.Children.Count==0)panel.Children.Add(Text("No matching widgets",13,false));
        }
        internal static string Icon(string t) {
            switch(t){
                case "clock":return "\uE823";case "date":return "\uE787";case "activeWindow":case "tasks":return "\uE737";
                case "launcher":return "\uE80F";case "startMenu":return "\uE71D";case "notifications":return "\uEA8F";case "brightness":return "\uE706";case "spacer":return "\uE76B";case "system":case "gpu":return "\uE7F4";
                case "cores":case "cpu":return "\uE950";case "memory":return "\uE964";case "disk":return "\uEDA2";
                case "network":return "\uE701";case "battery":return "\uE83F";case "batteryRate":return "\uE945";case "fans":return "\uE9CA";
                case "mediaProgress":return "\uE916";
                case "bluetooth":return "\uE702";case "wifi":return "\uE701";case "microphone":return "\uE720";case "vpn":return "\uE705";case "privacy":return "\uE722";case "lockKeys":return "\uE765";case "storage":return "\uEDA2";case "systemArea":return "\uE7F4";case "nowPlaying":return "\uE8D6";
                case "note":return "\uE70B";case "tray":return "\uE74A";case "uptime":return "\uE917";case "lyrics":return "\uE8D2";case "visualizer":return "\uE9D9";case "volume":return "\uE767";default:return "\uECA5";}
        }
        static TextBlock Text(string s,double size,bool bold)
        {
            return new TextBlock{Text=s,FontSize=size,FontWeight=bold?FontWeights.SemiBold:FontWeights.Normal,VerticalAlignment=VerticalAlignment.Center,TextTrimming=TextTrimming.CharacterEllipsis};
        }
        void Placed(string accent)
        {
            var list=Get<WrapPanel>("Placed");list.Children.Clear();
            var widgets=Format.Each(layout).Where(w=>DisplayOf(w)==MonitorIndex).ToArray();
            Get<TextBlock>("PlacedCount").Text=widgets.Length.ToString();
            Get<Button>("PlacedSort").Content=PlacedSorts[placedSort];
            // Two clocks read "Clock · Top bar" and "Clock · Desktop", so repeated names can be told apart.
            var repeated=new HashSet<string>(widgets.GroupBy(w=>Format.Label(Format.S(w,"type"))).Where(g=>g.Count()>1).Select(g=>g.Key));
            foreach(Json w in PlacedOrder(widgets)){
                string id=Format.S(w,"id"),surface=Format.S(w,"surface");
                string chipText=Format.Label(Format.S(w,"type"));
                int surfaceIndex=Array.IndexOf(Format.Surfaces,surface);
                if(repeated.Contains(chipText) && surfaceIndex>=0)chipText+=" · "+Format.SurfaceNames[surfaceIndex];
                // Selection and disabled state are shown by weight, border width and italics as well as colour.
                bool chosen=selectedIds.Contains(id),enabled=Format.B(w,"enabled",true);
                string fill=chosen?Palette.TintHex("#262626",accent,.22):"#282828";
                var b=new Button{Content=chipText,FontSize=12,Margin=new Thickness(0,2,4,3),Padding=new Thickness(7,3,7,3),
                    Tag=id,Background=Brush(fill),BorderBrush=chosen?Brush(ReadableAccent(accent,fill,Wcag.NonText)):Brush("#6E6E6E"),
                    BorderThickness=new Thickness(chosen?2:1),FontWeight=chosen?FontWeights.SemiBold:FontWeights.Normal,
                    FontStyle=enabled?FontStyles.Normal:FontStyles.Italic,Opacity=enabled?1:.7,
                    ToolTip=Format.SurfaceNames[Array.IndexOf(Format.Surfaces,surface)]+(enabled?"":" · Disabled")};
                System.Windows.Automation.AutomationProperties.SetName(b,DescribeWidget(w));
                System.Windows.Automation.AutomationProperties.SetItemStatus(b,chosen?"Selected":"");
                System.Windows.Automation.AutomationProperties.SetHelpText(b,(chosen?"Selected. ":"")+"Ctrl-click to toggle. Shift-click to add.");
                b.Click+=delegate{
                    bool hadFocus=b.IsKeyboardFocusWithin;
                    SelectClickedWidget(id,Keyboard.Modifiers);
                    if(hadFocus){var replacement=list.Children.OfType<Button>().FirstOrDefault(chip=>Equals(chip.Tag,id));if(replacement!=null)replacement.Focus();}
                };
                list.Children.Add(b);
            }
        }
        void StartTool(string exe,string args,string message)
        {
            // Self-tests and renders never start real tools: a development Runtime.exe would take over
            // (and then stop) the installed desktop the user is working on.
            if(test){Note(message);return;}
            try{string tool=Path.Combine(AppDomain.CurrentDomain.BaseDirectory,exe);if(!File.Exists(tool))throw new FileNotFoundException(exe+" is missing from this installation.");
                var proc=Process.Start(new ProcessStartInfo(tool,args){UseShellExecute=false,CreateNoWindow=true,WorkingDirectory=AppDomain.CurrentDomain.BaseDirectory});if(proc!=null)proc.Dispose();Note(message);}
            catch(Exception e){NoteError(e.GetBaseException().Message);}
        }
        internal void TestEditing()
        {
            string initial=Format.JsonText(layout);
            LibraryGesture.Test();
            AddAt("cpu",null);if(Format.Each(layout).Count()!=Format.Each(Format.Parse(initial)).Count()+1)throw new Exception("Add failed");
            var current=Choice;Change(()=>current["surface"]="dock","test move");
            if(Format.S(Choice,"surface")!="dock")throw new Exception("Move failed");
            Undo();if(Format.S(Choice,"surface")!="desktop")throw new Exception("Undo move failed");
            Undo();if(Format.JsonText(layout)!=initial)throw new Exception("Undo add failed");
            string original=File.ReadAllText(path);File.WriteAllText(path,"{}");try{Reload();throw new Exception("Invalid external text was accepted");}catch(FormatException){}
            if(Format.JsonText(layout)!=initial)throw new Exception("External invalid edit lost active model");
            var external=Format.Parse(original);external["name"]="External";File.WriteAllText(path,Format.JsonText(external));Reload();
            if(Format.S(layout,"name")!="External")throw new Exception("External reload failed");
            AddAt("visualizer",null);
            Side.Children.OfType<ComboBox>().Single(c=>System.Windows.Automation.AutomationProperties.GetName(c)=="Display style").SelectedIndex=1;
            Side.Children.OfType<ComboBox>().Single(c=>System.Windows.Automation.AutomationProperties.GetName(c)=="Animation frame cap").SelectedIndex=1;
            if(Format.S(Choice,"visualizerMode")!="waveform"||Format.N(layout,"visualizerFps",0)!=60)throw new Exception("Visualizer controls failed");
            Directory.CreateDirectory(MediaFolder);
            try{
                var track=new Json{{"title","Song A"},{"artist","Artist A"},{"source","Player"},{"sources",new[]{"Player"}}};
                var serializer=new System.Web.Script.Serialization.JavaScriptSerializer();
                File.WriteAllText(Path.Combine(MediaFolder,"state.json"),serializer.Serialize(track));
                mediaState=ReadState();AddAt("lyrics",null);
                Side.Children.OfType<ComboBox>().Single(c=>System.Windows.Automation.AutomationProperties.GetName(c)=="Preferred player").SelectedIndex=1;
                if(Format.S(layout,"mediaSource")!="Player")throw new Exception("Player selection failed");
                SendMedia("offset","250",track);string command=File.ReadAllText(Path.Combine(MediaFolder,"command.json"));
                Json msg=serializer.DeserializeObject(command) as Json;if(Format.S(msg,"action")!="offset"||Format.S(msg,"expectedTitle")!="Song A")throw new Exception("Guarded lyric command failed");
                track["title"]="Song B";File.WriteAllText(Path.Combine(MediaFolder,"state.json"),serializer.Serialize(track));SendMedia("offset","450",mediaState);
                if(command!=File.ReadAllText(Path.Combine(MediaFolder,"command.json")))throw new Exception("Accepted a stale track edit");
                File.WriteAllText(Path.Combine(MediaFolder,"state.json"),"{\"workerPid\":42,\"status\":\"Connecting\",\"title\":\"\"}");
                mediaState=ReadState();AddAt("nowPlaying",null);
                if(PlaybackInspectorDemand(true)!=1 || PlaybackInspectorDemand(false)!=0)
                    throw new Exception("Only the foreground Now playing inspector should request metadata.");
                Side.Children.OfType<Button>().Single(b=>Equals(b.Content,"Reconnect player")).RaiseEvent(new RoutedEventArgs(System.Windows.Controls.Button.ClickEvent));
                msg=serializer.DeserializeObject(File.ReadAllText(Path.Combine(MediaFolder,"command.json"))) as Json;
                if(Format.S(msg,"action")!="reconnectPlayer" || msg.ContainsKey("expectedTitle"))throw new Exception("Reconnect must be available before the first track.");
                AddAt("lyrics",null);
                if(PlaybackInspectorDemand(true)!=2)throw new Exception("The active lyrics inspector must request its lookup.");
                Choice["enabled"]=false;
                if(PlaybackInspectorDemand(true)!=0)throw new Exception("Disabled playback widgets must release inspector demand.");
            }finally{foreach(string f in Directory.GetFiles(MediaFolder))File.Delete(f);Directory.Delete(MediaFolder);}
        }
    }
}

