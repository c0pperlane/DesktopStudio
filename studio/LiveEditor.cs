using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.Linq;
using System.Runtime.InteropServices;
using System.Windows;
using System.Windows.Automation;
using System.Windows.Controls;
using System.Windows.Controls.Primitives;
using System.Windows.Documents;
using System.Windows.Input;
using System.Windows.Interop;
using System.Windows.Media;
using System.Windows.Media.Effects;
using System.Windows.Media.Imaging;
using System.Windows.Shapes;
using System.Windows.Threading;
using Microsoft.Win32;
using Json = System.Collections.Generic.Dictionary<string, object>;
using Forms = System.Windows.Forms;

namespace DesktopStudio
{
    // Live edit (F11, also called demo mode): a full-screen overlay on the display picked in Studio,
    // with the wallpaper, bars, island and desktop widgets at their true size and place.
    //
    // While it is open the editor's preview *is* the overlay: Get("PreviewCanvas") returns the
    // overlay's canvas and Paint draws at ratio 1 in monitor DIPs, so placement, drag, snapping,
    // bar reordering, combining, box selection and the inspector are the very same code as the
    // thumbnail. Every edit goes through Change, so Undo, the main window and the desktop follow.
    internal sealed partial class Editor
    {
        LiveSession live;
        // Session choices that last while Studio runs: snapping (starts from the profile) and the grid.
        bool liveSnap=true,liveSnapChosen,liveGrid;
        Point? liveToolbarAt;

        enum LiveMode { Headless, Hidden, Shown }

        void HookLiveEditor()
        {
            var button=window.FindName("LiveEditBtn") as Button;
            if(button!=null)button.Click+=delegate{OpenLiveEditor();};
            window.IsVisibleChanged+=delegate{if(!window.IsVisible && live!=null)live.Close(false);};
            window.StateChanged+=delegate{if(window.WindowState==WindowState.Minimized && live!=null)live.Close(false);};
            window.Closed+=delegate{if(live!=null)live.Close(false);};
        }

        internal bool LiveEditing{get{return live!=null;}}

        internal void OpenLiveEditor()
        {
            if(live!=null){live.Focus();return;}
            // Tests and renders never put a full-screen window on the desktop someone is using.
            if(test){Note("Live edit opens over the desktop. Tests and renders use it off-screen.");return;}
            var screen=LiveScreen();
            if(screen==null){Note("Connect this display to edit it live.");return;}
            try{StartLive(LiveMode.Shown,screen);}
            catch(Exception e){NoteError("Could not open live edit. "+e.GetBaseException().Message);}
        }

        Forms.Screen LiveScreen()
        {
            if(monitors==null || MonitorIndex>=displaySizes.Count)return null;
            string device=displaySizes[MonitorIndex].Item1;
            return monitors.FirstOrDefault(s=>String.Equals(s.DeviceName,device,StringComparison.OrdinalIgnoreCase));
        }

        LiveSession StartLive(LiveMode mode,Forms.Screen screen)
        {
            CommitFocusedField();
            CancelPreviewDrag();
            ShowPointedItem(Get<Canvas>("PreviewCanvas"),null);
            if(!liveSnapChosen)liveSnap=Format.DragSnapping(layout).Enabled;
            var session=new LiveSession(this,mode,screen);
            live=session;
            try{Paint();session.Opened();}
            catch{
                live=null;session.Abandon();
                Paint();
                throw;
            }
            return session;
        }

        void SwitchLiveMonitor(LiveSession current,int nextIndex,LiveMode liveMode)
        {
            if(live!=current || monitors==null || nextIndex<0 || nextIndex>=monitors.Length)return;
            bool reopenInspector=current.InspectorOpen,reopenLibrary=current.LibraryOpen;
            current.Close(false);
            liveToolbarAt=null;
            var displays=Get<ComboBox>("Displays");
            if(displays!=null && nextIndex<displays.Items.Count && displays.SelectedIndex!=nextIndex){
                bool was=building;building=true;
                try{displays.SelectedIndex=nextIndex;}finally{building=was;}
                RefreshPreviewTaskCount();
            }
            var next=StartLive(liveMode,monitors[nextIndex]);
            if(reopenLibrary)next.EnsureLibraryOpen();
            else if(reopenInspector)next.OpenInspector(false);
        }

        // The overlay closed: the thumbnail becomes the preview again.
        void LiveEnded(LiveSession session,bool activate)
        {
            if(live!=session)return;
            CancelPreviewDrag();
            ShowPointedItem(session.Canvas,null);
            live=null;
            Paint();
            Note("Closed live edit.");
            if(activate && !test && window.IsVisible)window.Activate();
        }

        // The end of every Paint while the overlay is open.
        void LivePainted(){if(live!=null)live.Painted();}

        // Settings search finds live edit as "live", "demo", "desktop" or "full screen".
        void LiveEditEntry()
        {
            var b=new Button{Content="Live edit on the desktop…",HorizontalAlignment=HorizontalAlignment.Stretch,HorizontalContentAlignment=HorizontalAlignment.Left,
                Margin=new Thickness(0,4,0,4),ToolTip="Demo mode: place widgets on a full-screen copy of your desktop at their real size (F11)"};
            AutomationProperties.SetName(b,"Live edit on the desktop");
            AutomationProperties.SetHelpText(b,"Demo mode. Opens your wallpaper, bars and widgets full screen at their real size so you can drag them into place. F11.");
            AutomationProperties.SetAcceleratorKey(b,"F11");
            b.Click+=delegate{OpenLiveEditor();};
            Side.Children.Add(b);
        }

        [DllImport("user32.dll")] static extern IntPtr GetForegroundWindow();
        [DllImport("user32.dll")] static extern IntPtr GetDesktopWindow();
        [DllImport("user32.dll")] static extern uint GetWindowThreadProcessId(IntPtr window,out uint process);
        [DllImport("user32.dll")] static extern bool SetWindowPos(IntPtr window,IntPtr after,int x,int y,int width,int height,uint flags);
        [DllImport("gdi32.dll")] static extern bool DeleteObject(IntPtr gdiObject);

        static bool IsTypingIn(object focused)
        {
            return focused is TextBoxBase || focused is ComboBox || focused is ComboBoxItem || focused is PasswordBox;
        }

