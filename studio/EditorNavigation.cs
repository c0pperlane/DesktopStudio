using System;
using System.Collections.Generic;
using System.Linq;
using System.Windows;
using System.Windows.Automation;
using System.Windows.Controls;
using System.Windows.Controls.Primitives;
using Json=System.Collections.Generic.Dictionary<string,object>;

namespace DesktopStudio
{
    // Finding things in Studio: settings search, a wider settings panel and sorting.
    internal sealed partial class Editor
    {
        internal static readonly string[] LibrarySorts={"Groups","A–Z"};
        internal static readonly string[] PlacedSorts={"Order","Name","Surface"};
        int librarySort,placedSort;
        static readonly string[] LayoutPages={"general","taskbar","snapping","startup"};
        static readonly string[] LayoutPageLabels={"General","Taskbar","Snap","Startup"};
        static readonly string[] QmlPages={"overview","appearance","tiling","lock"};
        static readonly string[] QmlPageLabels={"General","Style","Tiling","Lock"};
        string layoutPage="general",qmlPage="overview";
        bool wideInspector;

        void HookNavigation()
        {
            Get<Button>("LibrarySort").Click+=delegate{librarySort=(librarySort+1)%LibrarySorts.Length;Library();};
            Get<Button>("PlacedSort").Click+=delegate{placedSort=(placedSort+1)%PlacedSorts.Length;Refresh();};
            Get<TextBox>("SettingsSearch").TextChanged+=delegate{RebuildInspector();};
            Get<TextBox>("SettingsSearch").KeyDown+=(s,e)=>{
                if(e.Key==System.Windows.Input.Key.Escape && Get<TextBox>("SettingsSearch").Text.Length>0){
                    Get<TextBox>("SettingsSearch").Text="";e.Handled=true;
                }
            };
            Get<Button>("WideBtn").Click+=delegate{SetWideInspector(!wideInspector);};
            // Large Windows text sizes start with the wide settings panel so labels fit.
            SetWideInspector(TextScale.Read()>1.25);
        }

        void SetWideInspector(bool wide)
        {
            wideInspector=wide;
            // The width itself follows the window (EditorShell PlanColumns), so the wide panel never
            // pushes the preview, or this button, out of a narrow window.
            ApplyShellLayout();
            var button=Get<Button>("WideBtn");
            button.Content=wide?"":"";
            button.ToolTip=wide?"Narrow the settings panel":"Widen the settings panel";
            AutomationProperties.SetName(button,wide?"Narrow settings panel":"Widen settings panel");
        }

        void RebuildInspector()
        {
            if(building)return;
            building=true;
            var focus=FocusMemory.Capture(Side);
            try{
                if(mode=="qml")PaintQmlWorkspace(Format.S(Format.EffectiveTheme(layout,null),"accent"));
                Inspector();ApplySettingsFilter();TextScale.ApplyTree(window);
            }finally{building=false;}
            FocusMemory.Restore(Side,focus);
        }

        string SettingsQuery{get{var box=Get<TextBox>("SettingsSearch");return box==null?"":box.Text.Trim();}}

        // While searching, every page is shown and only matching settings stay visible,
        // each with its label, explanation and section title.
        void ApplySettingsFilter()
        {
            string query=SettingsQuery;
            if(query.Length==0)return;
            var words=query.Split(new[]{' '},StringSplitOptions.RemoveEmptyEntries);
            // Search reaches every view: the other views are built off-screen and offered as links.
            var elsewhere=query.Length>=2?ViewsMatching(words):new List<string>();
            bool found=FilterSettings(Side,words,false);
            if(!found){
                var none=Text(elsewhere.Count>0?"No settings match \u201C"+query+"\u201D in this view.":"No settings match \u201C"+query+"\u201D. Press Esc to clear the search.",12,false);
                none.TextWrapping=TextWrapping.Wrap;none.TextTrimming=TextTrimming.None;none.Margin=new Thickness(0,6,0,0);
                none.Foreground=Brush("#BDBDBD");
                Side.Children.Add(none);
            }
            if(elsewhere.Count>0){
                var also=Text(found?"Also found in":"Found in",12,true);also.Margin=new Thickness(0,found?16:10,0,2);also.Foreground=Brush("#CDCDCD");
                Side.Children.Add(also);
                foreach(string view in elsewhere){
                    string target=view;
                    var link=new Button{Content=ViewTitle(view)+"  →",HorizontalAlignment=HorizontalAlignment.Stretch,HorizontalContentAlignment=HorizontalAlignment.Left,Margin=new Thickness(0,4,0,0)};
                    AutomationProperties.SetName(link,"Show matches in "+ViewTitle(view));
                    link.Click+=delegate{ShowView(target,false);};
                    Side.Children.Add(link);
                }
            }
        }

        static string ViewTitle(string view){return view=="qml"?"QML Dotfiles":view=="theme"?"Appearance":view=="performance"?"Performance":"Layout settings";}

