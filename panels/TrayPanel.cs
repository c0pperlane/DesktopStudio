using System;
using System.Collections.Generic;
using System.Linq;
using System.Runtime.InteropServices;
using System.Threading.Tasks;
using System.Windows.Automation;
using System.Windows.Controls;
using Forms=System.Windows.Forms;
namespace DesktopStudio.Panels
{
    internal static class TrayPanel
    {
        [DllImport("user32.dll",CharSet=CharSet.Unicode)] static extern IntPtr FindWindow(string cls,string name);
        [DllImport("user32.dll",CharSet=CharSet.Unicode)] static extern IntPtr FindWindowEx(IntPtr parent,IntPtr after,string cls,string name);        delegate bool ChildProc(IntPtr hwnd,IntPtr data);
        [DllImport("user32.dll")] static extern bool EnumChildWindows(IntPtr parent,ChildProc proc,IntPtr data);
        [DllImport("user32.dll",CharSet=CharSet.Unicode)] static extern int GetClassName(IntPtr hwnd,System.Text.StringBuilder name,int size);
        sealed class Item { internal string Name; internal Action Open; }
        // Windows 11 hosts the taskbar and overflow icons in XAML islands. UI Automation does not
        // always descend into an island from its Win32 owner, so query each island host directly.
        static List<IntPtr> XamlHosts(IntPtr owner)
        {
            var hosts=new List<IntPtr>();
            if(owner==IntPtr.Zero)return hosts;
            ChildProc visit=delegate(IntPtr hwnd,IntPtr data){
                var name=new System.Text.StringBuilder(128);GetClassName(hwnd,name,128);
                if(name.ToString()=="Windows.UI.Input.InputSite.WindowClass")hosts.Add(hwnd);
                return true;
            };
            EnumChildWindows(owner,visit,IntPtr.Zero);GC.KeepAlive(visit);
            return hosts;
        }
        internal static string Label(string name)
        {
            // Tooltips can span several lines, such as an input indicator with its switch hint.
            var first=(name??"").Replace("\r","").Split('\n')[0];
            return new string(first.Where(c=>!Char.IsControl(c) && c!='‎' && c!='‏').ToArray()).Trim();
        }
        static List<Item> Collect()
        {
            var result=new List<Item>();var seen=new HashSet<string>();
            var taskbar=FindWindow("Shell_TrayWnd",null);
            var overflow=FindWindow("TopLevelWindowForOverflowXamlIsland",null);
            var shellHosts=new HashSet<IntPtr>(XamlHosts(taskbar).Concat(XamlHosts(overflow))){taskbar};
            var handles=new[]{FindWindowEx(taskbar,IntPtr.Zero,"TrayNotifyWnd",null),FindWindow("NotifyIconOverflowWindow",null),overflow}.Concat(shellHosts);
            foreach(var hwnd in handles.Where(h=>h!=IntPtr.Zero).Distinct()){
                AutomationElementCollection nodes;
                try{
                    var root=AutomationElement.FromHandle(hwnd);
                    nodes=root.FindAll(TreeScope.Descendants,new OrCondition(
                        new PropertyCondition(AutomationElement.ControlTypeProperty,ControlType.Button),
                        new PropertyCondition(AutomationElement.ControlTypeProperty,ControlType.MenuItem),
                        new PropertyCondition(AutomationElement.ClassNameProperty,"SystemTray.NormalIconView")));
                }catch(ElementNotAvailableException){continue;}
                foreach(AutomationElement node in nodes){
                    try{
                        var info=node.Current;var label=Label(info.Name);
                        if(label.Length==0 || !info.IsEnabled || seen.Contains(label))continue;
                        // Taskbar islands also hold Start and the running-app buttons. Windows 11 marks app
                        // notification icons "NotifyItemIcon"; "Show Hidden Icons", the clock, volume and
                        // other system buttons are "SystemTrayIcon" and are not apps.
                        if(shellHosts.Contains(hwnd) && info.AutomationId!="NotifyItemIcon")continue;
                        object pattern;Action action;
                        if(node.TryGetCurrentPattern(InvokePattern.Pattern,out pattern))action=((InvokePattern)pattern).Invoke;
                        else if(node.TryGetCurrentPattern(ExpandCollapsePattern.Pattern,out pattern))action=((ExpandCollapsePattern)pattern).Expand;
                        else continue;
                        result.Add(new Item{Name=label,Open=action});seen.Add(label);
                    }catch(ElementNotAvailableException){}catch(InvalidOperationException){}
                }
            }
            return result;
        }
        // Names a tray button may carry for an executable, most specific first.
        internal static List<string> Candidates(string exe,string tip)
        {
            var names=new List<string>();
            Action<string> add=delegate(string value){
                value=Label(value);
                if(value.Length>=3 && !names.Contains(value,StringComparer.OrdinalIgnoreCase))names.Add(value);
            };
            add(tip);
            if(!String.IsNullOrEmpty(exe)){
                try{
                    if(System.IO.File.Exists(exe)){
                        var info=System.Diagnostics.FileVersionInfo.GetVersionInfo(exe);
                        add(info.FileDescription);add(info.ProductName);
                    }
                }catch(Exception){}
                add(System.IO.Path.GetFileNameWithoutExtension(exe));
            }
            return names;
        }
        internal static int Match(IList<string> buttons,IList<string> candidates)
        {
            // Prefer a button whose name begins with a candidate, then one that contains it.
            foreach(var candidate in candidates)
                for(int i=0;i<buttons.Count;i++)
                    if(buttons[i].StartsWith(candidate,StringComparison.OrdinalIgnoreCase))return i;
            foreach(var candidate in candidates)
                for(int i=0;i<buttons.Count;i++)
                    if(buttons[i].IndexOf(candidate,StringComparison.OrdinalIgnoreCase)>=0)return i;
            return -1;
        }
        // Invokes the notification-area button that belongs to an executable.
        // Returns false when no button matches so the caller can show the list instead.
        internal static bool Invoke(string exe,string tip)
        {
            var candidates=Candidates(exe,tip);
            if(candidates.Count==0)return false;
            try{
                var items=Collect();
                int found=Match(items.Select(item=>item.Name).ToList(),candidates);
                if(found<0)return false;
                items[found].Open();
                return true;
            }catch(ElementNotAvailableException){}catch(InvalidOperationException){}
            return false;
        }
        // ---- The overflow flyout: like Windows' "Show hidden icons", a grid of the running apps whose
        // icons are not on the bar. Drag an icon out to pin it to the bar; the bar's ^ arrow accepts
        // icons dragged off the bar. Choices are kept in tray.json beside the profile and take
        // precedence over Windows' own IsPromoted setting, which Explorer only reads at start-up.
        internal sealed class Entry{internal string Path,Tip,Base;internal byte[] Png;}
        internal static string OverridesPath(string profile){return System.IO.Path.Combine(System.IO.Path.GetDirectoryName(profile),"tray.json");}
        internal static void ReadOverrides(string file,HashSet<string> shown,HashSet<string> hidden,List<string> order=null)
        {
            try{
                if(!System.IO.File.Exists(file))return;
                var doc=new System.Web.Script.Serialization.JavaScriptSerializer().Deserialize<Dictionary<string,object>>(System.IO.File.ReadAllText(file));
                object list;
                if(doc!=null && doc.TryGetValue("shown",out list) && list is System.Collections.IEnumerable)
                    foreach(var name in ((System.Collections.IEnumerable)list).OfType<string>())shown.Add(name.ToLowerInvariant());
                if(doc!=null && doc.TryGetValue("hidden",out list) && list is System.Collections.IEnumerable)
                    foreach(var name in ((System.Collections.IEnumerable)list).OfType<string>())hidden.Add(name.ToLowerInvariant());
                if(order!=null && doc!=null && doc.TryGetValue("order",out list) && list is System.Collections.IEnumerable)
                    foreach(var name in ((System.Collections.IEnumerable)list).OfType<string>())
                        if(!order.Contains(name.ToLowerInvariant()))order.Add(name.ToLowerInvariant());
            }catch(Exception){}
        }
        internal static void WriteOverride(string file,string exeName,bool show)
        {
            var shown=new HashSet<string>();var hidden=new HashSet<string>();var order=new List<string>();
            ReadOverrides(file,shown,hidden,order);
            string name=exeName.ToLowerInvariant();
            shown.Remove(name);hidden.Remove(name);
            (show?shown:hidden).Add(name);
            Save(file,shown,hidden,order);
        }
        // Places one icon just before another; the icons currently shown complete the order.
        internal static void WriteOrder(string file,IEnumerable<string> current,string moved,string before)
        {
            var shown=new HashSet<string>();var hidden=new HashSet<string>();var order=new List<string>();
            ReadOverrides(file,shown,hidden,order);
            foreach(var name in current.Select(n=>n.ToLowerInvariant()))if(!order.Contains(name))order.Add(name);
            string item=moved.ToLowerInvariant(),target=before.ToLowerInvariant();
            if(item==target)return;
            order.Remove(item);
            int at=order.IndexOf(target);
            order.Insert(at<0?order.Count:at,item);
            Save(file,shown,hidden,order);
        }
        static void Save(string file,HashSet<string> shown,HashSet<string> hidden,List<string> order)
        {
            var doc=new Dictionary<string,object>{{"shown",shown.OrderBy(n=>n).ToArray()},{"hidden",hidden.OrderBy(n=>n).ToArray()},{"order",order.ToArray()}};
            string tmp=file+"."+Guid.NewGuid().ToString("N")+".tmp";
            try{
                System.IO.File.WriteAllText(tmp,new System.Web.Script.Serialization.JavaScriptSerializer().Serialize(doc));
                if(System.IO.File.Exists(file))System.IO.File.Replace(tmp,file,null);else System.IO.File.Move(tmp,file);
            }finally{if(System.IO.File.Exists(tmp))System.IO.File.Delete(tmp);}
        }
        [DllImport("shell32.dll")] static extern int SHGetKnownFolderPath([MarshalAs(UnmanagedType.LPStruct)]Guid id,uint flags,IntPtr token,out IntPtr path);
        // Paths under a known folder start with the folder's GUID, such as {6D809377-…}\App\app.exe.
        static string ExecutablePath(string raw)
        {
            if(raw!=null && raw.Length>38 && raw[0]=='{' && raw[37]=='}'){
                Guid id;IntPtr folder;
                if(Guid.TryParse(raw.Substring(0,38),out id) && SHGetKnownFolderPath(id,0x4000,IntPtr.Zero,out folder)==0){
                    try{return Marshal.PtrToStringUni(folder)+raw.Substring(38);}finally{Marshal.FreeCoTaskMem(folder);}
                }
            }
            return raw??"";
        }
        // Running apps with a tray icon that the bar does not show.
        internal static List<Entry> Hidden(string profile)
        {
            var shown=new HashSet<string>();var hidden=new HashSet<string>();var order=new List<string>();
            ReadOverrides(OverridesPath(profile),shown,hidden,order);
            var running=new HashSet<string>(System.Diagnostics.Process.GetProcesses().Select(p=>{try{return p.ProcessName.ToLowerInvariant()+".exe";}catch(Exception){return "";}}));
            var result=new List<Entry>();var seen=new HashSet<string>();
            using(var root=Microsoft.Win32.Registry.CurrentUser.OpenSubKey(@"Control Panel\NotifyIconSettings")){
                if(root==null)return result;
                foreach(var id in root.GetSubKeyNames()){
                    using(var key=root.OpenSubKey(id)){
                        if(key==null)continue;
                        string path=ExecutablePath(key.GetValue("ExecutablePath") as string);
                        string name=System.IO.Path.GetFileName(path).ToLowerInvariant();
                        // Desktop Studio's editor and renderer share one icon; count them as one app, as the bar does.
                        if(name=="studio.exe" && String.Equals(System.IO.Path.GetDirectoryName(path),AppDomain.CurrentDomain.BaseDirectory.TrimEnd('\\'),StringComparison.OrdinalIgnoreCase))
                            name="runtime.exe";
                        bool promoted=Equals(key.GetValue("IsPromoted"),1);
                        bool onBar=shown.Contains(name) || (promoted && !hidden.Contains(name));
                        if(name.Length==0 || name=="explorer.exe" || onBar || !running.Contains(name) || !seen.Add(name))continue;
                        result.Add(new Entry{Path=path,Base=name,Tip=key.GetValue("InitialTooltip") as string,Png=key.GetValue("IconSnapshot") as byte[]});
                    }
                }
            }
            // Icons the user arranged come first in their order; the rest keep Windows' order.
            return result.Select((entry,index)=>new{entry,index,rank=order.IndexOf(entry.Base)})
                .OrderBy(x=>x.rank<0?int.MaxValue:x.rank).ThenBy(x=>x.index).Select(x=>x.entry).ToList();
        }
        // A translucent copy of the icon that follows the pointer during a drag; it never takes input.
        sealed class Ghost:System.Windows.Window
        {
            internal Ghost(System.Windows.Media.ImageSource icon)
            {
                WindowStyle=System.Windows.WindowStyle.None;AllowsTransparency=true;Background=System.Windows.Media.Brushes.Transparent;
                Topmost=true;ShowInTaskbar=false;ShowActivated=false;IsHitTestVisible=false;Focusable=false;
                SizeToContent=System.Windows.SizeToContent.WidthAndHeight;
                Content=new System.Windows.Controls.Image{Source=icon,Width=28,Height=28,Opacity=.8};
                SourceInitialized+=delegate{
                    var hwnd=new System.Windows.Interop.WindowInteropHelper(this).Handle;
                    SetWindowLong(hwnd,-20,GetWindowLong(hwnd,-20)|0x20|0x80000|0x8000000|0x80); // transparent, layered, no-activate, tool
                };
            }
            internal void Follow()
            {
                var hwnd=new System.Windows.Interop.WindowInteropHelper(this).Handle;
                if(hwnd==IntPtr.Zero)return;
                var at=Forms.Cursor.Position;
                uint dx=96,dy=96;
                try{uint a,b;if(GetDpiForMonitor(MonitorFromPoint(new NativePoint{x=at.X,y=at.Y},2),0,out a,out b)==0&&a>0&&b>0){dx=a;dy=b;}}
                catch(EntryPointNotFoundException){var d=System.Windows.Media.VisualTreeHelper.GetDpi(this);dx=(uint)Math.Round(d.DpiScaleX*96);dy=(uint)Math.Round(d.DpiScaleY*96);}
                int halfX=(int)Math.Round(14*dx/96.0),halfY=(int)Math.Round(14*dy/96.0);
                SetWindowPos(hwnd,new IntPtr(-1),at.X-halfX,at.Y-halfY,0,0,0x0001|0x0010);
            }
            [StructLayout(LayoutKind.Sequential)] struct NativePoint{public int x,y;}
            [DllImport("user32.dll")] static extern IntPtr MonitorFromPoint(NativePoint p,uint flags);
            [DllImport("shcore.dll")] static extern int GetDpiForMonitor(IntPtr m,int mode,out uint x,out uint y);
            [DllImport("user32.dll")] static extern int GetWindowLong(IntPtr hwnd,int index);
            [DllImport("user32.dll")] static extern int SetWindowLong(IntPtr hwnd,int index,int value);
            [DllImport("user32.dll")] static extern bool SetWindowPos(IntPtr hwnd,IntPtr after,int x,int y,int w,int h,uint flags);
        }
        static System.Windows.Media.ImageSource Icon(byte[] png)
        {
            if(png==null || png.Length==0)return null;
            try{
                var image=new System.Windows.Media.Imaging.BitmapImage();
                using(var stream=new System.IO.MemoryStream(png)){
                    image.BeginInit();image.CacheOption=System.Windows.Media.Imaging.BitmapCacheOption.OnLoad;image.StreamSource=stream;image.EndInit();
                }
                image.Freeze();return image;
            }catch(Exception){return null;}
        }
        static void RunTray(Entry entry,bool context)
        {
            try{
                // Pass on the foreground permission from this click, so the app's window or menu can come forward.
                AllowSetForegroundWindow(-1);
                string runtime=System.IO.Path.Combine(System.IO.Path.GetDirectoryName(System.Diagnostics.Process.GetCurrentProcess().MainModule.FileName),"Runtime.exe");
                Func<string,string> quote=s=>"\""+(s??"").Replace("\"","")+"\"";
                System.Diagnostics.Process.Start(new System.Diagnostics.ProcessStartInfo(runtime,
                    "--tray-exe "+quote(entry.Path)+" "+quote(entry.Tip)+" "+(context?"right":"left")){UseShellExecute=false});
            }catch(Exception){}
        }
        // Tells a running runtime to re-read tray.json now rather than at its next poll.
        static void NotifyRuntime()
        {
            var control=FindWindow("DesktopStudio.Runtime.Control.1",null);
            if(control!=IntPtr.Zero)PostMessage(control,0x8000+117,IntPtr.Zero,IntPtr.Zero);
        }
        // The bar's tray icon size in DIP (passed by the runtime), so the flyout matches the bar.
        internal static int IconSize=20;
        internal static void Build(PanelWindow panel)
        {
            // Like Windows' hidden-icons flyout: just the icons, no title, captions or buttons.
            var grid=new System.Windows.Controls.Primitives.UniformGrid{Columns=panel.Number("columns",4,3,8)};
            panel.Body.Children.Add(grid);
            string store=OverridesPath(panel.Profile);
            Action fill=null;
            fill=delegate{
                grid.Children.Clear();
                var entries=Hidden(panel.Profile);
                grid.Columns=Math.Max(1,Math.Min(panel.Number("columns",4,3,8),entries.Count));
                foreach(var entry in entries)grid.Children.Add(IconButton(panel,entry,store,fill,grid));
            };
            fill();
            // A ready (resident) flyout re-reads the hidden icons each time it opens.
            panel.Showing+=delegate{fill();};
            // Icons dragged in from the bar appear while the flyout is open.
            try{
                var watcher=new System.IO.FileSystemWatcher(System.IO.Path.GetDirectoryName(store),"tray.json"){NotifyFilter=System.IO.NotifyFilters.LastWrite|System.IO.NotifyFilters.FileName};
                System.IO.FileSystemEventHandler changed=delegate{panel.Dispatcher.BeginInvoke((Action)delegate{fill();});};
                watcher.Changed+=changed;watcher.Created+=changed;watcher.Renamed+=(o,e)=>changed(o,e);
                watcher.EnableRaisingEvents=true;
                panel.Closed+=delegate{watcher.Dispose();};
            }catch(Exception){}
        }
        static Button IconButton(PanelWindow panel,Entry entry,string store,Action refill,System.Windows.Controls.Primitives.UniformGrid grid)
        {
            string label=Label(entry.Tip);
            if(label.Length==0)label=System.IO.Path.GetFileNameWithoutExtension(entry.Base);
            var icon=Icon(entry.Png);
            var image=new System.Windows.Controls.Image{Width=IconSize,Height=IconSize,Source=icon};
            System.Windows.Media.RenderOptions.SetBitmapScalingMode(image,System.Windows.Media.BitmapScalingMode.HighQuality);
            // Same cell as on the bar: 1.6 times the icon size.
            double padding=Math.Round(IconSize*.3);
            var button=new Button{Content=image,Padding=new System.Windows.Thickness(padding),Margin=new System.Windows.Thickness(0),ToolTip=label,
                HorizontalContentAlignment=System.Windows.HorizontalAlignment.Center,Tag=entry};
            System.Windows.Automation.AutomationProperties.SetName(button,label);
            System.Windows.Point? down=null;bool dragging=false;Ghost ghost=null;
            Action endGhost=delegate{if(ghost!=null){ghost.Close();ghost=null;}};
            button.PreviewMouseLeftButtonDown+=(o,e)=>{down=e.GetPosition(button);dragging=false;button.CaptureMouse();e.Handled=true;};
            button.PreviewMouseMove+=(o,e)=>{
                if(down==null || e.LeftButton!=System.Windows.Input.MouseButtonState.Pressed)return;
                var delta=e.GetPosition(button)-down.Value;
                if(!dragging && (Math.Abs(delta.X)>System.Windows.SystemParameters.MinimumHorizontalDragDistance ||
                                 Math.Abs(delta.Y)>System.Windows.SystemParameters.MinimumVerticalDragDistance)){
                    dragging=true;button.Opacity=.45;System.Windows.Input.Mouse.OverrideCursor=System.Windows.Input.Cursors.Hand;
                    if(icon!=null){ghost=new Ghost(icon);ghost.Show();}
                }
                if(ghost!=null)ghost.Follow();
            };
            button.LostMouseCapture+=delegate{endGhost();};
            button.PreviewMouseLeftButtonUp+=(o,e)=>{
                e.Handled=true;
                bool wasDrag=dragging;down=null;dragging=false;button.Opacity=1;
                endGhost();
                System.Windows.Input.Mouse.OverrideCursor=null;
                if(button.IsMouseCaptured)button.ReleaseMouseCapture();
                var inside=new System.Windows.Rect(panel.RenderSize).Contains(e.GetPosition(panel));
                if(wasDrag){
                    try{
                        if(!inside){
                            // Dropped outside the flyout: pin the icon to the bar.
                            WriteOverride(store,entry.Base,true);NotifyRuntime();refill();
                        }else{
                            // Dropped on another icon in the flyout: move it to that place.
                            var target=grid.Children.OfType<Button>().FirstOrDefault(b=>b!=button &&
                                new System.Windows.Rect(b.RenderSize).Contains(e.GetPosition(b)));
                            var other=target==null?null:target.Tag as Entry;
                            if(other!=null){
                                WriteOrder(store,grid.Children.OfType<Button>().Select(b=>((Entry)b.Tag).Base),entry.Base,other.Base);
                                NotifyRuntime();refill();
                            }
                        }
                    }catch(Exception error){panel.Note("Could not move the icon. "+error.GetBaseException().Message);}
                    return;
                }
                if(new System.Windows.Rect(button.RenderSize).Contains(e.GetPosition(button))){panel.Close();RunTray(entry,false);}
            };
            button.MouseRightButtonUp+=(o,e)=>{e.Handled=true;panel.Close();RunTray(entry,true);};
            // Keyboard: Enter or Space opens the app (mouse presses are handled above and never reach Click);
            // the Menu key or Shift+F10 opens its menu.
            button.Click+=delegate{panel.Close();RunTray(entry,false);};
            button.PreviewKeyDown+=(o,e)=>{
                if(e.Key==System.Windows.Input.Key.Apps || (e.SystemKey==System.Windows.Input.Key.F10 && (System.Windows.Input.Keyboard.Modifiers&System.Windows.Input.ModifierKeys.Shift)!=0)){
                    e.Handled=true;panel.Close();RunTray(entry,true);
                }
            };
            return button;
        }
        [DllImport("user32.dll")] static extern bool AllowSetForegroundWindow(int process);
        [DllImport("user32.dll")] static extern bool PostMessage(IntPtr hwnd,int msg,IntPtr wp,IntPtr lp);
        internal static void Test()
        {
            string dir=System.IO.Path.Combine(System.IO.Path.GetTempPath(),"ds-tray-"+Guid.NewGuid().ToString("N"));
            System.IO.Directory.CreateDirectory(dir);
            try{
                string file=System.IO.Path.Combine(dir,"tray.json");
                WriteOverride(file,"Steam.exe",false);WriteOverride(file,"helper.exe",true);WriteOverride(file,"steam.exe",true);
                var shown=new HashSet<string>();var hidden=new HashSet<string>();ReadOverrides(file,shown,hidden);
                if(!shown.Contains("steam.exe") || !shown.Contains("helper.exe") || hidden.Count!=0)
                    throw new Exception("Pinning and hiding tray icons must be remembered per executable.");
                WriteOrder(file,new[]{"a.exe","b.exe","c.exe"},"c.exe","a.exe");
                var order=new List<string>();ReadOverrides(file,new HashSet<string>(),new HashSet<string>(),order);
                if(order.Count<3 || order[0]!="c.exe" || order[1]!="a.exe" || order[2]!="b.exe")
                    throw new Exception("Dropping a tray icon on another must move it there.");
                shown.Clear();ReadOverrides(file,shown,hidden);
                if(!shown.Contains("steam.exe"))throw new Exception("Reordering tray icons must keep pinned icons.");
                if(ExecutablePath(@"{905e63b6-c1bf-494e-b29c-65b732d3d21a}\App\app.exe").IndexOf("App\\app.exe",StringComparison.OrdinalIgnoreCase)<0)
                    throw new Exception("Known-folder tray paths must resolve.");
            }finally{try{System.IO.Directory.Delete(dir,true);}catch(Exception){}}
        }
    }
}