        // ------------------------------------------------------------------ The overlay
        sealed partial class LiveSession
        {
            readonly Editor ed;
            readonly LiveMode mode;
            internal readonly PreviewCanvas Canvas;   // the editor's preview while live edit is open
            internal readonly Canvas Chrome;          // handles, measurements and the resize ghost
            readonly Canvas ui;                       // the toolbar, panels and messages
            readonly Grid root,scene,stage;
            internal Window Window;
            internal readonly Brush Wallpaper;
            readonly LiveWallpaper paper;
            MediaElement video;
            bool videoPlaying;
            readonly System.Drawing.Rectangle pixels;
            internal readonly double Scale,ScaleY;
            internal readonly Size Size;
            readonly string displayName;
            readonly string accent;
            readonly LiveReveal reveal;
            BitmapSource capture;
            bool shader;
            readonly DispatcherTimer watch,toastTimer;
            bool closing,ended,awaiting,userClosed,switchQueued;
            int blankChecks;
            Border toolbar,toast,libraryPanel,inspectorPanel;
            TextBlock toastText,inspectorTitle;
            Button undoButton,redoButton,snapButton,gridButton,addButton;
            ScrollViewer inspectorHost;
            TextBox librarySearch;
            StackPanel libraryList;
            string lastStatus;

            internal bool Ended{get{return ended;}}
            internal bool Awaiting{get{return awaiting;}}
            internal bool TimersRunning{get{return watch.IsEnabled || toastTimer.IsEnabled;}}
            internal bool InspectorOpen{get{return inspectorPanel!=null && inspectorPanel.Visibility==Visibility.Visible;}}
            internal bool LibraryOpen{get{return libraryPanel!=null && libraryPanel.Visibility==Visibility.Visible;}}
            internal Grid Root{get{return root;}}
            internal string ToastText{get{return toastText.Text;}}
            bool Animate{get{return mode==LiveMode.Shown && LiveReveal.MotionAllowed;}}

            internal LiveSession(Editor ed,LiveMode mode,Forms.Screen screen)
            {
                this.ed=ed;this.mode=mode;
                var display=ed.displaySizes[ed.MonitorIndex];
                Scale=display.Item4;
                var area=ed.PlacementArea("screen");
                Size=new Size(area.Width,area.Height);
                pixels=screen!=null?screen.Bounds:new System.Drawing.Rectangle(0,0,
                    Math.Max(1,(int)Math.Round(Size.Width*Scale)),Math.Max(1,(int)Math.Round(Size.Height*Scale)));
                ScaleY=screen!=null && area.Height>0?pixels.Height/area.Height:Scale;
                displayName="Display "+(ed.MonitorIndex+1);
                var theme=Format.EffectiveTheme(ed.layout,null);
                accent=Format.S(theme,"accent","#CECECE");
                paper=LiveWallpaper.For(pixels,Scale,Size,ed.layout,theme);
                Wallpaper=paper.Brush;
                // The desktop as it is now: the reveal sweeps the editor in over it, and back out.
                if(mode==LiveMode.Shown && LiveReveal.MotionAllowed)capture=CaptureScreen(pixels);

                Canvas=new PreviewCanvas{Focusable=true,AllowDrop=true,ClipToBounds=true,Background=Wallpaper,
                    HorizontalAlignment=HorizontalAlignment.Left,VerticalAlignment=VerticalAlignment.Top,FocusVisualStyle=null};
                Canvas.Width=Size.Width;Canvas.Height=Size.Height;
                Canvas.Entries=ed.PreviewEntries;
                AutomationProperties.SetName(Canvas,"Live desktop, "+displayName);
                AutomationProperties.SetHelpText(Canvas,"Tab and Shift+Tab choose a widget. Arrow keys move it 1 DIP, with Shift 10 DIP, or reorder it in a bar. "+
                    "Enter opens its settings, Delete removes it, Ctrl+Z undoes. Esc closes live edit.");
                KeyboardNavigation.SetTabIndex(Canvas,0);
                Chrome=new Canvas{Width=Size.Width,Height=Size.Height,HorizontalAlignment=HorizontalAlignment.Left,VerticalAlignment=VerticalAlignment.Top};
                stage=new Grid{HorizontalAlignment=HorizontalAlignment.Left,VerticalAlignment=VerticalAlignment.Top,Width=Size.Width,Height=Size.Height};
                if(paper.VideoPath!=null && WallpaperSettings.VideoPlaybackAvailable && mode==LiveMode.Shown)stage.Children.Add(Video(paper));
                stage.Children.Add(Canvas);stage.Children.Add(Chrome);
                ui=new Canvas{Width=Size.Width,Height=Size.Height};
                scene=new Grid{Width=Size.Width,Height=Size.Height};
                scene.Children.Add(stage);scene.Children.Add(ui);
                root=new Grid{Width=Size.Width,Height=Size.Height,Background=Brushes.Black,HorizontalAlignment=HorizontalAlignment.Left,VerticalAlignment=VerticalAlignment.Top,
                    UseLayoutRounding=true,SnapsToDevicePixels=true};
                root.Children.Add(scene);
                // Studio's own styles (buttons, scroll bars, focus widths) for the toolbar and the moved inspector.
                root.Resources.MergedDictionaries.Add(ed.window.Resources);
                TextElement.SetForeground(root,ed.window.Foreground);
                TextElement.SetFontFamily(root,ed.window.FontFamily);
                TextElement.SetFontSize(root,ed.window.FontSize);
                KeyboardNavigation.SetTabNavigation(root,KeyboardNavigationMode.Cycle);
                KeyboardNavigation.SetControlTabNavigation(root,KeyboardNavigationMode.Cycle);

                BuildToolbar();
                BuildToast();
                HookInput();
                reveal=new LiveReveal(root,scene,capture,(Color)ColorConverter.ConvertFromString(Wcag.Readable(accent,3,"#101010")));
                watch=new DispatcherTimer(DispatcherPriority.Input){Interval=TimeSpan.FromMilliseconds(110)};
                watch.Tick+=delegate{CheckFocus(GetForegroundWindow());};
                toastTimer=new DispatcherTimer{Interval=TimeSpan.FromMilliseconds(2600)};
                toastTimer.Tick+=delegate{toastTimer.Stop();HideToast();};
                if(mode!=LiveMode.Headless)BuildWindow();
            }

            static BitmapSource CaptureScreen(System.Drawing.Rectangle r)
            {
                try{
                    using(var bitmap=new System.Drawing.Bitmap(r.Width,r.Height,System.Drawing.Imaging.PixelFormat.Format32bppRgb))
                    using(var g=System.Drawing.Graphics.FromImage(bitmap)){
                        g.CopyFromScreen(r.Left,r.Top,0,0,r.Size,System.Drawing.CopyPixelOperation.SourceCopy);
                        IntPtr handle=bitmap.GetHbitmap();
                        try{
                            var image=Imaging.CreateBitmapSourceFromHBitmap(handle,IntPtr.Zero,Int32Rect.Empty,BitmapSizeOptions.FromEmptyOptions());
                            image.Freeze();
                            return image;
                        }finally{DeleteObject(handle);}
                    }
                }catch(Exception){return null;}
            }