        // Views other than the one on screen that contain a matching setting. Layout settings count as
        // another view while a widget's settings are shown.
        List<string> ViewsMatching(string[] words)
        {
            var hits=new List<string>();
            string keepMode=mode;var keepIds=selectedIds.ToList();
            try{
                foreach(string view in new[]{"layout","theme","performance","qml"}){
                    if(view==keepMode && !(view=="layout" && keepIds.Count>0))continue;
                    mode=view;if(view=="layout")selectedIds.Clear();
                    Side.Children.Clear();Inspector();
                    if(FilterSettings(Side,words,false))hits.Add(view);
                }
            }finally{
                mode=keepMode;selectedIds.Clear();selectedIds.UnionWith(keepIds);
                Side.Children.Clear();Inspector();
            }
            return hits;
        }

        static bool Matches(string text,string[] words)
        {
            return words.All(word=>text.IndexOf(word,StringComparison.CurrentCultureIgnoreCase)>=0);
        }

        // All readable words of a control: captions, automation names, tooltips and list items.
        static string SearchText(DependencyObject element)
        {
            var parts=new List<string>();
            Action<DependencyObject> walk=null;
            walk=node=>{
                var text=node as TextBlock;if(text!=null)parts.Add(text.Text);
                var fe=node as FrameworkElement;
                if(fe!=null){
                    parts.Add(AutomationProperties.GetName(fe));
                    if(fe.ToolTip is string)parts.Add((string)fe.ToolTip);
                }
                var content=node as ContentControl;
                if(content!=null && content.Content is string)parts.Add((string)content.Content);
                var header=node as HeaderedContentControl;
                if(header!=null && header.Header is string)parts.Add((string)header.Header);
                var list=node as ItemsControl;
                if(list!=null)foreach(var item in list.Items)if(item is string)parts.Add((string)item);
                foreach(object child in LogicalTreeHelper.GetChildren(node)){
                    var d=child as DependencyObject;if(d!=null)walk(d);
                }
            };
            walk(element);
            return String.Join(" ",parts.Where(p=>!String.IsNullOrEmpty(p)));
        }

        static void Show(UIElement element,bool visible){element.Visibility=visible?Visibility.Visible:Visibility.Collapsed;}

        // Returns whether anything inside the panel stays visible.
        bool FilterSettings(Panel panel,string[] words,bool showAll)
        {
            var items=panel.Children.Cast<UIElement>().ToList();
            bool any=false;
            FrameworkElement section=null;bool sectionAll=showAll,sectionAny=false;
            Action closeSection=()=>{if(section!=null)Show(section,sectionAny);};
            for(int i=0;i<items.Count;i++){
                var element=items[i];
                var framed=element as FrameworkElement;
                string tag=framed==null?null:framed.Tag as string;
                if(tag=="heading")continue;
                if(tag=="tabs"){Show(element,false);continue;}
                if(tag=="section"){
                    closeSection();
                    section=(FrameworkElement)element;
                    sectionAll=showAll || Matches(SearchText(element),words);sectionAny=false;
                    continue;
                }
                // A label belongs to the control right after it; an explanation to the control before it.
                var block=new List<UIElement>{element};
                if(tag=="label" && i+1<items.Count){
                    var following=items[i+1] as FrameworkElement;
                    string nextTag=following==null?null:following.Tag as string;
                    if(nextTag!="section" && nextTag!="label" && nextTag!="heading")block.Add(items[++i]);
                }
                while(i+1<items.Count && items[i+1] is FrameworkElement && ((FrameworkElement)items[i+1]).Tag as string=="explain")block.Add(items[++i]);
                bool shown;
                var inner=element as Panel;
                if(tag=="page" && inner!=null)shown=FilterSettings(inner,words,sectionAll);
                else{
                    var expander=block.OfType<Expander>().FirstOrDefault();
                    bool match=sectionAll || Matches(String.Join(" ",block.Select(b=>SearchText(b))),words);
                    if(!match && expander!=null && expander.Content is Panel){
                        match=FilterSettings((Panel)expander.Content,words,false);
                    }
                    if(match && expander!=null)expander.IsExpanded=true;
                    shown=match;
                }
                foreach(var b in block)Show(b,shown);
                if(shown){any=true;sectionAny=true;}
            }
            closeSection();
            return any;
        }

        IEnumerable<int> LibraryOrder()
        {
            var indices=Enumerable.Range(0,Format.Items.GetLength(0));
            if(librarySort==1)return indices.OrderBy(i=>Format.Items[i,1],StringComparer.CurrentCultureIgnoreCase).ToList();
            return indices;
        }

        IEnumerable<Json> PlacedOrder(IEnumerable<Json> widgets)
        {
            var list=widgets.ToList();
            if(placedSort==1)return list.OrderBy(w=>Format.Label(Format.S(w,"type")),StringComparer.CurrentCultureIgnoreCase).ToList();
            if(placedSort==2)return list.Select((w,i)=>new{w,i})
                .OrderBy(x=>Array.IndexOf(Format.Surfaces,Format.S(x.w,"surface"))).ThenBy(x=>x.i).Select(x=>x.w).ToList();
            return list;
        }

