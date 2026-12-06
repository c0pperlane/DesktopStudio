using System;
using System.Collections.Generic;
using System.Linq;
using System.Windows;
using System.Windows.Automation;
using System.Windows.Controls;
using System.Windows.Controls.Primitives;
using System.Windows.Media;
using Json=System.Collections.Generic.Dictionary<string,object>;
using Forms=System.Windows.Forms;

namespace DesktopStudio
{
    internal sealed partial class Editor
    {
        void ThemeInspector()
        {
            var theme=Format.Theme(layout);
            var effective=Format.EffectiveTheme(layout,null);
            Heading("Appearance");
            // One page at a time instead of one long list. Every page is built, so search, Undo and
            // automation still reach every setting; only the chosen page is visible.
            PageTabs(AppearancePages,AppearancePageLabels,appearancePage,i=>{appearancePage=AppearancePages[i];Refresh();},"Appearance page");
            Page("bars",delegate{
                PageTabs(new[]{"top","dock"},new[]{"Top bar","Dock"},barPage,i=>{barPage=i==0?"top":"dock";Refresh();},"Bar",true);
                Page("top",delegate{
                    Section("Top bar");
                    BarLookSelector("top");
                    BarMaterialControls("top");
                    BarBackgroundSelector("top");
                    EdgeSelector("Top bar","top");
                    BarThicknessField("top");
                    BarSpacingFields("top");
                },barPage);
                Page("dock",delegate{
                    Section("Dock");
                    BarLookSelector("dock");
                    BarMaterialControls("dock");
                    BarBackgroundSelector("dock");
                    EdgeSelector("Custom dock","dock");
                    BarThicknessField("dock");
                    BarSpacingFields("dock");
                    Select("Dock position",new[]{"Bottom","Left","Right"},Array.IndexOf(Format.DockEdges,Format.Edge(layout,"dock")),
                        i=>Change(()=>{
                            Format.TurnDockItems(layout,Format.Edge(layout,"dock"),Format.DockEdges[i]);
                            layout["dockEdge"]=Format.DockEdges[i];
                        },"Moved the custom dock to the "+Format.DockEdges[i]+" edge."));
                },barPage);
            },appearancePage);
            Page("panels",PanelSettingsInspector,appearancePage);
            Page("extras",IslandInspector,appearancePage);
            Page("wallpaper",WallpaperPage,appearancePage);
            Page("apps",AppThemesInspector,appearancePage);
            // Theme: the look everything inherits (style, palette, font, material) plus the global
            // effects that used to sit on their own Effects page: motion, blur source and lid fold.
            Page("desktop",delegate{DesktopStyle(theme,effective);GlobalEffects();},appearancePage);
        }
        void GlobalEffects()
        {
            Section("Motion and highlights");
            Check("Animations",Format.B(layout,"animations",true),v=>Change(()=>{if(v)layout.Remove("animations");else layout["animations"]=false;},
                v?"Bars, widgets and panels animate.":"Animations are off everywhere."));
            Explain("Hover and lyric transitions, panels opening, and bars resizing to fit their content. Windows' animation setting is always respected.");
            DesktopSwitchAnimationInspector(false);
            HighlightStrengthField();
            Section("Blur source");
            string[] blurModes={"auto","live","desktop"};
            int blurMode=Math.Max(0,Array.IndexOf(blurModes,Format.S(layout,"blurMode","auto")));
            Select("Blur source",new[]{"Auto: live on power, desktop on battery","Live-Blur","Desktop Blur"},blurMode,
                i=>Change(()=>{if(i==0)layout.Remove("blurMode");else layout["blurMode"]=blurModes[i];},"Updated the blur source."));
            Explain("Live-Blur blurs the apps behind your bars as they move, drawn by Windows. Desktop Blur blurs the wallpaper once and costs almost nothing. Desktop widgets always blur the wallpaper, which is all that is behind them. Each bar and panel can turn its own blur on or off.");
            GpuModeInspector();
            bool lidFold=LidFoldSettings.Enabled(layout);
            string lidUnavailable=LidFoldSettings.Unavailable();
            // Nothing to offer where it can't run; one that is on stays listed so it can be turned off.
            if(lidUnavailable!=null && !lidFold)return;
            Section("Lid fold");
            Check("Frost the screen as the lid closes",lidFold,v=>Change(()=>LidFoldSettings.Set(layout,v),
                v?"The screen frosts over as you close the lid.":"Lid fold is off."));
            Explain(lidUnavailable!=null?"Inactive on this device: "+lidUnavailable+".":LidFoldSettings.Describe(lidFold));
        }
        // Six pages, shown as a 3 x 2 switcher. "effects" was merged into Theme; old names still open the right page.
        internal static readonly string[] AppearancePages={"desktop","wallpaper","bars","panels","extras","apps"};
        static readonly string[] AppearancePageLabels={"Theme","Wallpaper","Bars","Start & panels","Island","App themes"};
        static string AppearancePageAlias(string page){return page=="effects" || page=="style" || page=="theme"?"desktop":page=="island"?"extras":page;}
        string appearancePage="bars",barPage="top";
        internal void ShowAppearancePage(string page)
        {
            page=AppearancePageAlias(page);
            if(!AppearancePages.Contains(page))return;
            mode="theme";appearancePage=page;Refresh();
        }
        // One framed switcher: the pages are cells of a single table (3 x 2 for six pages), like the
        // Layout | Appearance | Performance switch in the header. Each cell is a radio button, so
        // screen readers announce the group and its selected page, Tab enters the group once and the
        // arrow keys move between cells (Space or Enter opens one).
        void PageTabs(string[] keys,string[] labels,string chosen,Action<int> pick,string name,bool secondary=false,string inUse=null)
        {
            int columns=keys.Length<=4?keys.Length:keys.Length<=6?3:4;
            var grid=new UniformGrid{Columns=columns};
            string group=name+"#"+Guid.NewGuid().ToString("N");
            bool contrast=SystemParameters.HighContrast;
            var accent=Format.S(Format.EffectiveTheme(layout,null),"accent");
            for(int i=0;i<keys.Length;i++){
                int index=i;bool active=keys[i]==chosen;
                // Labels wrap instead of trimming at large text sizes; the full label is also the tooltip.
                var caption=Text(labels[i],11.5,active);caption.TextTrimming=TextTrimming.None;caption.TextWrapping=TextWrapping.Wrap;caption.TextAlignment=TextAlignment.Center;
                if(!contrast)caption.Foreground=Brush(active?"#FFFFFF":"#C8C8C8");
                var tab=new RadioButton{Content=caption,GroupName=group,IsChecked=active,ToolTip=labels[i],Margin=new Thickness(1)};
                // High contrast keeps the system radio look, which follows the chosen contrast theme.
                if(!contrast){
                    tab.Style=(Style)Side.FindResource("SegmentTab");
                    tab.BorderBrush=Brush(active?ReadableAccent(accent,"#3A3A3A",Wcag.NonText):"#DEDEDE");
                }
                AutomationProperties.SetName(tab,name+", "+labels[i]);
                // "In use" (the wallpaper source that is live) is a status, so the name stays stable.
                if(keys[i]==inUse){
                    AutomationProperties.SetItemStatus(tab,"In use");tab.ToolTip=labels[i]+" (in use)";
                    caption.Inlines.Add(new System.Windows.Documents.Run(" · in use"){FontSize=10.5,FontWeight=FontWeights.Normal});
                }
                AutomationProperties.SetPositionInSet(tab,i+1);AutomationProperties.SetSizeOfSet(tab,keys.Length);
                tab.Checked+=delegate{if(!active)pick(index);};
                grid.Children.Add(tab);
            }
            // Home and End jump to the first and last page; the arrow keys move between cells.
            grid.PreviewKeyDown+=(sender,e)=>{
                if(e.Key!=System.Windows.Input.Key.Home && e.Key!=System.Windows.Input.Key.End)return;
                var target=(RadioButton)grid.Children[e.Key==System.Windows.Input.Key.Home?0:grid.Children.Count-1];
                target.Focus();e.Handled=true;
            };
            System.Windows.Input.KeyboardNavigation.SetTabNavigation(grid,System.Windows.Input.KeyboardNavigationMode.Once);
            System.Windows.Input.KeyboardNavigation.SetDirectionalNavigation(grid,System.Windows.Input.KeyboardNavigationMode.Cycle);
            var frame=new Border{Child=grid,Padding=new Thickness(2),Margin=new Thickness(0,2,0,10),Tag="tabs",CornerRadius=new CornerRadius(11),
                BorderThickness=new Thickness(1),
                Background=contrast?SystemColors.WindowBrush:secondary?Brushes.Transparent:Brush("#161616"),
                BorderBrush=contrast?SystemColors.WindowTextBrush:Brush(secondary?"#454545":"#5A5A5A")};
            // A switcher inside a page (Top bar | Dock) is lighter, so it reads as part of the page, not a peer of it.
            if(secondary){frame.Margin=new Thickness(0,0,0,8);frame.CornerRadius=new CornerRadius(10);}
            AutomationProperties.SetName(frame,name);
            Side.Children.Add(frame);
        }
        // Builds a group of settings into its own container, visible only when it is the chosen page.
        void Page(string key,Action build,string chosen)
        {
            int start=Side.Children.Count;
            build();
            var page=new StackPanel{Visibility=key==chosen?Visibility.Visible:Visibility.Collapsed,Tag="page"};
            var added=Side.Children.Cast<UIElement>().Skip(start).ToList();
            foreach(var element in added){Side.Children.Remove(element);page.Children.Add(element);}
            Side.Children.Add(page);
        }
        void DesktopStyle(Json theme,Json effective)
        {
            Section("Style");
            Explain("Colours, font, corners and material used everywhere. Bars, panels and app themes can override them.");
            var choices=new UniformGrid { Columns=2, Margin=new Thickness(0,4,0,5) };
            var additional=new UniformGrid{Columns=2,Margin=new Thickness(0,4,0,5)};
            int selectedIndex=Format.MatchSkin(effective);
            for(int i=0;i<Format.SkinNames.Length;i++){
                string name=Format.SkinNames[i];
                var skin=Format.Skin(name);
                var content=new StackPanel();
                content.Children.Add(StyleSample(skin));
                var label=Text(name,12,i==selectedIndex);label.Margin=new Thickness(0,5,0,0);
                content.Children.Add(label);
                bool current=i==selectedIndex;
                var b=new Button {Content=content, Padding=new Thickness(7,6,7,6), Margin=new Thickness(0,0,5,6),
                    BorderThickness=new Thickness(current?2:1),
                    BorderBrush=Brush(current?ReadableAccent(Format.S(skin,"accent"),"#292929",Wcag.NonText):"#5A5A5A"), HorizontalContentAlignment=HorizontalAlignment.Stretch};
                AutomationProperties.SetName(b,name+" desktop style"+(current?", selected":""));b.ToolTip=Format.FinishNames[Array.IndexOf(Format.Finishes,Format.S(skin,"finish","soft"))];
                b.Click+=delegate{Change(()=>layout["theme"]=Format.SkinWithMaterial(name,theme),"Applied "+name+" to the desktop.");};
                (i<4?choices:additional).Children.Add(b);
            }
            Side.Children.Add(choices);
            Side.Children.Add(new Expander{Header="More styles ("+additional.Children.Count+")",Content=additional,IsExpanded=selectedIndex>=4,
                Foreground=SystemParameters.HighContrast?SystemColors.WindowTextBrush:Brush("#BABABA"),Margin=new Thickness(0,2,0,4)});
            Select("Surface finish",Format.FinishNames,Array.IndexOf(Format.Finishes,Format.S(effective,"finish","soft")),i=>Change(()=>theme["finish"]=Format.Finishes[i],"Changed surface finish."));
            SurfaceMaterialControls(Side,effective,(key,value)=>Change(()=>theme[key]=value,"Updated surface appearance."));
            Number(theme,"radius","Corner radius",0,64);
            Section("Palette");
            for(int i=0;i<Format.ColorKeys.Length;i++)ColorChoice(theme,effective,Format.ColorKeys[i],Format.ColorNames[i]);
            PaletteContrastCheck(theme,effective);
            Field("Font family",Format.S(effective,"font"),v=>Change(()=>theme["font"]=v,"Updated typeface."));
        }
        static string ColorName(string key){int i=Array.IndexOf(Format.ColorKeys,key);return i>=0?Format.ColorNames[i]:key;}
        // Text colours that fall below 4.5:1 on the bars or cards, and the nearest colours that pass.
        internal static Dictionary<string,string> PaletteContrastFixes(Json effective,List<string> problems)
        {
            var fixes=new Dictionary<string,string>();
            string[] grounds={Format.S(effective,"background"),Format.S(effective,"panel")};
            foreach(string key in new[]{"text","muted"}){
                string ink=Format.S(effective,key);
                bool failed=false;
                for(int g=0;g<grounds.Length;g++){
                    double ratio=Wcag.Ratio(ink,grounds[g]);
                    if(ratio>=Wcag.Text)continue;
                    failed=true;
                    if(problems!=null)problems.Add(ColorName(key)+" on "+ColorName(g==0?"background":"panel").ToLowerInvariant()+" is "+Wcag.Describe(ratio));
                }
                if(failed)fixes[key]=Wcag.Readable(ink,Wcag.Text,grounds);
            }
            return fixes;
        }
        void PaletteContrastCheck(Json theme,Json effective)
        {
            var problems=new List<string>();
            var fixes=PaletteContrastFixes(effective,problems);
            if(fixes.Count==0)return;
            var warning=new TextBlock{TextWrapping=TextWrapping.Wrap,FontSize=12,Margin=new Thickness(0,6,0,2),Tag="explain",
                Foreground=SystemParameters.HighContrast?SystemColors.WindowTextBrush:Brush("#FFC48A")};
            warning.Inlines.Add(new System.Windows.Documents.Run("  "){FontFamily=StudioIcons.Font});
            string message="Low contrast: "+String.Join("; ",problems)+". Text needs at least 4.5:1 to stay readable.";
            warning.Inlines.Add(new System.Windows.Documents.Run(message));
            AutomationProperties.SetName(warning,"Warning. "+message);
            Side.Children.Add(warning);
            Button("Fix text contrast",()=>Change(()=>{foreach(var fix in fixes)theme[fix.Key]=fix.Value;},
                "Adjusted "+String.Join(" and ",fixes.Keys.Select(k=>ColorName(k).ToLowerInvariant()))+" to reach 4.5:1."));
        }
        void EdgeSelector(string name,string surface)
        {
            var styles=new[]{"Floating","Flush","Melt"};
            Label(name+" shape");
            var row=new UniformGrid{Columns=3,Margin=new Thickness(0,1,0,2)};
            var theme=Format.EffectiveTheme(layout,null);
            string edge=Format.Edge(layout,surface);
            for(int i=0;i<styles.Length;i++){
                string key=Format.EdgeStyles[i],caption=styles[i];
                bool active=key==Format.EdgeStyle(layout,surface);
                var text=Text(caption,11.5,active);text.HorizontalAlignment=HorizontalAlignment.Center;
                var content=new StackPanel();content.Children.Add(EdgeSwatch(edge,key,theme));content.Children.Add(text);
                var option=new Button{Content=content,Padding=new Thickness(2,4,2,3),Margin=new Thickness(0,0,3,0),
                    Background=SystemParameters.HighContrast?SystemColors.WindowBrush:Brush(active?"#303030":"#212121"),
                    BorderThickness=new Thickness(active?2:1),
                    BorderBrush=SystemParameters.HighContrast?SystemColors.WindowTextBrush:Brush(active?ReadableAccent(Format.S(theme,"accent"),"#303030",Wcag.NonText):"#5A5A5A")};
                string hint=key=="melt"?"Curve into the screen edge":key=="flush"?"Join the screen edge with straight sides":"Leave a gap at the screen edge";
                option.ToolTip=hint;
                AutomationProperties.SetName(option,name+" shape, "+caption+(active?", selected":""));AutomationProperties.SetHelpText(option,hint);
                option.Click+=delegate{if(!active)Change(()=>layout[surface=="top"?"topBarEdgeStyle":"dockEdgeStyle"]=key,"Updated the "+name.ToLowerInvariant()+" shape.");};
                row.Children.Add(option);
            }
            Side.Children.Add(row);
        }
        static FrameworkElement EdgeSwatch(string edge,string style,Json theme)
        {
            bool vertical=Format.Vertical(edge),floating=style=="floating",hc=SystemParameters.HighContrast;
            Brush foreground=hc?SystemColors.WindowTextBrush:Brush(Format.S(theme,"muted"));
            var fill=hc?SystemColors.WindowBrush:Brush(Format.S(theme,"panel"));
            double along=vertical?22:34,depth=vertical?24:16;
            double w=vertical?depth:along,h=vertical?along:depth;
            double inset=floating?4:0;
            double x=edge=="left"?inset:edge=="right"?48-w-inset:(48-w)/2;
            double y=edge=="top"?inset:edge=="bottom"?25-h-inset:(25-h)/2;
            var image=new DrawingGroup();
            using(var g=image.Open()){
                g.DrawRectangle(hc?SystemColors.WindowBrush:Brush("#121212"),null,new Rect(0,0,48,25));
                g.PushTransform(new TranslateTransform(x,y));
                if(floating)g.DrawRoundedRectangle(fill,new Pen(foreground,1.4),new Rect(.7,.7,w-1.4,h-1.4),5.5,5.5);
                else g.DrawGeometry(fill,new Pen(foreground,1.4),EdgeShape.Contour(edge,style,w,h,7,.7,true));
                g.Pop();
            }
            image.Freeze();
            return new Image{Source=new DrawingImage(image),Stretch=Stretch.Uniform,Width=48,Height=25,Margin=new Thickness(0,0,0,3)};
        }
        static FrameworkElement StyleSample(Json skin)
        {
            var clock = new Json { {"type","clock"} };
            var face = new WidgetArt(clock,skin,true,104,36,new DateTime(2000,1,1,10,8,0)) { Width=104,Height=36 };
            return new Viewbox { Child=face, Height=31, Margin=new Thickness(0,0,0,1),
                Stretch=Stretch.Uniform, StretchDirection=StretchDirection.DownOnly, HorizontalAlignment=HorizontalAlignment.Left };
        }
        void AddSetting(Panel container,FrameworkElement control,string title,Action reset,string resetHint=null)
        {
            if(reset==null){container.Children.Add(control);return;}
            var line=new DockPanel();
            // At least 28 DIP, growing with Windows text size, so it stays an easy target.
            double size=Math.Round(28*Math.Max(1,TextScale.Factor));
            var clear=new Button{Content="↶",MinWidth=size,MinHeight=size,Padding=new Thickness(0),Margin=new Thickness(4,1,0,1),
                ToolTip=resetHint??("Inherit "+title.ToLowerInvariant()+" from the theme")};
            AutomationProperties.SetName(clear,"Reset "+title.ToLowerInvariant());
            clear.Click+=delegate{reset();};
            DockPanel.SetDock(clear,Dock.Right);line.Children.Add(clear);line.Children.Add(control);container.Children.Add(line);
        }
        void ColorChoice(Json theme,Json effective,string key,string title,Panel container=null,Action<string> commit=null,Action reset=null)
        {
            string hex=Format.S(effective,key);
            double swatch=Math.Round(15*Math.Max(1,TextScale.Factor));
            var row=new Grid();row.ColumnDefinitions.Add(new ColumnDefinition{Width=new GridLength(swatch+9)});
            row.ColumnDefinitions.Add(new ColumnDefinition());row.ColumnDefinitions.Add(new ColumnDefinition{Width=GridLength.Auto});
            var sample=new Border {Width=swatch,Height=swatch,CornerRadius=new CornerRadius(5),Background=Brush(hex),BorderThickness=new Thickness(1),BorderBrush=Brush("#666666"),HorizontalAlignment=HorizontalAlignment.Left};
            var name=Text(title,12,false);Grid.SetColumn(name,1);
            var value=Text(hex,11,false);value.Foreground=Brush("#B3B3B3");Grid.SetColumn(value,2);
            row.Children.Add(sample);row.Children.Add(name);row.Children.Add(value);
            var button=new Button{Content=row,Padding=new Thickness(7,4,7,4),Margin=new Thickness(0,1,0,1),
                HorizontalContentAlignment=HorizontalAlignment.Stretch,Background=Brush("#1C1C1C"),BorderThickness=new Thickness(0)};
            AutomationProperties.SetName(button,title+" "+hex);button.ToolTip="Change "+title.ToLowerInvariant()+" color";
            button.Click+=delegate{
                using(var dialog=new Forms.ColorDialog{FullOpen=true,Color=System.Drawing.ColorTranslator.FromHtml(hex)}){
                    var owner=new Forms.NativeWindow();
                    owner.AssignHandle(new System.Windows.Interop.WindowInteropHelper(window).Handle);
                    try{
                        if(dialog.ShowDialog(owner)!=Forms.DialogResult.OK)return;
                        var c=dialog.Color;var next=String.Format("#{0:X2}{1:X2}{2:X2}",c.R,c.G,c.B);
                        Change(()=>{if(commit!=null)commit(next);else theme[key]=next;},"Changed "+title.ToLowerInvariant()+".");
                    }finally{owner.ReleaseHandle();}
                }
            };
            AddSetting(container??Side,button,title,reset);
        }
        string expandedWidget="";
        void BarBackgroundSelector(string surface)
        {
            string name=surface=="top"?"Top bar":"Dock";
            Select(name+" background",new[]{"Separate islands","One shared bar"},Format.OneBar(layout,surface)?1:0,
                i=>Change(()=>layout[Format.BarBackdropKey(surface)]=i==1?"continuous":"islands","Updated the "+name.ToLowerInvariant()+" background."));
        }
        void BarMaterialControls(string surface)
        {
            string name=surface=="top"?"Top bar":"Dock",key=Format.BarMaterialOpacityKey(surface),blur=Format.BarBlurKey(surface);
            string label=name+" opacity (%)";
            Label(label);
            int percent=Format.BarMaterialOpacity(layout,surface);
            var field=NumberField(layout,key,label,0,100,percent);
            field.ToolTip="Background opacity of this bar, independent of desktop widgets. Text and icons keep their own opacity.";
            Action reset=null;
            if(layout.ContainsKey(key))reset=()=>Change(()=>layout.Remove(key),"Restored the look's opacity.");
            AddSetting(Side,field,name+" opacity",reset,"Use the look's opacity");
            int chosen=!layout.ContainsKey(blur)?0:Format.B(layout,blur,false)?1:2;
            Select(name+" blur",new[]{FollowThemeBlur(),"On","Off"},chosen,i=>Change(()=>{
                if(i==0)layout.Remove(blur);else layout[blur]=i==1;
            },"Updated "+name.ToLowerInvariant()+" blur."));
            BlurSourceLink();
            if(chosen==1 && percent==100 && Format.N(Format.Theme(layout),"backgroundOpacity",100)==100 &&
                (Format.OneBar(layout,surface) || Format.Each(layout).Where(w=>Format.S(w,"surface")==surface && Format.B(w,"enabled",true))
                .All(w=>Format.N(Format.EffectiveTheme(layout,w),"backgroundOpacity",100)==100)))MaterialHint(Side);
        }
        // Bars and panels name their inherited blur the same way and show what it resolves to.
        string FollowThemeBlur()
        {
            return "Follow theme ("+(Format.B(Format.EffectiveTheme(layout,null),"backdropBlur",false)?"on":"off")+")";
        }
        // Where the blur comes from is one global choice on the Theme page; every material block links to it.
        void BlurSourceLink()
        {
            string mode=Format.S(layout,"blurMode","auto");
            RelatedLink("Blur source: "+(mode=="live"?"Live-Blur":mode=="desktop"?"Desktop Blur":"Auto"),"desktop",null,"Blur source");
        }
        // The single-widget appearance inspector lives in WidgetOverrides.cs.