            UIElement Video(LiveWallpaper source)
            {
                string fit=source.Fit;
                video=new MediaElement{Source=new Uri(source.VideoPath),IsMuted=true,LoadedBehavior=MediaState.Manual,UnloadedBehavior=MediaState.Close,
                    Stretch=fit=="fit"?Stretch.Uniform:fit=="stretch"?Stretch.Fill:fit=="center"?Stretch.None:Stretch.UniformToFill,IsHitTestVisible=false};
                video.MediaOpened+=delegate{videoPlaying=true;Canvas.Background=Brushes.Transparent;};
                video.MediaFailed+=delegate{videoPlaying=false;Canvas.Background=Wallpaper;};
                video.MediaEnded+=delegate{video.Position=TimeSpan.Zero;video.Play();};
                video.Loaded+=delegate{video.Play();};
                return video;
            }

            void BuildWindow()
            {
                double primaryX,primaryY;EditorPlacement.PrimaryScale(out primaryX,out primaryY);
                Window=new Window{Title="Desktop Studio live edit",WindowStyle=WindowStyle.None,ResizeMode=ResizeMode.NoResize,ShowInTaskbar=false,
                    Topmost=true,Background=Brushes.Black,WindowStartupLocation=WindowStartupLocation.Manual,UseLayoutRounding=true,
                    Left=pixels.Left/primaryX,Top=pixels.Top/primaryY,Width=Size.Width,Height=Size.Height,Content=root,
                    FontFamily=ed.window.FontFamily,FontSize=ed.window.FontSize,Foreground=ed.window.Foreground};
                AutomationProperties.SetName(Window,"Live edit, "+displayName);
                if(mode==LiveMode.Shown && ed.window.IsVisible)Window.Owner=ed.window;
                Window.SourceInitialized+=delegate{
                    var hwnd=new WindowInteropHelper(Window).Handle;
                    // DWM's own fade would blur the sweep; the reveal is the transition.
                    try{int on=1;Program.DwmSetWindowAttribute(hwnd,3,ref on,4);int dark=1;Program.DwmSetWindowAttribute(hwnd,20,ref dark,4);}catch(DllNotFoundException){}
                    Place();
                };
                // Moving onto a display with another scale: put the window back on its exact pixels.
                Window.DpiChanged+=(sender,e)=>{
                    if(Window==null)return;
                    double sx=e.NewDpi.DpiScaleX>0?e.NewDpi.DpiScaleX:Scale;
                    double sy=e.NewDpi.DpiScaleY>0?e.NewDpi.DpiScaleY:ScaleY;
                    Window.Width=pixels.Width/sx;
                    Window.Height=pixels.Height/sy;
                    Place();
                    Window.Dispatcher.BeginInvoke((Action)Place,DispatcherPriority.Send);
                };
                Window.Deactivated+=OnDeactivated;
                Window.Activated+=delegate{awaiting=false;blankChecks=0;watch.Stop();if(!Window.Topmost)Window.Topmost=true;};
                Window.Closed+=delegate{Cleanup();};
                Window.PreviewKeyDown+=WindowKeyDown;
                Window.KeyDown+=WindowKeyLate;
                new WindowInteropHelper(Window).EnsureHandle();
            }

            void Place()
            {
                if(Window==null)return;
                var hwnd=new WindowInteropHelper(Window).Handle;
                if(hwnd==IntPtr.Zero)return;
                // SWP_NOACTIVATE | SWP_NOOWNERZORDER: exactly the monitor's pixels, above everything.
                SetWindowPos(hwnd,new IntPtr(-1),pixels.Left,pixels.Top,pixels.Width,pixels.Height,0x0010|0x0200);
            }

            internal void Opened()
            {
                PlaceToolbar();
                Painted();
                if(mode!=LiveMode.Shown)return;
                shader=RevealEffect.HardwareAvailable;
                bool sweep=Animate && capture!=null;
                if(sweep)reveal.Pose(0,shader);
                Window.ContentRendered+=delegate{
                    if(sweep)reveal.Run(0,1,LiveReveal.EnterMilliseconds,shader,null);
                };
                SystemEvents.DisplaySettingsChanged+=DisplayChanged;
                Window.Show();
                Place();
                Window.Activate();
                Canvas.Focus();Keyboard.Focus(Canvas);
                Say("Live edit is open on "+displayName+". Drag widgets to place them. Tab chooses a widget, arrow keys move it, Enter opens its settings, Esc closes.",true);
                ShowToast("Drag widgets to place them  ·  Double-click for settings  ·  Esc or Done to finish",4200);
            }

            internal void Abandon(){ended=true;closing=true;RestoreInspector();if(Window!=null)Window.Close();}

            internal void Focus()
            {
                if(Window!=null){Window.Activate();Canvas.Focus();}
            }

            void DisplayChanged(object sender,EventArgs e){Canvas.Dispatcher.BeginInvoke((Action)delegate{Close(false);});}

            // ------------------------------------------------------------ Closing
            // Esc, F11 and Done sweep back out; switching away closes at once.
            internal void Close(bool animate)
            {
                if(closing)return;
                closing=true;userClosed=animate;
                EndResize(true);
                ed.CancelPreviewDrag();
                watch.Stop();toastTimer.Stop();
                if(animate && Animate && capture!=null && Window!=null && Window.IsVisible){
                    CloseInspector(false);CloseLibrary(false);
                    reveal.Run(1,0,LiveReveal.ExitMilliseconds,shader,Finish);
                    return;
                }
                Finish();
            }
            void Finish()
            {
                if(Window!=null && !ended)Window.Close();
                Cleanup();
            }
            void Cleanup()
            {
                if(ended)return;
                ended=true;closing=true;
                watch.Stop();toastTimer.Stop();
                reveal.Remove();
                RestoreInspector();
                if(video!=null){video.Stop();video.Close();video=null;}
                if(mode==LiveMode.Shown)SystemEvents.DisplaySettingsChanged-=DisplayChanged;
                capture=null;
                ed.LiveEnded(this,userClosed);
                if(mode==LiveMode.Shown && !userClosed)Say("Closed live edit.",false);
            }

            // ------------------------------------------------------------ Switching away
            // The overlay closes when another app (Alt+Tab, the Start menu) takes the foreground. Studio's
            // own windows (a file dialog from the inspector) keep it: it steps out of the topmost band
            // until focus returns, then takes the foreground again.
            void OnDeactivated(object sender,EventArgs e)
            {
                if(closing)return;
                ed.CancelPreviewDrag();EndResize(true);
                Canvas.Dispatcher.BeginInvoke(DispatcherPriority.Input,(Action)delegate{CheckFocus(GetForegroundWindow());});
            }