        internal void TestNavigation()
        {
            string oldMode=mode,oldSelected=selected;
            // Task name and button width limits, and icon-only bar buttons.
            if(BarPreviewSizing.ShortName("Visual Studio Code",8)!="Visual…" || BarPreviewSizing.ShortName("Files",8)!="Files")
                throw new Exception("Task names must shorten with an ellipsis.");
            var probe=Format.Parse(Format.JsonText(layout));
            var apps=Format.Widget("tasks","dock","center",400,36);
            Format.Widgets(probe).Add(apps);
            foreach(var bad in new[]{new object[]{"taskLabelMaxChars",3},new object[]{"taskButtonMaxWidth",401}}){
                apps[(string)bad[0]]=bad[1];bool refused=false;
                try{Format.Parse(Format.JsonText(probe));}catch(FormatException){refused=true;}
                if(!refused)throw new Exception("Studio accepted an invalid "+bad[0]+".");
                apps.Remove((string)bad[0]);
            }
            apps["taskLabelMaxChars"]=12;apps["taskButtonMaxWidth"]=140;Format.Parse(Format.JsonText(probe));
            if(new BarPreviewSizing.TaskMetrics(apps).Span!=140)throw new Exception("The preview ignored the button width limit.");
            var start=Format.Widget("startMenu","dock","left",82,36);start["showLabel"]=false;
            var clock=Format.Widget("clock","dock","right",82,36);clock["showLabel"]=false;
            if(!Format.IconOnlyItem(start) || Format.IconOnlyItem(clock))throw new Exception("Only bar buttons can hide their label.");
            try{
                // Settings search keeps matching rows with their labels and hides everything else.
                mode="theme";appearancePage="bars";Refresh();
                Get<TextBox>("SettingsSearch").Text="blur";
                var combos=MergedElements(Side).OfType<ComboBox>().Where(IsShownInTree).Select(c=>AutomationProperties.GetName(c)).ToList();
                if(!combos.Contains("Top bar blur") || !combos.Contains("Dock blur") || combos.Contains("Top bar background") ||
                   MergedElements(Side).OfType<FrameworkElement>().Any(g=>g.Tag as string=="tabs" && IsShownInTree(g)))
                    throw new Exception("Settings search must show matching settings from every page: "+String.Join(", ",combos));
                if(!MergedElements(Side).OfType<TextBlock>().Any(t=>t.Tag as string=="label" && t.Text=="Top bar blur" && IsShownInTree(t)))
                    throw new Exception("A matching setting must keep its label.");
                Get<TextBox>("SettingsSearch").Text="zzzz-no-setting";
                if(!MergedElements(Side).OfType<TextBlock>().Any(t=>t.Text.StartsWith("No settings match",StringComparison.Ordinal)))
                    throw new Exception("An empty search must say so.");
                Get<TextBox>("SettingsSearch").Text="";
                if(!MergedElements(Side).OfType<FrameworkElement>().Any(g=>g.Tag as string=="tabs" && IsShownInTree(g)))
                    throw new Exception("Clearing the search must restore the page tabs.");
                // Wider settings panel.
                SetWideInspector(false);
                double narrowWidth=((ColumnDefinition)window.FindName("InspectorColumn")).Width.Value;SetWideInspector(true);if(((ColumnDefinition)window.FindName("InspectorColumn")).Width.Value<=narrowWidth)throw new Exception("The settings panel did not widen.");
                SetWideInspector(false);
                // Library A–Z and placed-widget sorting.
                librarySort=1;Library();
                var names=Get<StackPanel>("Library").Children.OfType<Button>().Select(b=>AutomationProperties.GetName(b)).ToList();
                if(names.Count<10 || !names.SequenceEqual(names.OrderBy(n=>n,StringComparer.CurrentCultureIgnoreCase)) ||
                   Get<StackPanel>("Library").Children.OfType<TextBlock>().Any())
                    throw new Exception("The A–Z library must be one sorted list.");
                librarySort=0;Library();
                if(!Get<StackPanel>("Library").Children.OfType<TextBlock>().Any())throw new Exception("Grouped library lost its headings.");
                mode="layout";selected="";placedSort=1;Refresh();
                var chips=Get<WrapPanel>("Placed").Children.OfType<Button>().Select(b=>(string)b.Content).ToList();
                if(!chips.SequenceEqual(chips.OrderBy(n=>n,StringComparer.CurrentCultureIgnoreCase)))throw new Exception("Placed widgets did not sort by name.");
                placedSort=0;
            }finally{
                Get<TextBox>("SettingsSearch").Text="";librarySort=0;placedSort=0;SetWideInspector(false);
                mode=oldMode;selected=oldSelected;Library();Refresh();
            }
        }

        // Visible in its own tree, even when the window itself is hidden during self-tests.
        static bool IsShownInTree(FrameworkElement element)
        {
            DependencyObject node=element;
            while(node!=null){
                var ui=node as UIElement;
                if(ui!=null && ui.Visibility!=Visibility.Visible)return false;
                var fe=node as FrameworkElement;
                if(fe!=null && fe.Name=="Inspector")return true;
                node=LogicalTreeHelper.GetParent(node);
                if(node==null && fe!=null)node=fe.Parent;
            }
            return true;
        }
    }
}
