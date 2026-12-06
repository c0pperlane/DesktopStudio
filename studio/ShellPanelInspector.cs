using System;
using System.Linq;
using System.IO;
using System.Windows.Automation;
using System.Windows.Controls;
using System.Windows.Controls.Primitives;
using Json=System.Collections.Generic.Dictionary<string,object>;

namespace DesktopStudio
{
    internal sealed partial class Editor
    {
        int selectedPanel;
        internal void TestShellPanelInspector()
        {
            string saved=Format.JsonText(layout),oldMode=mode;var oldHistory=history.ToArray();
            try{
                mode="theme";selectedPanel=0;layout.Remove("shellPanels");Refresh();
                if(!Equals(MergedControl<ComboBox>("Provided by").SelectedItem,"Windows") || layout.ContainsKey("shellPanels"))
                    throw new Exception("Older profiles must open Windows surfaces.");
                // One control decides who provides each panel; the Start menu has no second, competing choice here.
                if(MergedElements(Side).OfType<ComboBox>().Any(c=>AutomationProperties.GetName(c)=="Start menu"))
                    throw new Exception("The Panels page must not repeat the Start menu choice.");
                MergedControl<ComboBox>("Provided by").SelectedIndex=1;
                if(Format.S(PanelPreferences.Get(Format.Parse(File.ReadAllText(path)),"start"),"host")!="studio")
                    throw new Exception("The Start menu choice did not reach disk.");
                MergedControl<ComboBox>("Provided by").SelectedIndex=0;
                if(Format.S(PanelPreferences.Get(Format.Parse(File.ReadAllText(path)),"start"),"host")!="windows")
                    throw new Exception("Choosing the Windows Start menu did not reach disk.");
                foreach(string name in PanelPreferences.Names){
                    MergedControl<ComboBox>("Panel").SelectedIndex=Array.IndexOf(PanelPreferences.Names,name);
                    MergedControl<ComboBox>("Provided by").SelectedIndex=1;
                    TypeMerged("Panel width (DIP)","454");
                    var record=PanelPreferences.Get(Format.Parse(File.ReadAllText(path)),name);
                    if(Format.S(record,"host")!="studio" || Format.N(record,"width",0)!=454)
                        throw new Exception("Panel settings did not reach disk for "+name);
                }
                MergedControl<ComboBox>("Panel").SelectedIndex=0;
                var windowsKey=MergedControl<CheckBox>("Open with the Windows key");
                if(windowsKey.IsChecked!=true)throw new Exception("A Studio Start menu opens with the Windows key by default.");
                windowsKey.IsChecked=false;windowsKey.RaiseEvent(new System.Windows.RoutedEventArgs(CheckBox.ClickEvent));
                if(!Equals(PanelPreferences.Get(Format.Parse(File.ReadAllText(path)),"start")["windowsKey"],false))
                    throw new Exception("The Windows key setting did not reach disk.");
                Undo();
                PanelPreferences.Get(layout,"start",true)["panel"]="#123456";Save();Refresh();
                var launchpad=MergedControl<ToggleButton>("Start menu preset Launchpad");
                launchpad.RaiseEvent(new System.Windows.RoutedEventArgs(ToggleButton.ClickEvent));
                var disk=Format.Parse(File.ReadAllText(path));
                var start=PanelPreferences.Get(disk,"start");
                PanelPreferences.Validate(disk);
                if(!Format.B(start,"appGrid",false) || Format.S(start,"position")!="center" || Format.S(start,"panel")!="#123456" ||
                   PanelPreferences.CurrentStartPreset(disk)!="Launchpad" || MergedControl<ToggleButton>("Start menu preset Launchpad").IsChecked!=true)
                    throw new Exception("A Start preset must apply its layout and keep the panel colours.");
                MergedControl<ToggleButton>("Start menu preset Minimal").RaiseEvent(new System.Windows.RoutedEventArgs(ToggleButton.ClickEvent));
                start=PanelPreferences.Get(Format.Parse(File.ReadAllText(path)),"start");
                if(start.ContainsKey("blur") || start.ContainsKey("opacity") || Format.B(start,"appGrid",true))
                    throw new Exception("Switching Start presets must drop the previous preset's values.");
                MergedControl<ComboBox>("Panel").SelectedIndex=Array.IndexOf(PanelPreferences.Names,"brightness");
                MergedControl<ComboBox>("Provided by").SelectedIndex=0;
                Undo();
                if(Format.S(PanelPreferences.Get(layout,"brightness"),"host")!="studio")
                    throw new Exception("Undo must restore a panel host choice.");
                var bell=Format.Widget("notifications","dock","right",44,36);
                if(!Format.SupportsTheme(layout,bell,"iconColor"))throw new Exception("The dock bell needs an icon color.");
            }finally{layout=Format.Parse(saved);history.Clear();history.AddRange(oldHistory);selectedPanel=0;mode=oldMode;Save();Refresh();}
        }
        // Which Start menu the Start button and the Windows key open: Windows' own or Desktop Studio's.
        void StartMenuChoice()
        {
            Section("Start menu");
            bool studio=Format.S(PanelPreferences.Get(layout,"start"),"host","windows")=="studio";
            Select("Start menu",new[]{"Windows Start menu","Desktop Studio Start menu"},studio?1:0,
                i=>Change(()=>PanelPreferences.Get(layout,"start",true)["host"]=i==1?"studio":"windows",
                    i==1?"Start buttons and the Windows key open the Desktop Studio Start menu.":"Start buttons open the Windows Start menu."));
            Explain(studio?"Style it under Appearance › Start & panels.":
                "Choose Desktop Studio Start menu for a customizable Start with presets, sections and your theme.");
        }
        void PanelSettingsInspector()
        {
            // One place per panel: pick the panel, then who provides it (Windows or Desktop Studio), then its style.
            Section("Start menu and panels");
            selectedPanel=Math.Max(0,Math.Min(selectedPanel,PanelPreferences.Styled.Length-1));
            Select("Panel",PanelPreferences.StyledLabels,selectedPanel,i=>{selectedPanel=i;Refresh();});
            string name=PanelPreferences.Styled[selectedPanel];
            var options=PanelPreferences.Get(layout,name);
            Action<string,object> write=(key,value)=>PanelPreferences.Get(layout,name,true)[key]=value;
            bool tray=PanelPreferences.StudioOnly(name);
            bool own=tray || Format.S(options,"host","windows")=="studio";
            if(!tray){
                Select("Provided by",new[]{"Windows","Desktop Studio"},own?1:0,i=>Change(()=>write("host",i==1?"studio":"windows"),
                    i==1?"Desktop Studio now provides the "+PanelPreferences.StyledLabels[selectedPanel]+".":"Windows provides the "+PanelPreferences.StyledLabels[selectedPanel]+" again."));
                Explain(name=="start"?(own?"Opened by Start buttons in your bars and, if you allow it below, the Windows key.":
                        "Choose Desktop Studio for a Start menu you can style, opened by your bars' Start buttons and optionally the Windows key."):
                    name=="notifications"?"Opened by the bell and the date in your bars.":
                    "Opened by its button in your bars.");
            }
            // The island shows quick feedback for the same things: link the two places.
            if(name=="volume" || name=="brightness" || name=="notifications")RelatedLink("Pop-up feedback on the island","extras",null,"Enable dynamic island");
            if(!own){
                if(name=="volume"||name=="brightness"){
                    Button("Style Quick Settings…",()=>StartTool("ShellSettings.exe","--surfaces quick-settings","Opened Windows Quick Settings styling."));
                    Button("Style hardware-key indicators…",()=>StartTool("ShellSettings.exe","--surfaces indicators","Opened hardware-key indicator styling."));
                }else Button("Edit Windows style…",()=>StartTool("ShellSettings.exe","--surfaces "+name,"Opened Windows styling."));
                return;
            }
            Button("Open panel",()=>StartTool("Panels.exe","--panel "+name+" --profile "+Q(path),"Opened the "+PanelPreferences.StyledLabels[selectedPanel]+" panel."));
            if(name=="start")StartPresetPicker();
            PanelLookAndMotion(options,name,write);
            var colors=Format.EffectiveTheme(layout,null);
            foreach(string key in PanelPreferences.Colors){
                colors[key]=Format.S(options,key,Format.S(colors,key));
                string label=key=="panel"?"Background":key=="text"?"Text":key=="muted"?"Secondary text":key=="accent"?"Accent":"Border";
                ColorChoice(null,colors,key,label,null,v=>write(key,v));
            }
            int position=Array.IndexOf(PanelPreferences.Positions,Format.S(options,"position",PanelPreferences.DefaultPosition(name)));
            Select("Position",new[]{"Centered above the taskbar","Center of the screen","Next to its button"},Math.Max(0,position),
                i=>Change(()=>write("position",PanelPreferences.Positions[i]),"Updated where the panel opens."));
            PanelRange(options,name,"width","Panel width (DIP)",PanelPreferences.DefaultWidth(name),260,880);
            PanelRange(options,name,"maxHeight","Maximum height (DIP)",PanelPreferences.DefaultMaxHeight(name),240,1600);
            PanelRange(options,name,"radius","Panel corner radius",Format.N(colors,"radius",22),0,64);
            PanelRange(options,name,"spacing","Inner padding",16,8,32);
            Field("Panel font",Format.S(options,"font",Format.S(colors,"font","Segoe UI")),text=>{
                text=text.Trim();if(text.Length==0||text.Length>120){Refresh();Note("Enter a font family of up to 120 characters.");return;}
                Change(()=>write("font",text),"Updated panel font.");
            });
            if(name=="start"){
                var windowsKey=new CheckBox{Content="Open with the Windows key",IsChecked=Format.B(options,"windowsKey",true)};
                AutomationProperties.SetName(windowsKey,"Open with the Windows key");
                windowsKey.Click+=delegate{
                    if(building)return;bool v=windowsKey.IsChecked==true;
                    Change(()=>write("windowsKey",v),v?"The Windows key now opens this Start menu.":"The Windows key opens Windows Start again.");
                };
                Side.Children.Add(windowsKey);
                Explain("Shortcuts such as Win+E keep working. Ctrl+Esc still opens Windows Start.");
                PanelRange(options,name,"columns","Pinned columns",4,2,6);
                Select("All apps layout",new[]{"List","Grid"},Format.B(options,"appGrid",false)?1:0,i=>Change(()=>write("appGrid",i==1),"Updated the app layout."));
                Check("Show app icons",Format.B(options,"showIcons",true),v=>Change(()=>write("showIcons",v),"Updated app icons."));
            }else if(name=="control"){
                Check("Open with Win+A",Format.B(options,"hotkey",true),v=>Change(()=>write("hotkey",v),
                    v?"Win+A opens the Desktop Studio control center.":"Win+A opens Windows quick settings again."));
                Check("Open from volume, battery and network icons",Format.B(options,"fromIcons",true),v=>Change(()=>write("fromIcons",v),
                    v?"Status icons in bars open the control center.":"Status icons open their own panels again."));
                Explain("Wi-Fi, Bluetooth, airplane mode and microphone toggles, volume, and a brightness slider for every display: built-in screens and monitors with DDC/CI.");
            }else if(name=="notifications"){
                Check("Show message body",Format.B(options,"showBody",true),v=>Change(()=>write("showBody",v),"Updated notification detail."));
                Check("Show time",Format.B(options,"showTime",true),v=>Change(()=>write("showTime",v),"Updated notification timestamps."));
            }else{
                PanelRange(options,name,"meterThickness","Slider thickness",6,2,16);
                Check("Show percentage",Format.B(options,"showValue",true),v=>Change(()=>write("showValue",v),"Updated the percentage label."));
            }
            Button("Reset this panel’s style",()=>Change(()=>{var record=PanelPreferences.Get(layout,name,true);record.Clear();record["host"]="studio";},"Restored the panel defaults."));
        }
        // One-click looks for the Start menu; every setting below stays editable afterwards.
        void StartPresetPicker()
        {
            Label("Start menu presets");
            string active=PanelPreferences.CurrentStartPreset(layout);
            var wrap=new WrapPanel{Margin=new System.Windows.Thickness(0,2,0,4)};
            foreach(var preset in PanelPreferences.StartPresets){
                var chosen=preset;
                var b=new ToggleButton{Content=preset.Name,IsChecked=preset.Name==active,Padding=new System.Windows.Thickness(9,3,9,3),
                    Margin=new System.Windows.Thickness(0,0,5,5),ToolTip=preset.Description};
                AutomationProperties.SetName(b,"Start menu preset "+preset.Name);
                AutomationProperties.SetHelpText(b,preset.Description);
                b.Click+=delegate{
                    if(building)return;
                    Change(()=>PanelPreferences.ApplyStartPreset(layout,chosen),"Applied the "+chosen.Name+" Start menu preset.");
                };
                wrap.Children.Add(b);
            }
            Side.Children.Add(wrap);
            Explain(active==null?"Custom look. Pick a preset to start from, then fine-tune below.":
                "Using the "+active+" preset. Colours, font and the Windows key stay as you set them.");
        }
        // Material, motion and placement shared by every Studio panel.
        void PanelLookAndMotion(Json options,string name,Action<string,object> write)
        {
            var theme=Format.EffectiveTheme(layout,null);
            Label("Panel material");
            PanelRange(options,name,"opacity","Panel opacity (%)",Format.N(theme,"backgroundOpacity",100),0,100);
            int blur=!options.ContainsKey("blur")?0:Format.B(options,"blur",false)?1:2;
            Select("Panel blur",new[]{FollowThemeBlur(),"On","Off"},blur,i=>Change(()=>{
                if(i==0)PanelPreferences.Get(layout,name,true).Remove("blur");else write("blur",i==1);
            },"Updated panel blur."));
            BlurSourceLink();
            Check("Animate opening",Format.B(options,"animate",true),v=>Change(()=>write("animate",v),v?"Panel opens with motion.":"Panel opens without motion."));
            Check("Show scroll bars",Format.B(options,"showScrollbars",false),v=>Change(()=>write("showScrollbars",v),"Updated scroll bars."));
            Check("Show title and close button",Format.B(options,"showHeader",true),v=>Change(()=>write("showHeader",v),"Updated the panel title."));
            Label("Placement");
            int align=Math.Max(0,Array.IndexOf(PanelPreferences.Alignments,Format.S(options,"align","center")));
            Select("Horizontal alignment",new[]{"Centre","Left","Right"},align,i=>Change(()=>write("align",PanelPreferences.Alignments[i]),"Updated panel alignment."));
            PanelRange(options,name,"gap","Gap from the bar (DIP)",8,0,64);
            PanelRange(options,name,"offsetX","Horizontal offset (DIP)",0,-800,800);
            PanelRange(options,name,"offsetY","Vertical offset (DIP)",0,-800,800);
            if(name=="start"){
                Check("Keep ready for instant opening",Format.B(options,"keepReady",true),v=>Change(()=>write("keepReady",v),
                    v?"The Start menu stays ready in the background.":"The Start menu starts fresh each time."));
                StartSections(options,write);
                PanelRange(options,name,"recentCount","Recent apps shown",4,1,12);
                PanelRange(options,name,"iconSize","App icon size (DIP)",18,12,48);
            }
        }
        static System.Collections.Generic.List<string> StartSectionOrder(Json options)
        {
            object value;
            if(options.TryGetValue("sections",out value) && value is System.Collections.IEnumerable && !(value is string)){
                var list=((System.Collections.IEnumerable)value).OfType<string>().Where(s=>PanelPreferences.Sections.Contains(s)).Distinct().ToList();
                if(list.Count>0)return list;
            }
            var legacy=new System.Collections.Generic.List<string>{"search"};
            bool pins=Format.B(options,"showPins",true),first=Format.B(options,"pinsFirst",true);
            if(pins && first)legacy.Add("pins");
            legacy.Add("apps");
            if(pins && !first)legacy.Add("pins");
            return legacy;
        }
        // Each Start menu section can be shown or hidden and moved up or down, like building blocks.
        void StartSections(Json options,Action<string,object> write)
        {
            Label("Start menu sections");
            var order=StartSectionOrder(options);
            string[] labels={"Account","Search","Pinned","Recent","All apps","Folders","Power"};
            var shown=order.Concat(PanelPreferences.Sections.Where(s=>!order.Contains(s))).ToList();
            foreach(var section in shown){
                string label=labels[Array.IndexOf(PanelPreferences.Sections,section)];
                bool on=order.Contains(section);
                var row=new DockPanel{Margin=new System.Windows.Thickness(0,1,0,1)};
                Func<string,string,Action,Button> small=(text,help,act)=>{
                    var b=new Button{Content=text,Width=26,Padding=new System.Windows.Thickness(0),Margin=new System.Windows.Thickness(2,0,0,0),ToolTip=help};
                    AutomationProperties.SetName(b,help);b.Click+=delegate{act();};DockPanel.SetDock(b,Dock.Right);return b;
                };
                int at=order.IndexOf(section);
                var down=small("↓","Move "+label+" later",()=>Change(()=>{var next=new System.Collections.Generic.List<string>(order);next.RemoveAt(at);next.Insert(at+1,section);write("sections",next.ToArray());},"Moved "+label+"."));
                var up=small("↑","Move "+label+" earlier",()=>Change(()=>{var next=new System.Collections.Generic.List<string>(order);next.RemoveAt(at);next.Insert(at-1,section);write("sections",next.ToArray());},"Moved "+label+"."));
                down.IsEnabled=on && at<order.Count-1;up.IsEnabled=on && at>0;
                row.Children.Add(down);row.Children.Add(up);
                var box=new CheckBox{Content=label,IsChecked=on,VerticalAlignment=System.Windows.VerticalAlignment.Center};
                AutomationProperties.SetName(box,"Show "+label);
                box.Click+=delegate{
                    if(building)return;bool want=box.IsChecked==true;
                    var next=new System.Collections.Generic.List<string>(order);
                    if(want)next.Add(section);else next.Remove(section);
                    if(next.Count==0){Refresh();Note("Keep at least one section.");return;}
                    Change(()=>write("sections",next.ToArray()),(want?"Showed ":"Hid ")+label+".");
                };
                row.Children.Add(box);
                Side.Children.Add(row);
            }
        }
        void PanelRange(Json options,string name,string key,string label,int fallback,int min,int max)
        {
            Field(label,Format.N(options,key,fallback).ToString(),text=>{
                int value;if(!Int32.TryParse(text,out value)||value<min||value>max){Refresh();Note(label+" must be between "+min+" and "+max+".");return;}
                Change(()=>PanelPreferences.Get(layout,name,true)[key]=value,"Updated "+label.ToLowerInvariant()+".");
            });
        }
    }
}