            internal void CheckFocus(IntPtr foreground)
            {
                if(closing)return;
                IntPtr self=Window==null?IntPtr.Zero:new WindowInteropHelper(Window).Handle;
                if((Window!=null && Window.IsActive) || (foreground!=IntPtr.Zero && foreground==self)){awaiting=false;blankChecks=0;watch.Stop();return;}
                if(foreground==IntPtr.Zero){
                    // Mid-switch there is briefly no foreground window.
                    if(++blankChecks<=6){watch.Start();return;}
                    Close(false);return;
                }
                blankChecks=0;
                uint process;
                GetWindowThreadProcessId(foreground,out process);
                bool own=process==(uint)Process.GetCurrentProcess().Id;
                IntPtr main=new WindowInteropHelper(ed.window).Handle;
                if(own && foreground!=main){
                    awaiting=true;
                    if(Window!=null && Window.Topmost)Window.Topmost=false;
                    watch.Start();return;
                }
                if(own && awaiting){
                    awaiting=false;watch.Stop();
                    if(Window!=null){Window.Topmost=true;Window.Activate();}
                    return;
                }
                Close(false);
            }

            // ------------------------------------------------------------ Paint
            internal void Painted()
            {
                if(ended)return;
                Canvas.Clip=null;
                if(videoPlaying)Canvas.Background=Brushes.Transparent;
                foreach(var child in Canvas.Children.OfType<FrameworkElement>().ToList()){
                    var badge=child as Border;
                    if(badge!=null && badge.Tag is string && ((string)badge.Tag).StartsWith(CostBadgeTag,StringComparison.Ordinal)){Canvas.Children.Remove(badge);continue;}
                    // Each card is drawn once at the display's pixel density and then only moved.
                    if(child is WidgetArt || child is IslandFace)child.CacheMode=new BitmapCache(Scale){SnapsToDevicePixels=true};
                }
                if(ed.liveGrid)Canvas.Children.Add(GridLayer());
                ForgetShifts();
                RefreshChrome();
                RefreshToolbar();
                RefreshInspectorTitle();
                Canvas.Dispatcher.BeginInvoke(DispatcherPriority.Background,(Action)ShowStatus);
            }

            void ShowStatus()
            {
                if(ended)return;
                string text=ed.status;
                if(String.IsNullOrEmpty(text) || text==lastStatus)return;
                lastStatus=text;
                ShowToast(text,2600);
            }

            FrameworkElement GridLayer()
            {
                var area=ed.PlacementArea(ed.liveSnap?Format.DragSnapping(ed.layout).Reference:"work");
                double px=1/Scale;
                var minor=new Pen(Palette.Get("#16FFFFFF"),px);minor.Freeze();
                var major=new Pen(Palette.Get("#30FFFFFF"),px);major.Freeze();
                var tile=new DrawingGroup();
                using(var dc=tile.Open()){
                    dc.DrawRectangle(Brushes.Transparent,null,new Rect(0,0,64,64));
                    for(int i=8;i<64;i+=8){dc.DrawLine(minor,new Point(i,0),new Point(i,64));dc.DrawLine(minor,new Point(0,i),new Point(64,i));}
                    dc.DrawLine(major,new Point(0,0),new Point(0,64));dc.DrawLine(major,new Point(0,0),new Point(64,0));
                }
                tile.Freeze();
                var brush=new DrawingBrush(tile){TileMode=TileMode.Tile,Stretch=Stretch.None,ViewboxUnits=BrushMappingMode.Absolute,Viewbox=new Rect(0,0,64,64),
                    ViewportUnits=BrushMappingMode.Absolute,Viewport=new Rect(area.X,area.Y,64,64)};
                brush.Freeze();
                var layer=new Rectangle{Width=area.Width,Height=area.Height,Fill=brush,IsHitTestVisible=false,CacheMode=new BitmapCache(Scale)};
                System.Windows.Controls.Canvas.SetLeft(layer,area.X);System.Windows.Controls.Canvas.SetTop(layer,area.Y);
                Panel.SetZIndex(layer,-2);
                return layer;
            }

            // ------------------------------------------------------------ Announcements and messages
            void Say(string text,bool assertive){Announcer.Say(toastText,text,assertive);}

            void BuildToast()
            {
                toastText=new TextBlock{FontSize=13,TextWrapping=TextWrapping.NoWrap,TextTrimming=TextTrimming.CharacterEllipsis,MaxWidth=Math.Min(760,Size.Width-80)};
                if(!SystemParameters.HighContrast)toastText.Foreground=Palette.Get("#F2F2F2");
                AutomationProperties.SetLiveSetting(toastText,AutomationLiveSetting.Polite);
                toast=Glass(toastText,16,new Thickness(16,9,16,10),"#C8161616");
                toast.IsHitTestVisible=false;toast.Opacity=0;
                ui.Children.Add(toast);
            }

            internal void ShowToast(string text,int milliseconds)
            {
                toastText.Text=text;
                toast.Measure(new Size(Double.PositiveInfinity,Double.PositiveInfinity));
                double width=toast.DesiredSize.Width;
                System.Windows.Controls.Canvas.SetLeft(toast,Math.Round((Size.Width-width)/2));
                System.Windows.Controls.Canvas.SetTop(toast,Math.Round(ToastTop()));
                Fade(toast,1,Animate?140:0);
                InvalidateGlass(toast);
                toastTimer.Stop();toastTimer.Interval=TimeSpan.FromMilliseconds(milliseconds);
                if(mode!=LiveMode.Headless)toastTimer.Start();
            }
            void HideToast(){Fade(toast,0,Animate?260:0);}

            double ToastTop()
            {
                // Above the dock (or the bottom of the screen), clear of the bars.
                double bottom=Size.Height-24;
                foreach(var pair in ed.bounds){
                    var w=Format.Each(ed.layout).FirstOrDefault(x=>Format.S(x,"id")==pair.Key);
                    if(w!=null && Format.S(w,"surface")=="dock" && pair.Value.Top>Size.Height*.5)bottom=Math.Min(bottom,pair.Value.Top-14);
                }
                return Math.Max(0,bottom-44);
            }

            static void Fade(UIElement element,double to,int milliseconds)
            {
                if(milliseconds<=0){element.BeginAnimation(UIElement.OpacityProperty,null);element.Opacity=to;return;}
                element.BeginAnimation(UIElement.OpacityProperty,new System.Windows.Media.Animation.DoubleAnimation(to,TimeSpan.FromMilliseconds(milliseconds))
                    {EasingFunction=new System.Windows.Media.Animation.CubicEase{EasingMode=System.Windows.Media.Animation.EasingMode.EaseOut}});
            }