        void SurfaceMaterialControls(Panel container,Json effective,Action<string,object> set,Func<string,Action> reset=null)
        {
            const string title="Background opacity (%)";
            int percent=Format.N(effective,"backgroundOpacity",100);
            bool blur=Format.B(effective,"backdropBlur",false);
            var caption=Text(title,12,false);caption.Margin=new Thickness(0,7,0,3);
            container.Children.Add(caption);
            var amount=TextField(title,percent.ToString(),value=>{
                int n;
                if(!Int32.TryParse(value,out n) || n<0 || n>100){
                    Refresh();Note("Background opacity must be between 0 and 100.");return;
                }
                set("backgroundOpacity",n);
            });
            AddSetting(container,amount,"Background opacity",reset==null?null:reset("backgroundOpacity"));
            var toggle=new CheckBox{Content="Blur behind surface",IsChecked=blur};
            AutomationProperties.SetName(toggle,"Blur behind surface");
            toggle.Click+=delegate{if(!building)set("backdropBlur",toggle.IsChecked==true);};
            AddSetting(container,toggle,"Blur behind surface",reset==null?null:reset("backdropBlur"));
            if(blur && percent==100)MaterialHint(container);
        }
        void MaterialHint(Panel container)
        {
            var hint=Text("Lower background opacity to see blur.",12,false);
            hint.Foreground=SystemParameters.HighContrast?SystemColors.WindowTextBrush:Brush("#BDBDBD");
            hint.Margin=new Thickness(0,2,0,4);hint.TextTrimming=TextTrimming.None;hint.TextWrapping=TextWrapping.Wrap;
            container.Children.Add(hint);
        }
    }
}
