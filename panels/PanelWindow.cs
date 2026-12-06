using System;
using System.Diagnostics;
using System.Globalization;
using System.IO;
using System.Linq;
using System.Runtime.InteropServices;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Input;
using System.Windows.Interop;
using System.Windows.Markup;
using System.Windows.Media;
using System.Windows.Media.Animation;
using System.Windows.Threading;
using Json=System.Collections.Generic.Dictionary<string,object>;
using Forms=System.Windows.Forms;

namespace DesktopStudio.Panels
{
    internal sealed class PanelWindow:Window
    {
        // Sent by a later launch to a resident panel: show at (wParam,lParam), or toggle there.
        internal const int ShowAtMessage=0x8000+21,ToggleAtMessage=0x8000+22,ExitPanelMessage=0x8000+23;
        internal static readonly int ShutdownMessage=RegisterWindowMessage("DesktopStudio.ClosePanel.1");
        internal static readonly int GpuSwitchMessage=RegisterWindowMessage("DesktopStudio.GpuSwitch.1");
        [DllImport("user32.dll",CharSet=CharSet.Unicode)]static extern int RegisterWindowMessage(string name);
        internal readonly Json Layout,Options;
        internal readonly string Profile,PanelName;
        internal readonly StackPanel Body=new StackPanel();
        internal readonly StackPanel HeaderControls=new StackPanel();
        internal readonly Brush Ink,Muted,Accent,Surface;
        internal readonly int Radius;
        internal bool KeepOpen;
        // A resident panel hides instead of closing, so the next open is immediate.
        internal bool Resident;
        internal bool RestartRequested {get;private set;}
        internal event Action Showing,Hidden;
        internal Func<bool> BeforeEscape;
        bool exiting,stale;
        int anchorX,anchorY;
        System.Drawing.Rectangle work;
        uint dpiX=96,dpiY=96;
        readonly string position;
        readonly Border frame;
        readonly TextBlock status=new TextBlock{TextWrapping=TextWrapping.Wrap,Visibility=Visibility.Collapsed};
        FileSystemWatcher watcher;
        // Windows 11's icon font, with the Windows 10 font for systems without it.
        internal static readonly FontFamily IconFont=new FontFamily("Segoe Fluent Icons, Segoe MDL2 Assets");
        readonly Action paintMaterial;
        readonly OutsideClick lightDismiss;
        int dismissedAt,dismissX,dismissY;
        readonly string systemSignature,profileSignature;
        DispatcherTimer profileCheck;
        internal static string Str(Json map,string key,string fallback){object v;return map.TryGetValue(key,out v)&&v is string?(string)v:fallback;}
        static int Num(Json map,string key,int fallback,int low,int high){object v;return map.TryGetValue(key,out v)&&v is int?Math.Max(low,Math.Min(high,(int)v)):fallback;}
        internal int Number(string key,int fallback,int low,int high){return Num(Options,key,fallback,low,high);}
        internal bool Flag(string key,bool fallback){object v;return Options.TryGetValue(key,out v)&&v is bool?(bool)v:fallback;}
        static Brush ColorBrush(string hex){var b=new SolidColorBrush((Color)ColorConverter.ConvertFromString(hex));b.Freeze();return b;}
        // A panel's own setting wins; otherwise it follows the profile-wide Animations switch.
        internal bool Animate{get{object global;bool motion=!(Layout.TryGetValue("animations",out global) && global is bool && !(bool)global);
            return Flag("animate",motion) && SystemParameters.ClientAreaAnimation;}}
        internal PanelWindow(string name,string path,Json layout,string title,int x,int y)
        {
            PanelName=name;Profile=path;Layout=layout;Options=PanelPreferences.Get(layout,name);Title=title;
            int labelIndex=Array.IndexOf(PanelPreferences.Styled,name);
            string heading=name=="tray"?"System tray":labelIndex>=0?PanelPreferences.StyledLabels[labelIndex]:name;
            System.Windows.Automation.AutomationProperties.SetName(this,heading);
            var theme=PanelPreferences.Child(layout,"theme");
            Func<string,string,Brush> color=(k,f)=>ColorBrush(Str(Options,k,Str(theme,k,f)));
            bool hc=SystemParameters.HighContrast;
            Surface=hc?SystemColors.WindowBrush:color("panel","#212121");Ink=hc?SystemColors.WindowTextBrush:color("text","#F4F4F4");
            Muted=hc?Ink:color("muted","#B8B8B8");Accent=hc?SystemColors.HighlightBrush:color("accent","#D7D7D7");
            var stroke=hc?Ink:color("border","#4A4A4A");
            // The tray overflow is a compact flyout: small corners unless the panel sets its own.
            Radius=Number("radius",name=="tray"?Math.Min(12,Num(theme,"radius",22,0,64)):Num(theme,"radius",22,0,64),0,64);
            WindowStyle=WindowStyle.None;AllowsTransparency=true;Background=Brushes.Transparent;Foreground=Ink;
            Topmost=true;ShowInTaskbar=false;ResizeMode=ResizeMode.NoResize;SizeToContent=SizeToContent.Height;
            FontFamily=new FontFamily(Str(Options,"font",Str(theme,"font","Segoe UI"))+", Segoe UI");FontSize=14;
            Resources["PanelInk"]=Ink;Resources["PanelSurface"]=Surface;Resources["PanelLine"]=stroke;
            int hover=(int)Math.Round(40*Num(layout,"highlightOpacity",100,0,200)/100.0);
            Resources["PanelHover"]=hc?SystemColors.HighlightBrush:new SolidColorBrush(Color.FromArgb((byte)Math.Min(255,hover),144,144,144));
            Resources["PanelCorners"]=new CornerRadius(Math.Min(12,Radius));
            Resources.MergedDictionaries.Add((ResourceDictionary)XamlReader.Parse(ControlStyles));
            // Each panel can set its own material; otherwise it follows the desktop style.
            var material=new Json(theme);
            object setting;
            if(Options.TryGetValue("opacity",out setting) && setting is int)material["backgroundOpacity"]=setting;
            if(Options.TryGetValue("blur",out setting) && setting is bool)material["backdropBlur"]=setting;
            var padding=Number("spacing",name=="tray"?6:16,name=="tray"?2:8,32);
            frame=new Border{Background=Surface,BorderBrush=stroke,BorderThickness=new Thickness(1.5),Padding=new Thickness(padding),CornerRadius=new CornerRadius(Radius)};
            SurfaceMaterial surfaceMaterial=null;
            // With Windows' Transparency effects off the panel is opaque and unblurred; this re-runs
            // when that setting changes while the panel is resident.
            paintMaterial=delegate{
                var current=SystemLook.Material(material,SystemLook.TransparencyEffects,SystemParameters.HighContrast);
                int amount=SurfaceMaterial.Opacity(current);
                frame.Background=SurfaceMaterial.Tint(Surface,amount);
                frame.BorderBrush=SurfaceMaterial.Tint(stroke,amount);
                surfaceMaterial.Configure(current);
            };
            surfaceMaterial=new SurfaceMaterial(this,()=>new RectangleGeometry(
                new Rect(0,0,ActualWidth,ActualHeight),Radius,Radius),paintMaterial);
            paintMaterial();
            var column=new DockPanel();frame.Child=column;Content=frame;
            // Like Windows' hidden-icons flyout, the tray overflow has no title by default.
            if(Flag("showHeader",name!="tray" && name!="control")){
                var head=new DockPanel{Margin=new Thickness(0,0,0,12)};
                var close=ActionButton("",Close);close.FontFamily=IconFont;close.FontSize=12;close.HorizontalContentAlignment=HorizontalAlignment.Center;
                close.Width=32;close.Height=32;close.Padding=new Thickness(0);close.ToolTip="Close";
                System.Windows.Automation.AutomationProperties.SetName(close,"Close panel");
                DockPanel.SetDock(close,Dock.Right);head.Children.Add(close);
                head.Children.Add(new TextBlock{Text=heading,FontSize=21,
                    FontWeight=FontWeights.SemiBold,Foreground=Ink,VerticalAlignment=VerticalAlignment.Center});
                DockPanel.SetDock(head,Dock.Top);column.Children.Add(head);
            }
            DockPanel.SetDock(HeaderControls,Dock.Top);column.Children.Add(HeaderControls);
            status.Foreground=Muted;status.FontSize=12;status.Margin=new Thickness(0,8,0,0);DockPanel.SetDock(status,Dock.Bottom);column.Children.Add(status);
            // Scrolling works with the wheel, touch and keyboard; the bar itself is optional.
            column.Children.Add(new ScrollViewer{Content=Body,HorizontalScrollBarVisibility=ScrollBarVisibility.Disabled,
                VerticalScrollBarVisibility=Flag("showScrollbars",false)?ScrollBarVisibility.Auto:ScrollBarVisibility.Hidden,PanningMode=PanningMode.VerticalOnly});
            position=Str(Options,"position",PanelPreferences.DefaultPosition(name));
            Locate(x,y);
            // The tray overflow fits its icons unless a width is set for it.
            if(name=="tray" && !Options.ContainsKey("width"))SizeToContent=SizeToContent.WidthAndHeight;
            ApplyMonitorSizeBounds();
            WindowStartupLocation=WindowStartupLocation.Manual;
            uint pdx,pdy;
            MonitorDpi(MonitorFromPoint(new NativePoint{x=0,y=0},1),out pdx,out pdy);
            Left=work.Left*96.0/pdx;Top=work.Top*96.0/pdy;
            SourceInitialized+=delegate{
                HwndSource.FromHwnd(new WindowInteropHelper(this).Handle).AddHook(OnMessage);Place();
            };
            // When content arrives the window grows; reposition after Windows has applied the new size,
            // so a panel above the dock grows upward instead of running off the screen.
            SizeChanged+=delegate{Place();Dispatcher.BeginInvoke((Action)Place,DispatcherPriority.Loaded);};
            ContentRendered+=delegate{Place();StayOnTop();};
            // Desktop cards and bars are topmost too; a panel raises itself above them when it opens.
            Activated+=delegate{StayOnTop();};
            Loaded+=delegate{Reveal();};
            // Esc first cancels whatever the panel has pending (a power action awaiting confirmation), then closes it.
            PreviewKeyDown+=(o,e)=>{
                if(e.Key!=Key.Escape || e.Handled)return;
                e.Handled=true;
                if(BeforeEscape!=null && BeforeEscape())return;
                Close();
            };
            Deactivated+=delegate{Dispatcher.BeginInvoke((Action)delegate{if(IsVisible&&!IsActive&&!KeepOpen)Dismiss();},DispatcherPriority.Background);};
            // Light dismiss: a press anywhere outside the panel closes it, also on the desktop or a bar,
            // which do not take activation away from the panel.
            lightDismiss=new OutsideClick((px,py)=>{
                if(!Dispatcher.HasShutdownStarted)Dispatcher.BeginInvoke((Action)delegate{OutsidePress(px,py);});
            });
            IsVisibleChanged+=delegate{if(IsVisible && !exiting)lightDismiss.Start();else lightDismiss.Stop();};
            Closing+=(o,e)=>{
                if(!Resident || exiting)return;
                e.Cancel=true;Hide();
                if(Hidden!=null)Hidden();
                if(stale){RestartRequested=true;Exit();}
            };
            Closed+=delegate{lightDismiss.Dispose();};
            // A resident panel restyles itself (by restarting hidden) when Windows' high contrast, animation
            // or text size settings change, or when its own settings in the profile change.
            systemSignature=SystemLook.Signature();
            profileSignature=ProfileFile.PanelSignature(layout,name);
            System.ComponentModel.PropertyChangedEventHandler systemChanged=(o,e)=>{
                if(e.PropertyName=="HighContrast" || e.PropertyName=="ClientAreaAnimation")Dispatcher.BeginInvoke((Action)CheckSystem);
            };
            Microsoft.Win32.UserPreferenceChangedEventHandler preferences=(o,e)=>{
                if(!Dispatcher.HasShutdownStarted)Dispatcher.BeginInvoke((Action)delegate{SystemLook.Forget();paintMaterial();CheckSystem();});
            };
            SystemParameters.StaticPropertyChanged+=systemChanged;
            Microsoft.Win32.SystemEvents.UserPreferenceChanged+=preferences;
            Closed+=delegate{SystemParameters.StaticPropertyChanged-=systemChanged;Microsoft.Win32.SystemEvents.UserPreferenceChanged-=preferences;};
            if(File.Exists(path)){
                // Layout writes are debounced (500 ms) and only restart the panel when its own settings changed.
                profileCheck=new DispatcherTimer(DispatcherPriority.Background,Dispatcher){Interval=TimeSpan.FromMilliseconds(500)};
                profileCheck.Tick+=delegate{profileCheck.Stop();CheckProfile();};
                watcher=new FileSystemWatcher(Path.GetDirectoryName(path),Path.GetFileName(path)){NotifyFilter=NotifyFilters.LastWrite|NotifyFilters.FileName};
                FileSystemEventHandler changed=delegate{Dispatcher.BeginInvoke((Action)delegate{
                    if(!Resident || exiting)return;
                    profileCheck.Stop();profileCheck.Start();
                });};
                watcher.Changed+=changed;watcher.Created+=changed;watcher.Renamed+=(o,e)=>changed(o,e);
                watcher.EnableRaisingEvents=true;
                Closed+=delegate{watcher.Dispose();profileCheck.Stop();};
            }
        }
        internal void Exit(){exiting=true;lightDismiss.Stop();Close();}
        internal Border Frame{get{return frame;}}
        internal Brush FrameBackground{get{return frame.Background;}}
        // Restart the resident panel with fresh styling: now if it is hidden, otherwise once it closes.
        void Restyle()
        {
            if(!Resident || exiting)return;
            if(IsVisible)stale=true;else{RestartRequested=true;Exit();}
        }
        void CheckSystem(){if(SystemLook.Signature()!=systemSignature)Restyle();}
        internal void CheckProfile()
        {
            if(!Resident || exiting)return;
            string next;
            try{next=ProfileFile.PanelSignature(ProfileFile.Load(Profile),PanelName);}
            catch(Exception){return;} // mid-write or invalid: the next write is checked again
            if(next!=profileSignature)Restyle();
        }
        void OutsidePress(int x,int y)
        {
            if(!IsVisible || KeepOpen || exiting)return;
            if(OutsideClick.OwnWindowAt(x,y))return;
            dismissX=x;dismissY=y;dismissedAt=Environment.TickCount;
            if(dismissedAt==0)dismissedAt=1;
            Close();
        }
        void Dismiss()
        {
            var at=Forms.Cursor.Position;
            dismissX=at.X;dismissY=at.Y;dismissedAt=Environment.TickCount;
            if(dismissedAt==0)dismissedAt=1;
            Close();
        }
        void StayOnTop()
        {
            var hwnd=new WindowInteropHelper(this).Handle;
            if(hwnd!=IntPtr.Zero)SetWindowPos(hwnd,new IntPtr(-1),0,0,0,0,0x0001|0x0002|0x0010); // TOPMOST, no size/move/activate
        }
        static void MonitorDpi(IntPtr monitor,out uint dx,out uint dy)
        {
            dx=dy=96;
            try{uint a,b;if(GetDpiForMonitor(monitor,0,out a,out b)==0&&a>0&&b>0){dx=a;dy=b;}}catch(EntryPointNotFoundException){}
        }
        void ApplyMonitorSizeBounds()
        {
            if(PanelName!="tray" || Options.ContainsKey("width"))
                Width=Math.Max(1,Math.Min(Number("width",PanelPreferences.DefaultWidth(PanelName),260,880),work.Width*96.0/dpiX-16));
            MaxHeight=Math.Min(Number("maxHeight",PanelPreferences.DefaultMaxHeight(PanelName),240,1600),Math.Max(64,work.Height*96.0/dpiY-16));
        }
        void Locate(int x,int y)
        {
            anchorX=x;anchorY=y;
            var screen=Forms.Screen.FromPoint(new System.Drawing.Point(x,y));
            work=ClearOfBars(screen.WorkingArea,screen.Bounds,CustomBars());
            MonitorDpi(MonitorFromPoint(new NativePoint{x=x,y=y},2),out dpiX,out dpiY);
        }
        // Desktop Studio's bars usually reserve no space, so Windows' work area still runs under the
        // top bar and the dock. A panel opened from the dock would then grow up to the very top of the
        // monitor and slide under the top bar; the room panels use stops at the bars instead.
        internal static System.Drawing.Rectangle ClearOfBars(System.Drawing.Rectangle area,System.Drawing.Rectangle monitor,System.Collections.Generic.IEnumerable<System.Drawing.Rectangle> bars)
        {
            int left=area.Left,top=area.Top,right=area.Right,bottom=area.Bottom;
            int midX=monitor.Left+monitor.Width/2,midY=monitor.Top+monitor.Height/2;
            foreach(var bar in bars){
                if(!bar.IntersectsWith(monitor))continue;
                var b=System.Drawing.Rectangle.Intersect(bar,monitor);
                if(b.Width>=b.Height){
                    if(b.Top+b.Height/2<midY)top=Math.Max(top,b.Bottom);else bottom=Math.Min(bottom,b.Top);
                }else{
                    if(b.Left+b.Width/2<midX)left=Math.Max(left,b.Right);else right=Math.Min(right,b.Left);
                }
            }
            // Never squeeze a panel into nothing because of an unusual layout.
            if(right-left<area.Width/3 || bottom-top<area.Height/3)return area;
            return System.Drawing.Rectangle.FromLTRB(left,top,right,bottom);
        }
        static System.Collections.Generic.List<System.Drawing.Rectangle> CustomBars()
        {
            var found=new System.Collections.Generic.List<System.Drawing.Rectangle>();
            EnumWindows((w,l)=>{
                var name=new System.Text.StringBuilder(64);
                if(IsWindowVisible(w) && GetClassName(w,name,name.Capacity)>0 && name.ToString()=="DesktopStudio.Runtime.Tile.1" &&
                   GetProp(w,"DesktopStudio.Surface")!=IntPtr.Zero){
                    NativeRect r;
                    if(GetWindowRect(w,out r) && r.right>r.left && r.bottom>r.top)found.Add(System.Drawing.Rectangle.FromLTRB(r.left,r.top,r.right,r.bottom));
                }
                return true;
            },IntPtr.Zero);
            return found;
        }
        delegate bool EnumWindowsProc(IntPtr w,IntPtr l);
        [DllImport("user32.dll")]static extern bool EnumWindows(EnumWindowsProc callback,IntPtr l);
        [DllImport("user32.dll")]static extern bool IsWindowVisible(IntPtr w);
        [DllImport("user32.dll",CharSet=CharSet.Unicode)]static extern int GetClassName(IntPtr w,System.Text.StringBuilder name,int size);
        [DllImport("user32.dll",CharSet=CharSet.Unicode)]static extern IntPtr GetProp(IntPtr w,string name);
        // x,y is the edge of the button facing the screen centre, or the bottom centre of the work area.
        // Panels below the middle keep their bottom edge fixed as their content grows or shrinks.
        void Place()
        {
            IntPtr hwnd=new WindowInteropHelper(this).Handle;NativeRect r;if(hwnd==IntPtr.Zero||!GetWindowRect(hwnd,out r))return;
            int gap=(int)Math.Round(Number("gap",8,0,64)*dpiX/96.0),w=r.right-r.left,h=r.bottom-r.top;
            // Size from WPF's laid-out DIPs at the target monitor's DPI rather than keeping stale pixel bounds.
            if(ActualWidth>0)w=(int)Math.Round(ActualWidth*dpiX/96.0);
            if(ActualHeight>0)h=(int)Math.Round(ActualHeight*dpiY/96.0);
            if(work.Width>0)w=Math.Min(w,work.Width);
            if(work.Height>0)h=Math.Min(h,work.Height);
            int dx=(int)Math.Round(Number("offsetX",0,-800,800)*dpiX/96.0),dy=(int)Math.Round(Number("offsetY",0,-800,800)*dpiY/96.0);
            string align=Str(Options,"align","center");
            int left;
            if(position=="anchor")left=anchorX-w/2;
            else if(align=="left")left=work.Left+gap;
            else if(align=="right")left=work.Right-gap-w;
            else left=work.Left+(work.Width-w)/2;
            int top=position=="center"?work.Top+(work.Height-h)/2:
                    anchorY>=work.Top+work.Height/2?Math.Min(anchorY,work.Bottom)-gap-h:Math.Max(anchorY,work.Top)+gap;
            left=Math.Max(work.Left,Math.Min(work.Right-w,left+dx));
            top=Math.Max(work.Top,Math.Min(work.Bottom-h,top+dy));
            SetWindowPos(hwnd,IntPtr.Zero,left,top,0,0,0x15);
        }
        IntPtr OnMessage(IntPtr hwnd,int msg,IntPtr wp,IntPtr lp,ref bool handled)
        {
            if(msg==ExitPanelMessage || (ShutdownMessage!=0 && msg==ShutdownMessage)){
                handled=true;Exit();return IntPtr.Zero;
            }
            if(GpuSwitchMessage!=0 && msg==GpuSwitchMessage){
                handled=true;
                if(Resident && !exiting){RestartRequested=true;Exit();}
                return IntPtr.Zero;
            }
            if(msg==ShowAtMessage || msg==ToggleAtMessage){
                handled=true;
                if(msg==ToggleAtMessage && IsVisible){Close();return IntPtr.Zero;}
                // The press on the launcher already closed the panel (light dismiss): that press was the toggle.
                if(msg==ToggleAtMessage && OutsideClick.SameLaunch(dismissedAt,dismissX,dismissY,Environment.TickCount,wp.ToInt32(),lp.ToInt32(),dpiX/96.0)){
                    dismissedAt=0;return IntPtr.Zero;
                }
                dismissedAt=0;
                ShowAt(wp.ToInt32(),lp.ToInt32());
            }
            if(msg==0x02E0){
                int newDpiX=(int)(wp.ToInt64() & 0xFFFF);
                int newDpiY=(int)((wp.ToInt64() >> 16) & 0xFFFF);
                if(newDpiX>0)dpiX=(uint)newDpiX;
                if(newDpiY>0)dpiY=(uint)newDpiY;
                var screen=Forms.Screen.FromPoint(new System.Drawing.Point(anchorX,anchorY));
                work=ClearOfBars(screen.WorkingArea,screen.Bounds,CustomBars());
                ApplyMonitorSizeBounds();
                Place();
                Dispatcher.BeginInvoke((Action)Place,DispatcherPriority.Loaded);
            }
            // Windows' transparency, colour or theme settings changed: repaint the material now.
            if(msg==0x001A || msg==0x031A || msg==0x0320){
                SystemLook.Forget();
                Dispatcher.BeginInvoke((Action)delegate{if(!exiting)paintMaterial();});
            }
            return IntPtr.Zero;
        }
        internal void ShowAt(int x,int y)
        {
            Locate(x,y);
            // The display (or the bars on it) may differ from when this resident panel was made.
            ApplyMonitorSizeBounds();
            if(Showing!=null)Showing();
            Place();Show();Place();StayOnTop();ClaimForeground();Reveal();
        }
        // The panel fades in from its anchor, then its sections follow one after another.
        internal void Reveal()
        {
            if(!Animate)return;
            bool below=position!="center" && anchorY>=work.Top+work.Height/2;
            var ease=new CubicEase{EasingMode=EasingMode.EaseOut};
            var slide=new TranslateTransform(0,below?14:-14);frame.RenderTransform=slide;
            frame.BeginAnimation(OpacityProperty,new DoubleAnimation(0,1,TimeSpan.FromMilliseconds(150)){EasingFunction=ease});
            slide.BeginAnimation(TranslateTransform.YProperty,new DoubleAnimation(below?14:-14,0,TimeSpan.FromMilliseconds(190)){EasingFunction=ease});
            int index=0;
            foreach(var element in HeaderControls.Children.OfType<FrameworkElement>().Concat(Body.Children.OfType<FrameworkElement>())){
                if(index>=14)break;
                Stagger(element,index++);
            }
        }
        internal void Stagger(FrameworkElement element,int index)
        {
            if(!Animate)return;
            var ease=new CubicEase{EasingMode=EasingMode.EaseOut};
            var begin=TimeSpan.FromMilliseconds(40+index*22);
            var move=new TranslateTransform(0,8);element.RenderTransform=move;element.Opacity=0;
            element.BeginAnimation(OpacityProperty,new DoubleAnimation(0,1,TimeSpan.FromMilliseconds(170)){BeginTime=begin,EasingFunction=ease});
            move.BeginAnimation(TranslateTransform.YProperty,new DoubleAnimation(8,0,TimeSpan.FromMilliseconds(200)){BeginTime=begin,EasingFunction=ease});
        }
        // Opened from the Windows key, the panel did not receive the click that normally lets a new
        // window take the foreground. Join the foreground thread's input briefly so typing reaches search.
        internal void ClaimForeground()
        {
            var hwnd=new WindowInteropHelper(this).Handle;if(hwnd==IntPtr.Zero)return;
            var foreground=GetForegroundWindow();if(foreground==hwnd)return;
            uint other=foreground==IntPtr.Zero?0:GetWindowThreadProcessId(foreground,IntPtr.Zero),self=GetCurrentThreadId();
            bool attached=other!=0 && other!=self && AttachThreadInput(other,self,true);
            try{BringWindowToTop(hwnd);SetForegroundWindow(hwnd);Activate();}
            finally{if(attached)AttachThreadInput(other,self,false);}
        }
        [DllImport("user32.dll")]static extern IntPtr GetForegroundWindow();
        [DllImport("user32.dll")]static extern uint GetWindowThreadProcessId(IntPtr w,IntPtr process);
        [DllImport("kernel32.dll")]static extern uint GetCurrentThreadId();
        [DllImport("user32.dll")]static extern bool AttachThreadInput(uint from,uint to,bool attach);
        [DllImport("user32.dll")]static extern bool SetForegroundWindow(IntPtr w);
        [DllImport("user32.dll")]static extern bool BringWindowToTop(IntPtr w);
        internal Button ActionButton(string label,Action click){var b=new Button{Content=label};b.Click+=delegate{click();};return b;}
        internal void Note(string message){status.Text=message;status.Visibility=String.IsNullOrEmpty(message)?Visibility.Collapsed:Visibility.Visible;}
        internal TextBlock Caption(string text){return new TextBlock{Text=text,Foreground=Muted,FontSize=12,FontWeight=FontWeights.SemiBold,Margin=new Thickness(0,8,0,5)};}
        [StructLayout(LayoutKind.Sequential)]struct NativePoint{public int x,y;}
        [StructLayout(LayoutKind.Sequential)]struct NativeRect{public int left,top,right,bottom;}
        [DllImport("user32.dll")]static extern IntPtr MonitorFromPoint(NativePoint p,uint flags);
        [DllImport("shcore.dll")]static extern int GetDpiForMonitor(IntPtr m,int mode,out uint x,out uint y);
        [DllImport("user32.dll")]static extern bool GetWindowRect(IntPtr w,out NativeRect r);
        [DllImport("user32.dll")]static extern bool SetWindowPos(IntPtr w,IntPtr after,int x,int y,int width,int height,uint flags);
        const string ControlStyles=@"<ResourceDictionary xmlns='http://schemas.microsoft.com/winfx/2006/xaml/presentation' xmlns:x='http://schemas.microsoft.com/winfx/2006/xaml'>
          <Style TargetType='Button'><Setter Property='Foreground' Value='{DynamicResource PanelInk}'/><Setter Property='Background' Value='Transparent'/><Setter Property='BorderBrush' Value='Transparent'/><Setter Property='FocusVisualStyle' Value='{x:Null}'/><Setter Property='VerticalContentAlignment' Value='Center'/><Setter Property='Padding' Value='11,6'/><Setter Property='Margin' Value='0,1'/><Setter Property='Template'><Setter.Value><ControlTemplate TargetType='Button'><Border x:Name='box' Padding='{TemplateBinding Padding}' Background='{TemplateBinding Background}' CornerRadius='{DynamicResource PanelCorners}' BorderThickness='2' BorderBrush='{TemplateBinding BorderBrush}'><ContentPresenter HorizontalAlignment='{TemplateBinding HorizontalContentAlignment}' VerticalAlignment='{TemplateBinding VerticalContentAlignment}'/></Border><ControlTemplate.Triggers><Trigger Property='IsMouseOver' Value='True'><Setter TargetName='box' Property='Background' Value='{DynamicResource PanelHover}'/></Trigger><Trigger Property='IsKeyboardFocused' Value='True'><Setter TargetName='box' Property='BorderBrush' Value='{DynamicResource PanelInk}'/></Trigger><Trigger Property='IsEnabled' Value='False'><Setter TargetName='box' Property='Opacity' Value='.5'/></Trigger></ControlTemplate.Triggers></ControlTemplate></Setter.Value></Setter></Style>
          <Style TargetType='Slider'><Setter Property='FocusVisualStyle' Value='{x:Null}'/></Style>
          <Style TargetType='ComboBox'><Setter Property='FocusVisualStyle' Value='{x:Null}'/><Style.Triggers><Trigger Property='IsKeyboardFocusWithin' Value='True'><Setter Property='BorderBrush' Value='{DynamicResource PanelInk}'/><Setter Property='BorderThickness' Value='2'/></Trigger></Style.Triggers></Style>
          <Style TargetType='MenuItem'><Setter Property='Foreground' Value='{DynamicResource PanelInk}'/><Setter Property='Background' Value='{DynamicResource PanelSurface}'/></Style>
          <Style TargetType='ContextMenu'><Setter Property='Background' Value='{DynamicResource PanelSurface}'/><Setter Property='BorderBrush' Value='{DynamicResource PanelLine}'/></Style>
        </ResourceDictionary>";
    }
}