            // ------------------------------------------------------------ Glass panels
            // A frosted card: the blurred wallpaper under it (the same blur the widget cards use), a dark tint,
            // a hairline edge and a soft shadow. High contrast uses the system window colours instead.
            Border Glass(UIElement content,double radius,Thickness padding,string tint)
            {
                var frame=new Border{CornerRadius=new CornerRadius(radius),Padding=padding,Child=content};
                var holder=new Grid();
                bool hc=SystemParameters.HighContrast;
                if(!hc){
                    var shadow=new Border{CornerRadius=new CornerRadius(radius),Background=Palette.Get("#A0000000"),Margin=new Thickness(1),
                        Effect=new DropShadowEffect{BlurRadius=26,ShadowDepth=5,Direction=270,Opacity=.42,Color=Colors.Black,RenderingBias=RenderingBias.Performance},
                        IsHitTestVisible=false};
                    holder.Children.Add(shadow);
                    holder.Children.Add(new LiveGlass(this,radius,Palette.Get(tint)));
                    frame.BorderBrush=Palette.Get("#3DFFFFFF");
                }else{
                    frame.Background=SystemColors.WindowBrush;frame.BorderBrush=SystemColors.WindowTextBrush;
                }
                frame.BorderThickness=new Thickness(1);
                holder.Children.Add(frame);
                var outer=new Border{Child=holder};
                return outer;
            }
            static void InvalidateGlass(FrameworkElement panel)
            {
                var outer=panel as Border;
                var holder=outer==null?null:outer.Child as Grid;
                if(holder==null)return;
                foreach(var glass in holder.Children.OfType<LiveGlass>())glass.InvalidateVisual();
            }
            internal PreviewBackdrop Backdrop{get{return ed.previewBackdrop;}}

            sealed class LiveGlass : FrameworkElement
            {
                readonly LiveSession owner;readonly double radius;readonly Brush tint;
                internal LiveGlass(LiveSession owner,double radius,Brush tint){this.owner=owner;this.radius=radius;this.tint=tint;IsHitTestVisible=false;}
                protected override void OnRender(DrawingContext dc)
                {
                    var size=new Rect(RenderSize);
                    if(size.Width<=0 || size.Height<=0)return;
                    dc.PushClip(new RectangleGeometry(size,radius,radius));
                    var backdrop=owner.Backdrop;
                    if(backdrop!=null && owner.root.IsAncestorOf(this)){
                        var at=TranslatePoint(new Point(0,0),owner.root);
                        backdrop.Draw(dc,new Rect(at,size.Size),size.Width,size.Height,true);
                    }
                    dc.DrawRectangle(tint,null,size);
                    dc.Pop();
                }
            }

            // Lets a panel be moved by dragging `handle`; the panel stays on screen.
            void Draggable(FrameworkElement handle,FrameworkElement panel,Action moved)
            {
                Point? grab=null;
                handle.MouseLeftButtonDown+=(s,e)=>{
                    if(FindParent<ButtonBase>(e.OriginalSource as DependencyObject)!=null)return;
                    grab=e.GetPosition(panel);handle.CaptureMouse();e.Handled=true;
                };
                handle.MouseMove+=(s,e)=>{
                    if(grab==null || e.LeftButton!=MouseButtonState.Pressed)return;
                    var p=e.GetPosition(ui);
                    MovePanel(panel,p.X-grab.Value.X,p.Y-grab.Value.Y);
                    if(moved!=null)moved();
                };
                handle.MouseLeftButtonUp+=(s,e)=>{if(grab!=null){grab=null;handle.ReleaseMouseCapture();e.Handled=true;}};
                handle.LostMouseCapture+=(s,e)=>{grab=null;};
            }
            void MovePanel(FrameworkElement panel,double x,double y)
            {
                double w=panel.ActualWidth>0?panel.ActualWidth:panel.DesiredSize.Width,h=panel.ActualHeight>0?panel.ActualHeight:panel.DesiredSize.Height;
                x=Math.Max(8,Math.Min(Size.Width-w-8,x));y=Math.Max(8,Math.Min(Size.Height-h-8,y));
                // Whole device pixels keep text and hairlines crisp while the panel moves.
                x=Math.Round(x*Scale)/Scale;y=Math.Round(y*Scale)/Scale;
                System.Windows.Controls.Canvas.SetLeft(panel,x);System.Windows.Controls.Canvas.SetTop(panel,y);
                InvalidateGlass(panel);
            }
            static T FindParent<T>(DependencyObject node) where T:DependencyObject
            {
                while(node!=null){
                    var hit=node as T;if(hit!=null)return hit;
                    node=node is Visual || node is System.Windows.Media.Media3D.Visual3D?VisualTreeHelper.GetParent(node):LogicalTreeHelper.GetParent(node);
                }
                return null;
            }

            // ------------------------------------------------------------ Toolbar
            Button ToolButton(string glyph,string label,string name,string tip,Action click,bool showLabel)
            {
                var content=new StackPanel{Orientation=Orientation.Horizontal};
                content.Children.Add(new TextBlock{Text=glyph,FontFamily=StudioIcons.Font,FontSize=14,VerticalAlignment=VerticalAlignment.Center});
                if(showLabel)content.Children.Add(new TextBlock{Text=label,Margin=new Thickness(7,0,0,0),FontSize=13,VerticalAlignment=VerticalAlignment.Center});
                var b=new Button{Content=content,Padding=new Thickness(showLabel?11:10,8,showLabel?13:10,8),Margin=new Thickness(2,0,2,0),
                    BorderThickness=new Thickness(0),ToolTip=tip,Background=Palette.Get("#00FFFFFF")};
                AutomationProperties.SetName(b,name);
                b.Click+=delegate{click();};
                return b;
            }
            static UIElement Divider()
            {
                return new Border{Width=1,Margin=new Thickness(6,7,6,7),Background=Palette.Get("#3DFFFFFF")};
            }

