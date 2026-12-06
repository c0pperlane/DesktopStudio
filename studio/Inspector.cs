using System;
using System.IO;
using System.Linq;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Input;
using System.Windows.Threading;
using System.Collections;
using System.Collections.Generic;
using System.Web.Script.Serialization;
using Microsoft.Win32;
using Json = System.Collections.Generic.Dictionary<string, object>;

namespace DesktopStudio
{
    internal sealed partial class Editor
    {
        Json performance;
        int inspectGeneration;
        StackPanel Side {get{return Get<StackPanel>("Inspector");}}
        // Tags mark the inspector's structure so settings search can keep a label with its control.
        void Heading(string s){var t=Text(s,16,true);t.Margin=new Thickness(0,0,0,9);t.Tag="heading";Side.Children.Add(t);}
        void Section(string s){var t=Text(s,13,true);t.Margin=new Thickness(0,19,0,5);t.Tag="section";Side.Children.Add(t);}
        void Explain(string s){var t=Text(s,12,false);t.Foreground=Brush("#BDBDBD");t.TextWrapping=TextWrapping.Wrap;t.TextTrimming=TextTrimming.None;t.Margin=new Thickness(0,2,0,5);t.Tag="explain";Side.Children.Add(t);}
        void Label(string s){var t=Text(s,12,false);t.Foreground=Brush("#BDBDBD");t.Margin=new Thickness(0,7,0,3);t.Tag="label";Side.Children.Add(t);}
        // A link to a related setting on another Appearance page ("Blur source: Auto ›").
        // It opens that page (and, for panels, the matching panel) and moves keyboard focus to `focus`,
        // the automation name of the control it is about, or else to the page's tab.
        void RelatedLink(string text,string page,string panel=null,string focus=null)
        {
            int index=Array.IndexOf(AppearancePages,page);
            string pageLabel=index>=0?AppearancePageLabels[index]:page;
            var caption=new TextBlock{Text=text+" ›",TextWrapping=TextWrapping.Wrap,TextDecorations=TextDecorations.Underline,VerticalAlignment=VerticalAlignment.Center};
            var link=new Button{Content=caption,HorizontalAlignment=HorizontalAlignment.Left,Margin=new Thickness(0,0,0,2),Padding=new Thickness(2,4,2,4),
                MinHeight=Math.Round(24*Math.Max(1,TextScale.Factor)),
                Background=System.Windows.Media.Brushes.Transparent,BorderThickness=new Thickness(0),Cursor=System.Windows.Input.Cursors.Hand,Tag="explain"};
            if(!SystemParameters.HighContrast)caption.Foreground=Brush("#DADADA");
            System.Windows.Automation.AutomationProperties.SetName(link,text);
            System.Windows.Automation.AutomationProperties.SetHelpText(link,"Opens Appearance, "+pageLabel+".");
            link.Click+=delegate{
                if(panel!=null){int at=Array.IndexOf(PanelPreferences.Styled,panel);if(at>=0)selectedPanel=at;}
                ShowAppearancePage(page);
                Note("Opened Appearance › "+pageLabel+".");
                window.Dispatcher.BeginInvoke(DispatcherPriority.Loaded,new Action(()=>{
                    var shown=MergedElements(Side).OfType<Control>().Where(c=>c.IsVisible && c.Focusable).ToList();
                    Func<Control,string> named=c=>{string n=System.Windows.Automation.AutomationProperties.GetName(c);
                        return String.IsNullOrEmpty(n) && c is ContentControl?Convert.ToString(((ContentControl)c).Content):n;};
                    var target=(focus==null?null:shown.FirstOrDefault(c=>named(c)==focus))
                        ?? shown.FirstOrDefault(c=>named(c)=="Appearance page, "+pageLabel);
                    if(target==null)return;
                    target.BringIntoView();target.Focus();Keyboard.Focus(target);
                }));
            };
            Side.Children.Add(link);
        }
        void Button(string label,Action action)
        {
            var b=new Button{Content=label,HorizontalAlignment=HorizontalAlignment.Stretch,HorizontalContentAlignment=HorizontalAlignment.Left,Margin=new Thickness(0,4,0,0)};
            b.Click+=delegate{action();};Side.Children.Add(b);
        }
        void Field(string label,string value,Action<string> set)
        {
            Label(label);Side.Children.Add(TextField(label,value,set));
        }
        TextBox TextField(string label,string value,Action<string> set)
        {
            var box=new TextBox{Text=value};System.Windows.Automation.AutomationProperties.SetName(box,label);bool committed=false;Json editedModel=layout;
            Action apply=delegate{if(building||committed||box.Text==value)return;committed=true;string v=box.Text;window.Dispatcher.BeginInvoke((Action)delegate{if(Object.ReferenceEquals(editedModel,layout))set(v);},DispatcherPriority.Input);};
            box.KeyDown+=delegate(object o,KeyEventArgs e){if(e.Key==Key.Return){e.Handled=true;apply();}else if(e.Key==Key.Escape){box.Text=value;e.Handled=true;}};
            box.LostKeyboardFocus+=delegate{apply();};
            return box;
        }
        void Select(string label,string[] items,int chosen,Action<int> set)
        {
            Label(label);Side.Children.Add(ChoiceBox(label,items,chosen,set));
        }
        ComboBox ChoiceBox(string label,string[] items,int chosen,Action<int> set)
        {
            var list=new ComboBox();foreach(string item in items)list.Items.Add(item);list.SelectedIndex=chosen;
            System.Windows.Automation.AutomationProperties.SetName(list,label);list.SelectionChanged+=delegate{int i=list.SelectedIndex;if(!building&&i>=0&&i!=chosen)set(i);};return list;
        }
        void Check(string label,bool initial,Action<bool> set)
        {
            var b=new CheckBox{Content=label,IsChecked=initial};b.Click+=delegate{if(!building)set(b.IsChecked==true);};Side.Children.Add(b);
        }
        // Studio's own Exit: the tray's clean exit (StudioTray.ExitDesktopStudio), else Runtime.exe --stop.
        internal Action ExitRequested;
        internal int ExitRequests;
        void ExitDesktopStudio()
        {
            ExitRequests++;
            if(test){Note("Exiting Desktop Studio.");return;}
            if(ExitRequested!=null){ExitRequested();return;}
            StartTool("Runtime.exe","--stop","Exiting Desktop Studio.");
            window.Close();
        }
        internal void TestExitButton()
        {
            selected="";mode="layout";layoutPage="general";Refresh();
            var exit=MergedElements(Side).OfType<Button>().Where(b=>Equals(b.Content,StudioTray.ExitLabel)).ToList();
            if(exit.Count!=1)throw new Exception("Layout settings should offer one Exit Desktop Studio button, found "+exit.Count);
            var page=exit[0].Parent as FrameworkElement;
            while(page!=null && !Equals(page.Tag,"page"))page=page.Parent as FrameworkElement;
            if(page==null || page.Visibility!=Visibility.Visible)throw new Exception("Exit Desktop Studio is not on the first layout page");
            int before=ExitRequests;
            exit[0].RaiseEvent(new RoutedEventArgs(System.Windows.Controls.Primitives.ButtonBase.ClickEvent));
            if(ExitRequests!=before+1)throw new Exception("Exit Desktop Studio did not run");
            if(StudioTray.OpenLabel!="Open Studio" || StudioTray.ExitLabel!="Exit Desktop Studio")throw new Exception("Tray menu labels changed");
        }
        internal void TestWindowsTaskbarControls()
        {
            selected="";mode="layout";Refresh();
            foreach(var setting in new[]{
                new[]{"Hide Windows taskbar while the dock is running","hideWindowsTaskbar"},
                new[]{"Match Windows taskbar thickness","matchWindowsTaskbarSize"}}){
                var checkbox=MergedElements(Side).OfType<CheckBox>().Single(b=>Equals(b.Content,setting[0]));
                if(checkbox.IsChecked!=false)throw new Exception("Unexpected opt-in for old layout: "+setting[0]);
                checkbox.IsChecked=true;
                checkbox.RaiseEvent(new RoutedEventArgs(CheckBox.ClickEvent));
                if(!Format.B(Format.Parse(File.ReadAllText(path)),setting[1],false))
                    throw new Exception("Taskbar preference did not persist: "+setting[0]);
                Undo();
                if(Format.Parse(File.ReadAllText(path)).ContainsKey(setting[1]))
                    throw new Exception("Undo did not restore taskbar preference: "+setting[0]);
            }
        }
        void Number(Json record,string key,string title,int min,int max)
        {
            Label(title);Side.Children.Add(NumberField(record,key,title,min,max));
        }
        void SetSnapPreference(string key,object value)
        {
            Change(()=>PanelPreferences.Child(layout,"dragSnap",true)[key]=value,"Updated drag snapping.");
        }
        void DragSnapInspector()
        {
            var snap=Format.DragSnapping(layout);
            Section("Drag snapping");
            LiveEditEntry();
            Check("Snap widgets while dragging",snap.Enabled,v=>SetSnapPreference("enabled",v));
            if(!snap.Enabled)return;
            Select("Reference area",new[]{"Usable desktop","Full screen"},snap.Reference=="screen"?1:0,
                i=>SetSnapPreference("reference",i==0?"work":"screen"));
            Check("Snap to edges and corners",snap.Edges,v=>SetSnapPreference("edges",v));
            Check("Snap to center lines",snap.Centers,v=>SetSnapPreference("centers",v));
            Field("Edge paddings (DIP)",String.Join(", ",snap.Paddings),CommitSnapPaddings);
            Explain("These paddings also set the gaps between widgets. Separate values with commas or leave empty to clear them.");
            Explain("Resize a widget near a complete row to snap to its height. Hold Alt to move or resize freely, or Shift while moving to stay on the desktop.");
        }
        void CommitSnapPaddings(string text)
        {
            try
            {
                var paddings=Format.ParseSnapPaddingText(text);
                if(Format.DragSnapping(layout).Paddings.SequenceEqual(paddings)){Refresh();return;}
                SetSnapPreference("paddings",paddings);
            }
            catch(FormatException e){Refresh();NoteError(e.Message);}
        }
        TextBox NumberField(Json record,string key,string title,int min,int max,int fallback=0)
        {
            return TextField(title,Format.N(record,key,fallback).ToString(),delegate(string text){
                int n;if(!Int32.TryParse(text,out n)||n<min||n>max){Refresh();NoteError(title+" must be between "+min+" and "+max+".");return;}Change(()=>record[key]=n,"Updated "+title.ToLowerInvariant()+".");});
        }
        void BarDimension(Json widget,bool width)
        {
            string title=width?"Width":"Height",key=width?"width":"height",modeKey=width?"barWidthMode":"barHeightMode";
            bool bar=Format.IsBar(Format.S(widget,"surface"));if(!bar)modeKey=key+"Mode";
            string current=Format.S(widget,modeKey,"fixed");
            bool percent=current=="percent";
            string caption=current=="fixed"?title+" (DIP)":percent?title+" (%)":title;
            Label(caption);
            var row=new Grid();
            row.ColumnDefinitions.Add(new ColumnDefinition{Width=new GridLength(1,GridUnitType.Star)});
            row.ColumnDefinitions.Add(new ColumnDefinition{Width=GridLength.Auto});
            var mode=ChoiceBox(title+" sizing",new[]{"Fixed","Fit content","Percent"},Array.IndexOf(Format.SizeModes,current),
                i=>Change(()=>widget[modeKey]=Format.SizeModes[i],"Updated bar "+key+" sizing."));
            mode.ToolTip="Percent uses the selected display’s available "+key+".";
            row.Children.Add(mode);
            if(current!="content"){
                var value=percent?NumberField(widget,bar?"bar"+title+"Percent":key+"Percent",caption,1,100,width?25:5):NumberField(widget,key,caption,1,32768);
                value.Width=71;value.Margin=new Thickness(6,0,0,0);Grid.SetColumn(value,1);row.Children.Add(value);
            }
            Side.Children.Add(row);
        }
        void InteractionSettings(Json[] items)
        {
            int count=items.Length;
            MergedCheck("Animate",items,count,w=>Format.B(w,"animate",true),(w,v)=>w["animate"]=v);
            MergedCheck("Allow desktop dragging",items,count,w=>Format.B(w,"allowDrag",true),(w,v)=>w["allowDrag"]=v);
            string[] modes={"off","vertical","horizontal","both"};
            MergedChoice("Expand on hover",items,count,new[]{"Off","Vertically","Horizontally","Both directions"},
                w=>Array.IndexOf(modes,Format.S(w,"hoverExpansion","off")),(w,i)=>w["hoverExpansion"]=modes[i]);
            MergedNumber("Expanded width (DIP)","expandedWidth",items.Where(w=>new[]{"both","horizontal"}.Contains(Format.S(w,"hoverExpansion"))).ToArray(),count,32,4096,320);
            MergedNumber("Expanded height (DIP)","expandedHeight",items.Where(w=>new[]{"both","vertical"}.Contains(Format.S(w,"hoverExpansion"))).ToArray(),count,32,4096,180);
        }
        internal void GpuModeInspector()
        {
            Section("Graphics & GPU");
            Select(GpuSettings.ControlName,GpuSettings.Labels,GpuSettings.ModeIndex(layout),
                i=>Change(()=>GpuSettings.Set(layout,GpuSettings.Modes[i]),"Switched compute GPU to "+GpuSettings.Labels[i]+"."));
            Select(GpuSettings.FpsControlName,GpuSettings.FpsLabels,GpuSettings.QmlFpsCapIndex(layout),
                i=>Change(()=>GpuSettings.SetQmlFpsCap(layout,GpuSettings.FpsValues[i]),"Set QML frame rate to "+GpuSettings.FpsLabels[i]+"."));
            Explain(GpuSettings.StatusSummary(layout,performance));
            Explain(GpuSettings.Explanation);
            Explain(GpuSettings.FpsExplanation);
        }
        internal void DesktopSwitchAnimationInspector(bool includeSection=true)
        {
            if(includeSection)Section("Desktop & workspace transitions");
            Check(DesktopSwitchSettings.ControlName,DesktopSwitchSettings.Enabled(layout),
                v=>Change(()=>DesktopSwitchSettings.Set(layout,v),
                    v?"Desktop switch animation enabled across Windows desktops and QML dotfiles.":"Desktop switch animation turned off."));
            Explain(DesktopSwitchSettings.Explanation);
        }
        void Inspector()
        {
            Side.Children.Clear();
            if(mode=="qml"){
                QmlShellsInspector();return;
            }
            if(mode=="performance"){
                Heading("Performance");
                GpuModeInspector();
                Section("Widget runtime telemetry");
                Button("Refresh snapshot",Inspect);
                if(performance==null){Explain("Apply the layout, then refresh to read measurements from the desktop runtime.");return;}
                if(!Format.B(performance,"running",true)){Explain("The desktop runtime is stopped.");return;}
                IList data=performance.ContainsKey("widgets")?performance["widgets"] as IList:null;
                if(data==null){Explain("The runtime has no measurements yet.");return;}
                // PanelPreview.cs draws the same counts beside each widget on the preview.
                Explain("Labels on the preview show redraws · samples for each widget since the desktop started.");
                foreach(Json item in data){
                    Section(Format.Label(Format.S(item,"type")));Explain(Format.S(item,"provider","—")+" · "+(Format.B(item,"visible",false)?"Visible":"Asleep"));
                    Explain("Wake: "+Format.S(item,"wake","—"));
                    Explain(Value(item,"redraws")+" redraws · "+Value(item,"samples")+" samples");
                    if(Format.S(item,"causes").Length>0)Explain("Most redraws: "+Format.S(item,"causes"));
                    if(Format.S(item,"blur").Length>0 && Format.S(item,"blur")!="none")
                        Explain(Format.S(item,"blur")=="live"?"Live-Blur (drawn by Windows)":"Desktop Blur (wallpaper)");
                    if(Format.N(item,"slideSkips",0)>0)Explain(Value(item,"slideSkips")+" repaints saved while neighbours glided");
                    if(Format.N(item,"intervalMs",0)>0)Explain(Value(item,"intervalMs")+" ms sampling interval");
                }
                return;
            }
            if(mode=="theme"){
                ThemeInspector();return;
            }
            var selection=SelectedWidgets;
            if(selection.Length>1){MergedInspector(selection);return;}
            var w=Choice;
            if(w==null){
                Heading("Layout settings");
                QmlActiveNotice(); // a QML shell replaces the layout while it runs (QmlExclusiveNotice.cs)
                // Pages keep this list short; settings search still reaches every page.
                PageTabs(LayoutPages,LayoutPageLabels,layoutPage,i=>{layoutPage=LayoutPages[i];Refresh();},"Layout page");
                Page("general",delegate{
                Section("Profile");
                Field("Profile name",Format.S(layout,"name"),v=>Change(()=>layout["name"]=v,"Renamed profile."));
                // Save, Load and Edit Profile (EditorProfiles.cs).
                ProfileActions();
                Explain("Every edit is saved to "+System.IO.Path.GetFileName(path)+" as you make it. Changes made in another editor are loaded when you save them there.");
                // Saved profiles and QML shells (SavedProfiles.cs).
                SavedProfilesList();
                Section("Bars");
                Check("Reserve bar edges",Format.B(layout,"reserveEdge",false),v=>Change(()=>layout["reserveEdge"]=v,"Updated work-area reservation."));
                Explain("Maximized windows stop at the top bar and dock instead of going under them.");
                Section("Desktop Studio");
                Button(StudioTray.ExitLabel,ExitDesktopStudio);
                Explain("Stops the bars, widgets and any QML shell, gives Windows its taskbar and lock screen back, and closes Studio. The tray icon's menu has the same entry.");
                },layoutPage);
                Page("taskbar",delegate{
                Section("Windows taskbar");
                Check("Hide Windows taskbar while the dock is running",Format.B(layout,"hideWindowsTaskbar",false),v=>{
                    Change(()=>layout["hideWindowsTaskbar"]=v,"Updated Windows taskbar visibility.");
                    if(v)StartReplacementDock();
                });
                Check("Match Windows taskbar thickness",Format.B(layout,"matchWindowsTaskbarSize",false),
                    v=>Change(()=>layout["matchWindowsTaskbarSize"]=v,"Updated dock sizing."));
                MonitorContact contact;
                if(Format.B(layout,"matchWindowsTaskbarSize",false) && MonitorIndex>=0 && MonitorIndex<displaySizes.Count &&
                    displaySides.TryGetValue(displaySizes[MonitorIndex].Item1,out contact) && contact.NativeTaskbarPixels>0)
                    Explain("Native thickness on this display · "+contact.NativeTaskbarPixels+" px");
                Section("Desktop runtime");Button("Windows taskbar…",()=>StartTool("ShellSettings.exe","","Opening Windows taskbar settings."));
                Button("Stop desktop surfaces",()=>StartTool("Runtime.exe","--stop","Stopping desktop surfaces."));
                Button("Restore Windows taskbar",delegate{StartTool("Runtime.exe","--safe","Releasing desktop surfaces.");StartTool("ShellSettings.exe","--restore","Restoring your saved Windows taskbar settings.");});
                },layoutPage);
                Page("snapping",DragSnapInspector,layoutPage);
                Page("startup",StartupInspector,layoutPage);
                return;
            }
            Heading(Format.Label(Format.S(w,"type")));Check("Enabled",Format.B(w,"enabled",true),v=>Change(()=>w["enabled"]=v,"Updated widget availability."));
            // Options only this kind of widget has, then behavior, appearance (with explicit
            // per-value overrides) and placement.
            WidgetOptions(w);
            if(Format.S(w,"type")=="tasks")TaskButtonSettings(new[]{w},1);
            if(Format.S(w,"type")=="combo")CombinedSettings(w);
            if(Format.S(w,"type")=="startMenu")StartMenuChoice();
            MediaInspector(w);
            Section("Behavior");
            InteractionSettings(new[]{w});
            Section("Appearance");
            WidgetAppearance(w);
            Section("Placement");
            Select("Surface",Format.SurfaceNames,Array.IndexOf(Format.Surfaces,Format.S(w,"surface")),i=>Change(()=>Format.MoveToSurface(w,Format.Surfaces[i]),"Moved to "+Format.SurfaceNames[i]+"."));
            var monitorsList=Get<ComboBox>("Displays").Items.Cast<string>().Concat(new[]{"All displays"}).ToArray();
            int allIndex=monitorsList.Length-1;
            Select("Display",monitorsList,DisplayChoiceOf(w),i=>{
                if(i==allIndex){Change(()=>SetDisplayAll(w),"Showing widget on all displays.");return;}
                Change(()=>{SetDisplay(w,i);SelectPreviewDisplay(i);},"Moved to display "+(i+1)+".");
            });
            if(Format.IsBar(Format.S(w,"surface"))) {
                bool vertical=Format.Vertical(Format.Edge(layout,Format.S(w,"surface")));
                string[] groups=vertical?new[]{"Top","Center","Bottom"}:new[]{"Left","Center","Right"};
                Select("Group",groups,Array.IndexOf(Format.Groups,Format.S(w,"group")),i=>Change(()=>w["group"]=Format.Groups[i],"Moved widget to the "+groups[i].ToLowerInvariant()+" group."));
                Button("Move earlier in group",()=>Reorder(w,-1));Button("Move later in group",()=>Reorder(w,1));
                BarDimension(w,true);BarDimension(w,false);
            }else{
                Check("Pass clicks through",Format.B(w,"clickThrough",false),v=>Change(()=>w["clickThrough"]=v,"Updated click-through."));
                Number(w,"x","Horizontal position (DIP)",-32768,32768);Number(w,"y","Vertical position (DIP)",-32768,32768);
                BarDimension(w,true);BarDimension(w,false);
                JoinedPlacement(w);
            }
            Button("Remove widget",()=>Remove(w));
            Button("Layout settings",()=>{selected="";Refresh();});
        }
        static string Value(Json d,string k){return d.ContainsKey(k)?Convert.ToString(d[k]):"—";}
        void Remove(Json item){string name=DescribeWidget(item);Change(()=>{Format.Widgets(layout).Remove(item);selected="";},"Removed "+name+".");}
        void Reorder(Json item,int direction){
            var siblings=Format.Each(layout).Where(w=>Format.S(w,"surface")==Format.S(item,"surface")&&DisplayOf(w)==DisplayOf(item)&&Format.S(w,"group")==Format.S(item,"group")).ToList();
            int index=siblings.IndexOf(item)+direction;if(index<0||index>=siblings.Count){Note("This widget is already at the edge of its group.");return;}
            var list=Format.Widgets(layout);int target=list.IndexOf(siblings[index]);
            Change(()=>{list.Remove(item);list.Insert(target,item);},"Reordered the group.");
        }
        void Inspect()
        {
            int generation=++inspectGeneration;performance=null;
            // A stopped desktop has nothing to measure: say so instead of waiting for a reply that cannot come.
            if(!runtimeRunning && !test){Refresh();Note("Start the desktop to measure widgets.");return;}
            string file=Path.Combine(Path.GetDirectoryName(path),"performance.json");
            DateTime old=File.Exists(file)?File.GetLastWriteTimeUtc(file):DateTime.MinValue;
            StartTool("Runtime.exe","--profile "+Q(path)+" --inspect","Requesting runtime measurements.");
            int count=0;var timer=new DispatcherTimer{Interval=TimeSpan.FromMilliseconds(150)};
            timer.Tick+=delegate{
                if(mode!="performance"||generation!=inspectGeneration||++count>15){timer.Stop();if(count>15){Refresh();Note("No runtime replied. Apply the desktop layout to start it.");}return;}
                try{
                    if(!File.Exists(file)||old==File.GetLastWriteTimeUtc(file))return;
                    var snapshot=new JavaScriptSerializer().DeserializeObject(File.ReadAllText(file)) as Json;
                    if(snapshot!=null && snapshot.ContainsKey("widgets")){performance=snapshot;timer.Stop();Refresh();Note("Updated runtime snapshot.");}
                }catch(IOException){}catch(ArgumentException){}
            };
            timer.Start();
        }
    }
}
