using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.IO;
using System.Linq;
using System.Runtime.InteropServices;
using System.Security.Cryptography;
using System.Text;
using System.Threading;
using System.Threading.Tasks;
using System.Web.Script.Serialization;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Controls.Primitives;
using System.Windows.Input;
using System.Windows.Interop;
using System.Windows.Media;
using System.Windows.Media.Imaging;
using System.Windows.Threading;
using Forms=System.Windows.Forms;

namespace DesktopStudio.Panels
{
    // A composable Start menu. Its sections (search, pinned, recent, all apps, folders, power and
    // an account line) are shown in the order the profile lists them. The app list and icons are
    // cached on disk so the menu opens with content immediately, then refreshes in the background.
    internal sealed class StartPanel
    {
        internal sealed class AppEntry{public string Id{get;set;}public string Name{get;set;}}
        internal static readonly string[] SectionNames={"user","search","pins","recent","apps","folders","power"};
        internal static readonly string[] SectionLabels={"Account","Search","Pinned","Recent","All apps","Folders","Power"};
        readonly PanelWindow panel;
        readonly TextBox search=new TextBox{FontSize=15,Padding=new Thickness(10,7,10,7)};
        readonly UniformGrid pins=new UniformGrid();
        readonly TextBlock pinHint=new TextBlock{Text="Right-click an app to pin it.",FontSize=12,TextWrapping=TextWrapping.Wrap,Margin=new Thickness(0,2,0,8)};
        readonly StackPanel results=new StackPanel(),recent=new StackPanel();
        readonly List<FrameworkElement> browsing=new List<FrameworkElement>();
        List<AppEntry> apps=new List<AppEntry>();
        readonly string pinPath,recentPath;
        static readonly string CacheDirectory=Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData),"DesktopStudio","Panels");
        static readonly string CatalogPath=Path.Combine(CacheDirectory,"apps.json"),IconDirectory=Path.Combine(CacheDirectory,"icons");
        List<string> pinned,recentIds;
        bool loaded,closed;
        int pageSize=32;
        // The "All apps" caption doubles as the search result count, read out politely while searching.
        TextBlock appsCaption;
        internal string ResultsCaption{get{return appsCaption==null?null:appsCaption.Text;}}
        internal int ResultsAnnounced{get;private set;}
        readonly Dictionary<string,Task<ImageSource>> images=new Dictionary<string,Task<ImageSource>>(StringComparer.OrdinalIgnoreCase);
        readonly SemaphoreSlim iconSlots=new SemaphoreSlim(4);
        readonly ImageSource fallbackIcon;
        internal static StartPanel Build(PanelWindow window){return new StartPanel(window);}
        // Test hooks: a fixed app list without reading the installed catalog.
        internal void UseApps(List<AppEntry> list){apps=list;loaded=true;Refresh();}
        internal static List<string> Sections(PanelWindow panel)
        {
            object value;
            if(panel.Options.TryGetValue("sections",out value) && value is System.Collections.IEnumerable && !(value is string)){
                var list=((System.Collections.IEnumerable)value).OfType<string>().Where(s=>SectionNames.Contains(s)).Distinct().ToList();
                if(list.Count>0)return list;
            }
            // Profiles from before sections were configurable.
            var legacy=new List<string>{"search"};
            bool showPins=panel.Flag("showPins",true),first=panel.Flag("pinsFirst",true);
            if(showPins && first)legacy.Add("pins");
            legacy.Add("apps");
            if(showPins && !first)legacy.Add("pins");
            return legacy;
        }
        StartPanel(PanelWindow window)
        {
            panel=window;
            string key=Program.Key(panel.Profile);
            pinPath=Path.Combine(CacheDirectory,key+".pins.json");recentPath=Path.Combine(CacheDirectory,key+".recent.json");
            fallbackIcon=AppOutline(panel.Muted);
            pinned=LoadPins(pinPath);recentIds=LoadPins(recentPath);
            search.Foreground=panel.Ink;search.CaretBrush=panel.Ink;search.Background=Brushes.Transparent;search.BorderThickness=new Thickness(0);
            System.Windows.Automation.AutomationProperties.SetName(search,"Search apps");
            var searchBox=new Border{Child=search,Background=panel.Surface,BorderBrush=panel.Muted,BorderThickness=new Thickness(1.5),CornerRadius=new CornerRadius(Math.Min(12,panel.Radius)),Margin=new Thickness(0,0,0,4)};
            search.IsKeyboardFocusedChanged+=delegate{searchBox.BorderBrush=search.IsKeyboardFocused?panel.Accent:panel.Muted;};
            pins.Columns=panel.Number("columns",4,2,6);
            pinHint.Foreground=panel.Muted;
            var order=Sections(panel);
            bool searchFirst=order.FirstOrDefault()=="search";
            foreach(var section in order){
                // Search stays fixed above the scrolling list when it comes first.
                var target=section=="search" && searchFirst?panel.HeaderControls.Children:panel.Body.Children;
                switch(section){
                    case "user":target.Add(UserLine());break;
                    case "search":target.Add(searchBox);break;
                    case "pins":Add(target,panel.Caption("Pinned"));Add(target,pins);Add(target,pinHint);break;
                    case "recent":Add(target,panel.Caption("Recent"));Add(target,recent);break;
                    case "apps":
                        appsCaption=panel.Caption("All apps");
                        System.Windows.Automation.AutomationProperties.SetLiveSetting(appsCaption,System.Windows.Automation.AutomationLiveSetting.Polite);
                        target.Add(appsCaption);target.Add(results);break;
                    case "folders":Add(target,panel.Caption("Folders"));Add(target,Folders());break;
                    case "power":Add(target,PowerRow());break;
                }
            }
            search.TextChanged+=delegate{pageSize=32;Refresh();};
            // Enter opens the result drawn with the accent outline (the first one); Down moves into the
            // results (or the first app when not searching), Up from the first app returns to search.
            search.PreviewKeyDown+=(o,e)=>{
                if(e.Key==Key.Enter){var item=DefaultResult();if(item!=null){Launch(item);e.Handled=true;}}
                else if(e.Key==Key.Down){var first=FirstApp();if(first!=null){first.Focus();e.Handled=true;}}
            };
            panel.Body.PreviewKeyDown+=(o,e)=>{
                if(e.Key==Key.Up && Keyboard.FocusedElement==FirstApp()){search.Focus();e.Handled=true;}
            };
            // Typing while an app has focus goes on searching.
            panel.Body.PreviewTextInput+=(o,e)=>{
                if(search.IsKeyboardFocused || String.IsNullOrEmpty(e.Text) || Char.IsControl(e.Text[0]))return;
                search.Focus();search.Text+=e.Text;search.CaretIndex=search.Text.Length;e.Handled=true;
            };
            KeyboardNavigation.SetDirectionalNavigation(results,KeyboardNavigationMode.Contained);
            KeyboardNavigation.SetDirectionalNavigation(pins,KeyboardNavigationMode.Contained);
            panel.BeforeEscape=delegate{if(armed==null)return false;Disarm();return true;};
            panel.Hidden+=Disarm;
            panel.Loaded+=delegate{search.Focus();};
            panel.Showing+=delegate{Disarm();search.Text="";recentIds=LoadPins(recentPath);Refresh();search.Focus();};
            panel.Closed+=delegate{closed=true;};
            // Cached catalog first, so the menu has content the moment it appears.
            var cached=LoadCatalog();
            if(cached.Count>0){apps=cached;loaded=true;Refresh();}
            Load();
        }
        // Sections other than All apps step aside while searching.
        void Add(UIElementCollection target,FrameworkElement element){target.Add(element);browsing.Add(element);}
        internal static IEnumerable<AppEntry> Filter(IEnumerable<AppEntry> entries,string term)
        {
            string query=(term??"").Trim();
            return entries.Where(a=>a.Name.IndexOf(query,StringComparison.CurrentCultureIgnoreCase)>=0)
                .OrderBy(a=>!a.Name.StartsWith(query,StringComparison.CurrentCultureIgnoreCase)).ThenBy(a=>a.Name,StringComparer.CurrentCultureIgnoreCase);
        }
        internal static List<string> LoadPins(string file)
        {
            if(!File.Exists(file))return new List<string>();
            try{return (new JavaScriptSerializer().Deserialize<List<string>>(File.ReadAllText(file))??new List<string>()).Where(id=>!String.IsNullOrWhiteSpace(id)).Distinct(StringComparer.OrdinalIgnoreCase).ToList();}
            catch(ArgumentException){return new List<string>();}catch(InvalidOperationException){return new List<string>();}catch(IOException){return new List<string>();}
        }
        internal static void SavePins(string path,List<string> ids){WriteAtomic(path,new JavaScriptSerializer().Serialize(ids));}
        static void WriteAtomic(string path,string text)
        {
            Directory.CreateDirectory(Path.GetDirectoryName(path));
            string tmp=path+"."+Guid.NewGuid().ToString("N")+".tmp";
            try{File.WriteAllText(tmp,text);if(File.Exists(path))File.Replace(tmp,path,null);else File.Move(tmp,path);}
            finally{if(File.Exists(tmp))File.Delete(tmp);}
        }
        internal static List<AppEntry> LoadCatalog(string file=null)
        {
            file=file??CatalogPath;
            try{
                if(!File.Exists(file))return new List<AppEntry>();
                var list=new JavaScriptSerializer().Deserialize<List<AppEntry>>(File.ReadAllText(file))??new List<AppEntry>();
                return list.Where(a=>a!=null && !String.IsNullOrWhiteSpace(a.Id) && !String.IsNullOrWhiteSpace(a.Name)).ToList();
            }catch(Exception){return new List<AppEntry>();}
        }
        internal static void SaveCatalog(List<AppEntry> list,string file=null)
        {
            try{WriteAtomic(file??CatalogPath,new JavaScriptSerializer().Serialize(list));}catch(Exception){}
        }
        static bool SameCatalog(List<AppEntry> a,List<AppEntry> b)
        {
            return a.Count==b.Count && a.Zip(b,(x,y)=>x.Id==y.Id && x.Name==y.Name).All(same=>same);
        }
        static void Release(object obj){if(obj!=null && Marshal.IsComObject(obj))Marshal.ReleaseComObject(obj);}
        internal static List<AppEntry> Catalog()
        {
            dynamic shell=null,folder=null,items=null;
            try{
                shell=Activator.CreateInstance(Type.GetTypeFromProgID("Shell.Application",true));
                folder=shell.NameSpace("shell:AppsFolder");if(folder==null)throw new IOException("Windows could not open the installed app list.");
                items=folder.Items();int count=items.Count;var entries=new List<AppEntry>();
                for(int i=0;i<count;i++){
                    dynamic item=null;
                    try{item=items.Item(i);string name=item.Name,id=item.ExtendedProperty("System.AppUserModel.ID") as string;
                        if(String.IsNullOrEmpty(id))id=item.Path;
                        if(!String.IsNullOrWhiteSpace(name)&&!String.IsNullOrWhiteSpace(id)&&id.IndexOf('"')<0)entries.Add(new AppEntry{Id=id,Name=name});
                    }catch(COMException){}finally{Release((object)item);}
                }
                return entries.GroupBy(a=>a.Id,StringComparer.OrdinalIgnoreCase).Select(g=>g.First())
                    .OrderBy(a=>a.Name,StringComparer.CurrentCultureIgnoreCase).ToList();
            }finally{Release((object)items);Release((object)folder);Release((object)shell);}
        }
        void Load()
        {
            if(!loaded)panel.Note("Reading installed apps…");
            var thread=new Thread(delegate(){
                try{
                    var list=Catalog();
                    if(!SameCatalog(list,LoadCatalog()))SaveCatalog(list);
                    if(!panel.Dispatcher.HasShutdownStarted)panel.Dispatcher.BeginInvoke((Action)delegate{
                        if(closed)return;panel.Note("");
                        if(loaded && SameCatalog(list,apps))return;
                        apps=list;loaded=true;Refresh();
                    });
                }
                catch(Exception e){string error=e.GetBaseException().Message;if(!panel.Dispatcher.HasShutdownStarted)panel.Dispatcher.BeginInvoke((Action)delegate{if(!closed && !loaded)panel.Note(error);});}
            });thread.IsBackground=true;thread.SetApartmentState(ApartmentState.STA);thread.Priority=ThreadPriority.BelowNormal;thread.Start();
        }
        void EditPins(Action<List<string>> edit)
        {
            try{var next=new List<string>(pinned);edit(next);SavePins(pinPath,next);pinned=next;Refresh();}
            catch(Exception e){panel.Note("Could not save pins. "+e.GetBaseException().Message);}
        }
        void Launch(AppEntry app)
        {
            try{
                if(Path.IsPathRooted(app.Id))Process.Start(new ProcessStartInfo(app.Id){UseShellExecute=true});
                else Process.Start(new ProcessStartInfo("explorer.exe","\"shell:AppsFolder\\"+app.Id+"\""){UseShellExecute=false});
                try{
                    var next=new List<string>{app.Id};next.AddRange(recentIds.Where(id=>!String.Equals(id,app.Id,StringComparison.OrdinalIgnoreCase)).Take(15));
                    SavePins(recentPath,next);recentIds=next;
                }catch(Exception){}
                panel.Close();
            }catch(Exception e){panel.Note("Could not open "+app.Name+". "+e.GetBaseException().Message);}
        }
        static void Run(string file,string arguments=null)
        {
            try{Process.Start(new ProcessStartInfo(file,arguments??""){UseShellExecute=true});}catch(Exception){}
        }
        FrameworkElement UserLine()
        {
            string name=Environment.UserName;
            var initials=new Border{Width=34,Height=34,CornerRadius=new CornerRadius(17),Background=panel.Accent,Margin=new Thickness(0,0,10,0),
                Child=new TextBlock{Text=name.Length>0?name.Substring(0,1).ToUpperInvariant():"?",Foreground=panel.Surface,FontWeight=FontWeights.SemiBold,
                    HorizontalAlignment=HorizontalAlignment.Center,VerticalAlignment=VerticalAlignment.Center}};
            var row=new DockPanel{Margin=new Thickness(0,0,0,8)};
            row.Children.Add(initials);
            row.Children.Add(new TextBlock{Text=name,FontSize=15,FontWeight=FontWeights.SemiBold,Foreground=panel.Ink,VerticalAlignment=VerticalAlignment.Center});
            return row;
        }
        Button Tile(string glyph,string label,Action action)
        {
            var content=new StackPanel{HorizontalAlignment=HorizontalAlignment.Center};
            content.Children.Add(new TextBlock{Text=glyph,FontFamily=PanelWindow.IconFont,FontSize=18,
                Foreground=panel.Ink,HorizontalAlignment=HorizontalAlignment.Center,Margin=new Thickness(0,0,0,4)});
            content.Children.Add(new TextBlock{Text=label,FontSize=12,Foreground=panel.Muted,HorizontalAlignment=HorizontalAlignment.Center,TextTrimming=TextTrimming.CharacterEllipsis});
            var button=new Button{Content=content,Padding=new Thickness(4,8,4,8)};
            if(action!=null)button.Click+=delegate{Disarm();action();panel.Close();};
            System.Windows.Automation.AutomationProperties.SetName(button,label);button.ToolTip=label;
            return button;
        }
        FrameworkElement Folders()
        {
            var grid=new UniformGrid{Columns=Math.Max(3,pins.Columns)};
            Func<Environment.SpecialFolder,string> special=Environment.GetFolderPath;
            string user=Environment.GetFolderPath(Environment.SpecialFolder.UserProfile);
            grid.Children.Add(Tile("","Files",()=>Run("explorer.exe")));
            grid.Children.Add(Tile("","Documents",()=>Run(special(Environment.SpecialFolder.MyDocuments))));
            grid.Children.Add(Tile("","Downloads",()=>Run(Path.Combine(user,"Downloads"))));
            grid.Children.Add(Tile("","Pictures",()=>Run(special(Environment.SpecialFolder.MyPictures))));
            grid.Children.Add(Tile("","Music",()=>Run(special(Environment.SpecialFolder.MyMusic))));
            grid.Children.Add(Tile("","Settings",()=>Run("ms-settings:")));
            return grid;
        }
        // Lock and Sleep act at once, as in Windows. Sign out, Restart and Shut down ask for a second
        // press of the same tile (mouse, Enter or Space) within five seconds; Esc or any other action cancels.
        FrameworkElement PowerRow()
        {
            var grid=new UniformGrid{Columns=5,Margin=new Thickness(0,8,0,0)};
            grid.Children.Add(Tile("\uE72E","Lock",()=>LockWorkStation()));
            grid.Children.Add(Tile("\uE708","Sleep",Sleep));
            grid.Children.Add(ConfirmTile("\uE748","Sign out","sign out",()=>Run("shutdown.exe","/l")));
            grid.Children.Add(ConfirmTile("\uE777","Restart","restart",()=>Run("shutdown.exe","/r /t 0")));
            grid.Children.Add(ConfirmTile("\uE7E8","Shut down","shut down",()=>Run("shutdown.exe","/s /t 0")));
            return grid;
        }
        // The panel closes first so the desktop is what Windows shows when it wakes.
        void Sleep()
        {
            panel.Dispatcher.BeginInvoke((Action)delegate{
                try{if(!Forms.Application.SetSuspendState(Forms.PowerState.Suspend,false,false))Run("ms-settings:powersleep");}
                catch(Exception){Run("ms-settings:powersleep");}
            },DispatcherPriority.Background);
        }
        Button armed;
        DispatcherTimer disarm;
        internal Button ConfirmTile(string glyph,string label,string verb,Action action)
        {
            var button=Tile(glyph,label,null);
            var caption=(TextBlock)((StackPanel)button.Content).Children[1];
            string prompt="Click again to "+verb;
            button.Click+=delegate{
                if(armed==button){Disarm();action();panel.Close();return;}
                Disarm();
                armed=button;
                caption.Text="Confirm";caption.Foreground=panel.Ink;caption.FontWeight=FontWeights.SemiBold;
                button.BorderBrush=panel.Accent;button.ToolTip=prompt;
                System.Windows.Automation.AutomationProperties.SetName(button,label+", "+prompt);
                System.Windows.Automation.AutomationProperties.SetItemStatus(button,"Waiting for confirmation");
                panel.Note(prompt+". Esc cancels.");
                if(disarm==null){disarm=new DispatcherTimer{Interval=TimeSpan.FromSeconds(5)};disarm.Tick+=delegate{Disarm();};}
                disarm.Stop();disarm.Start();
            };
            button.Tag=new Action(delegate{
                caption.Text=label;caption.Foreground=panel.Muted;caption.FontWeight=FontWeights.Normal;
                button.ClearValue(Control.BorderBrushProperty);button.ToolTip=label;
                System.Windows.Automation.AutomationProperties.SetName(button,label);
                System.Windows.Automation.AutomationProperties.SetItemStatus(button,"");
            });
            return button;
        }
        internal bool Armed{get{return armed!=null;}}
        void Disarm()
        {
            if(disarm!=null)disarm.Stop();
            if(armed==null)return;
            var reset=armed.Tag as Action;armed=null;
            if(reset!=null)reset();
            panel.Note("");
        }        [DllImport("user32.dll")]static extern bool LockWorkStation();
        MenuItem Item(string label,Action action){var m=new MenuItem{Header=label};m.Click+=delegate{action();};return m;}
        static ImageSource AppOutline(Brush ink)
        {
            var drawing=new DrawingGroup();
            using(var context=drawing.Open()){
                var pen=new Pen(ink,1.8){LineJoin=PenLineJoin.Round};
                context.DrawRectangle(Brushes.Transparent,null,new Rect(0,0,24,24));
                context.DrawRoundedRectangle(null,pen,new Rect(2.5,4.5,19,15),2.5,2.5);
                context.DrawLine(pen,new Point(3,9),new Point(21,9));
            }
            var image=new DrawingImage(drawing);
            if(image.CanFreeze)image.Freeze();
            return image;
        }
        Button AppButton(AppEntry app,bool pin)
        {
            var button=panel.ActionButton("",()=>Launch(app));button.ToolTip=app.Name;
            System.Windows.Automation.AutomationProperties.SetName(button,app.Name);
            button.Padding=pin?new Thickness(4,6,4,6):new Thickness(10,6,8,6);
            button.HorizontalContentAlignment=HorizontalAlignment.Stretch;
            if(pin)button.VerticalContentAlignment=VerticalAlignment.Top;
            var row=new Grid();
            var label=new TextBlock{Text=app.Name,TextTrimming=TextTrimming.CharacterEllipsis,VerticalAlignment=VerticalAlignment.Center};
            if(pin){
                label.TextAlignment=TextAlignment.Center;label.TextWrapping=TextWrapping.WrapWithOverflow;
                label.LineHeight=Math.Ceiling(panel.FontSize*1.35);
                label.LineStackingStrategy=LineStackingStrategy.BlockLineHeight;label.MaxHeight=label.LineHeight*2;
            }
            if(panel.Flag("showIcons",true)){
                int size=panel.Number("iconSize",pin?24:18,12,48);
                var image=new Image{Source=fallbackIcon,Width=size,Height=size,
                    Margin=pin?new Thickness(0,0,0,4):new Thickness(0,0,10,0)};
                RenderOptions.SetBitmapScalingMode(image,BitmapScalingMode.HighQuality);
                if(pin){
                    row.RowDefinitions.Add(new RowDefinition{Height=GridLength.Auto});
                    row.RowDefinitions.Add(new RowDefinition{Height=GridLength.Auto});
                    Grid.SetRow(label,1);
                }else{
                    row.ColumnDefinitions.Add(new ColumnDefinition{Width=GridLength.Auto});
                    row.ColumnDefinitions.Add(new ColumnDefinition());
                    Grid.SetColumn(label,1);
                }
                row.Children.Add(image);BindIcon(image,app.Id);
            }
            row.Children.Add(label);button.Content=row;
            int index=pinned.IndexOf(app.Id);var menu=new ContextMenu();
            if(index<0)menu.Items.Add(Item("Pin to Start",()=>EditPins(list=>list.Add(app.Id))));
            else{
                menu.Items.Add(Item("Unpin from Start",()=>EditPins(list=>list.Remove(app.Id))));
                if(index>0)menu.Items.Add(Item("Move earlier",()=>EditPins(list=>{list.RemoveAt(index);list.Insert(index-1,app.Id);})));
                if(index<pinned.Count-1)menu.Items.Add(Item("Move later",()=>EditPins(list=>{list.RemoveAt(index);list.Insert(index+1,app.Id);})));
            }
            button.ContextMenu=menu;return button;
        }
        AppEntry Find(string id){return apps.FirstOrDefault(a=>String.Equals(a.Id,id,StringComparison.OrdinalIgnoreCase));}
        Button defaultButton;
        internal Button DefaultButton{get{return defaultButton;}}
        // What Enter in search opens: the outlined first result.
        internal AppEntry DefaultResult(){return search.Text.Trim().Length==0?null:Filter(apps,search.Text).FirstOrDefault();}
        // The first app button in reading order: the results while searching, otherwise the first visible section.
        internal Button FirstApp()
        {
            if(search.Text.Trim().Length>0)return FirstButton(results);
            return FirstButton(panel.Body);
        }
        static Button FirstButton(DependencyObject root)
        {
            var element=root as UIElement;
            if(element!=null && element.Visibility!=Visibility.Visible)return null;
            var button=root as Button;
            if(button!=null)return button.IsEnabled?button:null;
            foreach(var child in LogicalTreeHelper.GetChildren(root).OfType<DependencyObject>()){
                var found=FirstButton(child);
                if(found!=null)return found;
            }
            return null;
        }
        internal TextBox Search{get{return search;}}
        void Refresh()
        {
            if(!loaded)return;
            bool searching=search.Text.Trim().Length>0;
            foreach(var element in browsing)element.Visibility=searching?Visibility.Collapsed:Visibility.Visible;
            pins.Children.Clear();results.Children.Clear();recent.Children.Clear();
            foreach(var id in pinned){var app=Find(id);if(app!=null)pins.Children.Add(AppButton(app,true));}
            pinHint.Visibility=pins.Children.Count==0 && !searching?Visibility.Visible:Visibility.Collapsed;
            foreach(var id in recentIds.Take(panel.Number("recentCount",4,1,12))){var app=Find(id);if(app!=null)recent.Children.Add(AppButton(app,false));}
            if(recent.Children.Count==0)recent.Children.Add(new TextBlock{Text="Apps you open appear here.",Foreground=panel.Muted,FontSize=12,Margin=new Thickness(0,2,0,8)});
            var found=Filter(apps,search.Text).Take(pageSize+1).ToList();
            bool grid=panel.Flag("appGrid",false);
            Panel list=results;
            if(grid){list=new UniformGrid{Columns=pins.Columns};results.Children.Add(list);}
            defaultButton=null;
            foreach(var app in found.Take(pageSize)){
                var button=AppButton(app,grid);
                // While searching, the result Enter opens is outlined in the accent and says so.
                if(searching && defaultButton==null){
                    defaultButton=button;
                    button.BorderBrush=panel.Accent;
                    System.Windows.Automation.AutomationProperties.SetItemStatus(button,"Default, press Enter to open");
                    System.Windows.Automation.AutomationProperties.SetHelpText(button,"Press Enter in search to open "+app.Name);
                    button.ToolTip=app.Name+" (Enter)";
                }
                list.Children.Add(button);
            }
            if(found.Count>pageSize)results.Children.Add(panel.ActionButton("Show more apps",()=>{pageSize+=32;Refresh();}));
            if(found.Count==0)results.Children.Add(new TextBlock{Text=searching?"No matching apps":"No installed apps found",Foreground=panel.Muted});
            if(appsCaption!=null){
                string caption="All apps";
                if(searching){
                    int total=found.Count>pageSize?Filter(apps,search.Text).Count():found.Count;
                    caption=total==0?"No results":total==1?"1 result":total+" results";
                }
                if(appsCaption.Text!=caption){
                    appsCaption.Text=caption;
                    if(searching){
                        ResultsAnnounced++;
                        var peer=System.Windows.Automation.Peers.UIElementAutomationPeer.FromElement(appsCaption)??System.Windows.Automation.Peers.UIElementAutomationPeer.CreatePeerForElement(appsCaption);
                        if(peer!=null)peer.RaiseAutomationEvent(System.Windows.Automation.Peers.AutomationEvents.LiveRegionChanged);
                    }
                }
            }
        }
        async void BindIcon(Image image,string id)
        {
            Task<ImageSource> task;
            if(!images.TryGetValue(id,out task)){task=LoadIcon(id);images[id]=task;}
            try{var source=await task;if(!closed && source!=null)image.Source=source;}catch(Exception){}
        }
        static string IconFile(string id)
        {
            using(var hash=SHA1.Create())
                return Path.Combine(IconDirectory,BitConverter.ToString(hash.ComputeHash(Encoding.UTF8.GetBytes(id.ToUpperInvariant()))).Replace("-","")+".png");
        }
        async Task<ImageSource> LoadIcon(string id)
        {
            await iconSlots.WaitAsync().ConfigureAwait(false);
            try{return await Task.Run(()=>CachedIcon(id)).ConfigureAwait(false);}finally{iconSlots.Release();}
        }
        // Icons are read from the disk cache; a missing icon is extracted once and saved.
        static ImageSource CachedIcon(string id)
        {
            string file=IconFile(id);
            try{
                if(File.Exists(file)){
                    var image=new BitmapImage();
                    using(var stream=new MemoryStream(File.ReadAllBytes(file))){
                        image.BeginInit();image.CacheOption=BitmapCacheOption.OnLoad;image.StreamSource=stream;image.EndInit();
                    }
                    image.Freeze();return image;
                }
            }catch(Exception){}
            var source=ShellIcon(id) as BitmapSource;
            if(source!=null){
                try{
                    Directory.CreateDirectory(IconDirectory);
                    var encoder=new PngBitmapEncoder();encoder.Frames.Add(BitmapFrame.Create(source));
                    string tmp=file+"."+Guid.NewGuid().ToString("N")+".tmp";
                    using(var stream=File.Create(tmp))encoder.Save(stream);
                    if(File.Exists(file))File.Delete(tmp);else File.Move(tmp,file);
                }catch(Exception){}
            }
            return source;
        }
        [StructLayout(LayoutKind.Sequential,CharSet=CharSet.Unicode)]struct Info{public IntPtr icon;public int index;public uint attributes;
            [MarshalAs(UnmanagedType.ByValTStr,SizeConst=260)]public string name;[MarshalAs(UnmanagedType.ByValTStr,SizeConst=80)]public string type;}
        [DllImport("shell32.dll",CharSet=CharSet.Unicode)]static extern int SHParseDisplayName(string name,IntPtr bind,out IntPtr id,uint flags,IntPtr attrs);
        [DllImport("shell32.dll",CharSet=CharSet.Unicode)]static extern IntPtr SHGetFileInfo(IntPtr item,uint attr,ref Info info,uint size,uint flags);
        [DllImport("user32.dll")]static extern bool DestroyIcon(IntPtr h);
        static ImageSource ShellIcon(string id)
        {
            IntPtr item;string path=Path.IsPathRooted(id)?id:@"shell:AppsFolder\"+id;
            if(SHParseDisplayName(path,IntPtr.Zero,out item,0,IntPtr.Zero)<0 || item==IntPtr.Zero)return null;
            var info=new Info();
            try{if(SHGetFileInfo(item,0,ref info,(uint)Marshal.SizeOf(info),0x108)==IntPtr.Zero||info.icon==IntPtr.Zero)return null;
                var bitmap=Imaging.CreateBitmapSourceFromHIcon(info.icon,Int32Rect.Empty,BitmapSizeOptions.FromEmptyOptions());bitmap.Freeze();return bitmap;}
            finally{if(info.icon!=IntPtr.Zero)DestroyIcon(info.icon);Marshal.FreeCoTaskMem(item);}
        }
        internal static void Test()
        {
            string dir=Path.Combine(Path.GetTempPath(),"ds-start-"+Guid.NewGuid().ToString("N"));
            try{
                string file=Path.Combine(dir,"apps.json");
                var list=new List<AppEntry>{new AppEntry{Id="a.exe",Name="Alpha"},new AppEntry{Id="b!App",Name="Beta"}};
                SaveCatalog(list,file);
                var back=LoadCatalog(file);
                if(!SameCatalog(list,back))throw new Exception("The Start menu app cache did not round trip.");
                File.WriteAllText(file,"not json");
                if(LoadCatalog(file).Count!=0)throw new Exception("A damaged app cache must be ignored.");
            }finally{try{Directory.Delete(dir,true);}catch(Exception){}}
        }
    }
}