            void BuildToolbar()
            {
                var row=new StackPanel{Orientation=Orientation.Horizontal};
                var grip=new TextBlock{Text="",FontFamily=StudioIcons.Font,FontSize=14,Margin=new Thickness(4,0,6,0),VerticalAlignment=VerticalAlignment.Center,
                    Foreground=Palette.Get("#A8A8A8"),Cursor=Cursors.SizeAll,ToolTip="Drag to move the toolbar",Background=Brushes.Transparent,Padding=new Thickness(2,8,2,8)};
                row.Children.Add(grip);
                var title=new TextBlock{Text="Live edit",FontWeight=FontWeights.SemiBold,FontSize=13,Margin=new Thickness(0,0,4,0),VerticalAlignment=VerticalAlignment.Center};
                row.Children.Add(title);
                int connectedCount=ed.monitors!=null?ed.monitors.Length:0;
                if(connectedCount>=2){
                    var switcher=new ComboBox{FontSize=12,Margin=new Thickness(4,0,6,0),Padding=new Thickness(8,3,8,3),
                        VerticalAlignment=VerticalAlignment.Center,ToolTip="Switch display in live edit"};
                    AutomationProperties.SetName(switcher,"Switch display");
                    for(int i=0;i<connectedCount;i++)
                        switcher.Items.Add("Display "+(i+1)+(i==0?" · Primary":""));
                    switcher.SelectedIndex=Math.Max(0,Math.Min(connectedCount-1,ed.MonitorIndex));
                    switcher.SelectionChanged+=delegate{
                        int next=switcher.SelectedIndex;
                        if(closing || ended || next<0 || next>=connectedCount || next==ed.MonitorIndex)return;
                        RequestSwitchMonitor(next);
                    };
                    row.Children.Add(switcher);
                }else{
                    var place=new TextBlock{Text=displayName,FontSize=12,Foreground=Palette.Get("#B4B4B4"),Margin=new Thickness(4,1,6,0),VerticalAlignment=VerticalAlignment.Center};
                    row.Children.Add(place);
                }
                row.Children.Add(Divider());
                addButton=ToolButton("","Add widget","Add widget","Add a widget from the library (Ctrl+Shift+F)",()=>ToggleLibrary(true),true);
                row.Children.Add(addButton);
                row.Children.Add(Divider());
                undoButton=ToolButton("","Undo","Undo","Undo (Ctrl+Z)",()=>ed.Undo(),false);
                redoButton=ToolButton("","Redo","Redo","Redo (Ctrl+Y)",()=>ed.Redo(),false);
                AutomationProperties.SetAcceleratorKey(undoButton,"Ctrl+Z");AutomationProperties.SetAcceleratorKey(redoButton,"Ctrl+Y");
                ToolTipService.SetShowOnDisabled(undoButton,true);ToolTipService.SetShowOnDisabled(redoButton,true);
                row.Children.Add(undoButton);row.Children.Add(redoButton);
                row.Children.Add(Divider());
                snapButton=ToolButton("","Snap","Snap","Snap to edges, paddings and other widgets. Hold Alt to place freely.",ToggleSnap,true);
                gridButton=ToolButton("","Grid","Grid","Show an 8 DIP grid and place widgets on it (Ctrl+G)",ToggleGrid,true);
                row.Children.Add(snapButton);row.Children.Add(gridButton);
                row.Children.Add(Divider());
                var settings=ToolButton("","Settings","Settings","Settings for the selection (Enter, or double-click a widget)",()=>OpenInspector(true),false);
                row.Children.Add(settings);
                var done=ToolButton("","Done","Done","Finish live edit (Esc)",()=>Close(true),true);
                done.Margin=new Thickness(6,0,0,0);
                if(!SystemParameters.HighContrast){done.Background=Palette.Get("#DEDEDE");done.Foreground=Palette.Get("#181818");}
                AutomationProperties.SetAcceleratorKey(done,"Escape");
                row.Children.Add(done);
                toolbar=Glass(row,20,new Thickness(6,5,6,5),"#B8161616");
                AutomationProperties.SetName(toolbar,"Live edit toolbar");
                KeyboardNavigation.SetTabNavigation(row,KeyboardNavigationMode.Continue);
                ui.Children.Add(toolbar);
                Draggable(grip,toolbar,()=>{ed.liveToolbarAt=new Point(System.Windows.Controls.Canvas.GetLeft(toolbar),System.Windows.Controls.Canvas.GetTop(toolbar));PlacePanels();});
            }

            void PlaceToolbar()
            {
                toolbar.Measure(new Size(Double.PositiveInfinity,Double.PositiveInfinity));
                var size=toolbar.DesiredSize;
                Point at;
                if(ed.liveToolbarAt.HasValue)at=ed.liveToolbarAt.Value;
                else{
                    // Just under the top bar and the island, centred.
                    double below=0;
                    foreach(var pair in ed.bounds){
                        var w=Format.Each(ed.layout).FirstOrDefault(x=>Format.S(x,"id")==pair.Key);
                        if(w!=null && Format.S(w,"surface")=="top" && pair.Value.Bottom<Size.Height*.4)below=Math.Max(below,pair.Value.Bottom);
                    }
                    foreach(var island in Canvas.Children.OfType<IslandFace>())below=Math.Max(below,System.Windows.Controls.Canvas.GetTop(island)+island.Height);
                    at=new Point((Size.Width-size.Width)/2,below+18);
                }
                toolbar.Width=size.Width;toolbar.Height=size.Height;
                MovePanel(toolbar,at.X,at.Y);
            }
            Rect ToolbarRect
            {
                get{
                    double x=System.Windows.Controls.Canvas.GetLeft(toolbar),y=System.Windows.Controls.Canvas.GetTop(toolbar);
                    return new Rect(Double.IsNaN(x)?0:x,Double.IsNaN(y)?0:y,toolbar.Width>0?toolbar.Width:toolbar.DesiredSize.Width,toolbar.Height>0?toolbar.Height:toolbar.DesiredSize.Height);
                }
            }

            void RefreshToolbar()
            {
                undoButton.IsEnabled=ed.history.Count>0;
                redoButton.IsEnabled=ed.future.Count>0;
                undoButton.ToolTip=ed.history.Count>0?"Undo: "+ed.UndoLabel+" (Ctrl+Z)":"Nothing to undo";
                redoButton.ToolTip=ed.future.Count>0?"Redo: "+ed.RedoLabel+" (Ctrl+Y)":"Nothing to redo";
                AutomationProperties.SetName(undoButton,ed.history.Count>0?"Undo "+ed.UndoLabel:"Undo");
                AutomationProperties.SetName(redoButton,ed.future.Count>0?"Redo "+ed.RedoLabel:"Redo");
                Toggled(snapButton,ed.liveSnap,"Snap");
                Toggled(gridButton,ed.liveGrid,"Grid");
            }
            void Toggled(Button button,bool on,string name)
            {
                string fill=on?Palette.TintHex("#262626",accent,.38):"#00FFFFFF";
                button.Background=Palette.Get(on?fill:"#00FFFFFF");
                button.FontWeight=on?FontWeights.SemiBold:FontWeights.Normal;
                AutomationProperties.SetName(button,name+(on?", on":", off"));
                AutomationProperties.SetItemStatus(button,on?"On":"Off");
            }
            void ToggleSnap()
            {
                ed.liveSnap=!ed.liveSnap;ed.liveSnapChosen=true;
                RefreshToolbar();
                ShowToast(ed.liveSnap?"Snapping on: edges, paddings and other widgets":"Snapping off: widgets go where you drop them",2200);
                Say(ed.liveSnap?"Snapping on.":"Snapping off.",false);
            }
            void ToggleGrid()
            {
                ed.liveGrid=!ed.liveGrid;
                ed.Paint();
                ShowToast(ed.liveGrid?"Grid on: widgets land on an 8 DIP grid":"Grid off",2200);
                Say(ed.liveGrid?"Grid on.":"Grid off.",false);
            }

            internal void RequestSwitchMonitor(int nextIndex)
            {
                if(closing || ended || switchQueued || ed.monitors==null || nextIndex<0 || nextIndex>=ed.monitors.Length || nextIndex==ed.MonitorIndex)return;
                switchQueued=true;
                Canvas.Dispatcher.BeginInvoke((Action)delegate{
                    switchQueued=false;
                    if(closing || ended)return;
                    ed.SwitchLiveMonitor(this,nextIndex,mode);
                });
            }
            internal void EnsureLibraryOpen()
            {
                if(!LibraryOpen)ToggleLibrary(false);
            }
            // ------------------------------------------------------------ Widget library
            void ToggleLibrary(bool focusSearch)
            {
                if(LibraryOpen){CloseLibrary(true);return;}
                if(libraryPanel==null)BuildLibrary();
                FillLibrary();
                libraryPanel.Visibility=Visibility.Visible;
                PlacePanels();
                Fade(libraryPanel,1,Animate?120:0);
                if(focusSearch){librarySearch.Focus();Keyboard.Focus(librarySearch);librarySearch.SelectAll();}
                Say("Widget library. Type to filter, Enter or click to add, or drag a widget onto the desktop.",false);
            }
            internal void CloseLibrary(bool focusCanvas)
            {
                if(!LibraryOpen)return;
                libraryPanel.Visibility=Visibility.Collapsed;
                if(focusCanvas){Canvas.Focus();Keyboard.Focus(Canvas);}
            }
            void BuildLibrary()
            {
                var stack=new DockPanel{Width=300};
                var header=new DockPanel{Margin=new Thickness(2,0,0,8),Background=Brushes.Transparent,Cursor=Cursors.SizeAll};
                var close=ToolButton("","Close","Close widget library","Close (Esc)",()=>CloseLibrary(true),false);
                close.Padding=new Thickness(8,6,8,6);
                DockPanel.SetDock(close,Dock.Right);header.Children.Add(close);
                header.Children.Add(new TextBlock{Text="Add widget",FontWeight=FontWeights.SemiBold,FontSize=15,VerticalAlignment=VerticalAlignment.Center});
                DockPanel.SetDock(header,Dock.Top);stack.Children.Add(header);
                var searchHost=new Grid{Margin=new Thickness(0,0,0,8)};
                librarySearch=new TextBox{Padding=new Thickness(29,5,7,5),ToolTip="Filter the widget library"};
                AutomationProperties.SetName(librarySearch,"Filter widgets");
                var lens=new TextBlock{Text="",FontFamily=StudioIcons.Font,FontSize=12,Foreground=Palette.Get("#A8A8A8"),Margin=new Thickness(10,0,0,0),IsHitTestVisible=false};
                var hint=new TextBlock{Text="Find widget",Margin=new Thickness(29,0,0,0),Foreground=Palette.Get("#A8A8A8"),IsHitTestVisible=false};
                librarySearch.TextChanged+=delegate{hint.Visibility=librarySearch.Text.Length==0?Visibility.Visible:Visibility.Collapsed;FillLibrary();};
                librarySearch.KeyDown+=(s,e)=>{
                    if(e.Key==Key.Enter){var first=libraryList.Children.OfType<Button>().FirstOrDefault();if(first!=null)first.RaiseEvent(new RoutedEventArgs(ButtonBase.ClickEvent));e.Handled=true;}
                    else if(e.Key==Key.Down){var first=libraryList.Children.OfType<Button>().FirstOrDefault();if(first!=null)first.Focus();e.Handled=true;}
                };
                searchHost.Children.Add(librarySearch);searchHost.Children.Add(lens);searchHost.Children.Add(hint);
                DockPanel.SetDock(searchHost,Dock.Top);stack.Children.Add(searchHost);
                libraryList=new StackPanel();
                var scroll=new ScrollViewer{Content=libraryList,VerticalScrollBarVisibility=ScrollBarVisibility.Auto,MaxHeight=Math.Max(200,Math.Min(560,Size.Height-260))};
                stack.Children.Add(scroll);
                libraryPanel=Glass(stack,20,new Thickness(14,12,10,12),"#E0181818");
                AutomationProperties.SetName(libraryPanel,"Widget library");
                libraryPanel.Visibility=Visibility.Collapsed;
                ui.Children.Add(libraryPanel);
                Draggable(header,libraryPanel,null);
            }
            void FillLibrary()
            {
                libraryList.Children.Clear();
                string term=librarySearch.Text.Trim(),group="";
                foreach(int i in ed.LibraryOrder()){
                    string type=Format.Items[i,0],label=Format.Items[i,1],section=Format.Items[i,2];
                    if(label.IndexOf(term,StringComparison.OrdinalIgnoreCase)<0 && section.IndexOf(term,StringComparison.OrdinalIgnoreCase)<0)continue;
                    if(ed.librarySort==0 && section!=group){
                        group=section;
                        var h=new TextBlock{Text=section,FontSize=11.5,FontWeight=FontWeights.SemiBold,Foreground=Palette.Get("#B0B0B0"),Margin=new Thickness(6,libraryList.Children.Count==0?2:10,0,4)};
                        libraryList.Children.Add(h);
                    }
                    var row=new Grid();
                    row.ColumnDefinitions.Add(new ColumnDefinition{Width=new GridLength(24)});row.ColumnDefinitions.Add(new ColumnDefinition());row.ColumnDefinitions.Add(new ColumnDefinition{Width=new GridLength(18)});
                    row.Children.Add(new TextBlock{Text=Icon(type),FontFamily=StudioIcons.Font,FontSize=14,Foreground=Palette.Get("#C5C5C5")});
                    var l=new TextBlock{Text=label,FontSize=13};Grid.SetColumn(l,1);row.Children.Add(l);
                    var plus=new TextBlock{Text="+",FontSize=15,Foreground=Palette.Get("#909090"),HorizontalAlignment=HorizontalAlignment.Center};Grid.SetColumn(plus,2);row.Children.Add(plus);
                    var b=new Button{Content=row,Padding=new Thickness(8,5,6,5),Margin=new Thickness(0,0,4,3),BorderThickness=new Thickness(0),Background=Palette.Get("#30FFFFFF"),
                        HorizontalContentAlignment=HorizontalAlignment.Stretch,ToolTip="Add "+label+", or drag it to where it goes"};
                    AutomationProperties.SetName(b,"Add "+label);
                    string chosen=type;
                    b.Click+=delegate{AddWidget(chosen);};
                    // Click adds; dragging drops it where it is released (the canvas accepts the drop).
                    LibraryGesture.Attach(b,chosen);
                    libraryList.Children.Add(b);
                }
                if(libraryList.Children.Count==0)libraryList.Children.Add(new TextBlock{Text="No matching widgets",FontSize=13,Margin=new Thickness(6,4,0,0)});
            }
            internal void AddWidget(string type)
            {
                var sample=ed.NewWidget(type);
                CloseLibrary(true);
                if(Format.IsBar(Format.S(sample,"surface"))){ed.AddAt(type,null);return;}
                // A desktop widget lands in the middle of the usable desktop.
                var area=ed.PlacementArea("work");
                var size=DesktopCardSizing.Measure(sample,Format.EffectiveTheme(ed.layout,sample),area.Size,Scale);
                ed.AddAt(type,new Point(area.X+(area.Width-size.Width)/2,area.Y+(area.Height-size.Height)/2));
            }

            // ------------------------------------------------------------ Inspector
            // The editor's own inspector, moved into a floating card while it is open.
            ScrollViewer MainInspectorHost{get{return ed.window.FindName("InspectorScroll") as ScrollViewer;}}

            internal void OpenInspector(bool focus)
            {
                if(inspectorPanel==null)BuildInspector();
                var side=ed.Side;var home=MainInspectorHost;
                if(side!=null && home!=null && home.Content==side){home.Content=null;inspectorHost.Content=side;}
                RefreshInspectorTitle();
                inspectorPanel.Visibility=Visibility.Visible;
                PlacePanels();
                Fade(inspectorPanel,1,Animate?120:0);
                TextScale.ApplyTree(inspectorPanel);
                if(focus && side!=null){
                    Canvas.Dispatcher.BeginInvoke(DispatcherPriority.Loaded,(Action)delegate{
                        var first=FirstFocusable(side);
                        if(first!=null){first.Focus();Keyboard.Focus(first);}
                    });
                }
                Say(inspectorTitle.Text+" settings.",false);
            }
            static Control FirstFocusable(DependencyObject root)
            {
                var queue=new Queue<DependencyObject>();queue.Enqueue(root);
                while(queue.Count>0){
                    var node=queue.Dequeue();
                    var c=node as Control;
                    if(c!=null && c.Focusable && c.IsEnabled && c.IsVisible)return c;
                    int n=VisualTreeHelper.GetChildrenCount(node);
                    for(int i=0;i<n;i++)queue.Enqueue(VisualTreeHelper.GetChild(node,i));
                }
                return null;
            }
            internal void CloseInspector(bool focusCanvas)
            {
                if(!InspectorOpen)return;
                inspectorPanel.Visibility=Visibility.Collapsed;
                RestoreInspector();
                if(focusCanvas){Canvas.Focus();Keyboard.Focus(Canvas);}
            }
            void RestoreInspector()
            {
                if(inspectorHost==null)return;
                var side=inspectorHost.Content as StackPanel;var home=MainInspectorHost;
                if(side!=null && home!=null){inspectorHost.Content=null;home.Content=side;}
            }
            void BuildInspector()
            {
                var stack=new DockPanel{Width=352};
                var header=new DockPanel{Margin=new Thickness(2,0,0,8),Background=Brushes.Transparent,Cursor=Cursors.SizeAll};
                var close=ToolButton("","Close","Close settings","Close (Esc)",()=>CloseInspector(true),false);
                var remove=ToolButton("","Remove","Remove","Remove (Delete)",()=>ed.RemoveSelection(),false);
                var duplicate=ToolButton("","Duplicate","Duplicate","Duplicate (Ctrl+D)",()=>ed.DuplicateSelection(),false);
                foreach(var b in new[]{close,remove,duplicate}){b.Padding=new Thickness(8,6,8,6);DockPanel.SetDock(b,Dock.Right);header.Children.Add(b);}
                inspectorTitle=new TextBlock{FontWeight=FontWeights.SemiBold,FontSize=15,VerticalAlignment=VerticalAlignment.Center};
                header.Children.Add(inspectorTitle);
                DockPanel.SetDock(header,Dock.Top);stack.Children.Add(header);
                inspectorHost=new ScrollViewer{VerticalScrollBarVisibility=ScrollBarVisibility.Auto,MaxHeight=Math.Max(240,Size.Height*.72),Margin=new Thickness(-12,0,0,0)};
                stack.Children.Add(inspectorHost);
                inspectorPanel=Glass(stack,22,new Thickness(14,12,6,12),"#EC181818");
                AutomationProperties.SetName(inspectorPanel,"Settings");
                inspectorPanel.Visibility=Visibility.Collapsed;
                ui.Children.Add(inspectorPanel);
                Draggable(header,inspectorPanel,null);
            }
            void RefreshInspectorTitle()
            {
                if(inspectorTitle==null)return;
                var chosen=ed.SelectedWidgets;
                inspectorTitle.Text=chosen.Length==1?Format.Label(Format.S(chosen[0],"type")):chosen.Length>1?chosen.Length+" widgets":"Layout settings";
                if(InspectorOpen)TextScale.ApplyTree(inspectorPanel);
            }

            // Panels first open under the toolbar, the inspector on the right and the library at the
            // toolbar's left end; after that they stay where they were put.
            void PlacePanels()
            {
                var bar=ToolbarRect;
                foreach(var panel in new[]{libraryPanel,inspectorPanel}){
                    if(panel==null || panel.Visibility!=Visibility.Visible)continue;
                    if(panel.Tag as string=="placed"){InvalidateGlass(panel);continue;}
                    panel.Measure(new Size(Double.PositiveInfinity,Double.PositiveInfinity));
                    double x=panel==libraryPanel?bar.Left:Size.Width-panel.DesiredSize.Width-28;
                    MovePanel(panel,x,bar.Bottom+12);
                    panel.Tag="placed";
                }
            }
        }
    }
}
