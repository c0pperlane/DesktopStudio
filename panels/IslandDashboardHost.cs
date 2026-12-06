using System;
using System.Diagnostics;
using System.Runtime.InteropServices;
using System.Text;
using System.Windows;
using System.Windows.Media;
using System.Windows.Threading;
using Json=System.Collections.Generic.Dictionary<string,object>;

namespace DesktopStudio.Panels
{
    // Where the pointer opens the dashboard, in screen pixels. The trigger is the resting pill (or the
    // top-bar item the island hangs from), optionally widened by a reach on both sides, plus a little
    // slop below it. Once open, the whole panel (with a margin) keeps it open, like caelestia's drawers.
    internal static class IslandHoverZone
    {
        internal static Rect Trigger(Rect pill,double reach,double slop)
        {
            if(pill.IsEmpty)return Rect.Empty;
            reach=Math.Max(0,reach);slop=Math.Max(0,slop);
            return new Rect(pill.Left-reach,pill.Top,pill.Width+2*reach,pill.Height+slop);
        }
        internal static bool Contains(Rect r,Point p){return !r.IsEmpty && p.X>=r.Left && p.X<r.Right && p.Y>=r.Top && p.Y<r.Bottom;}
        internal static bool Inside(Point p,Rect trigger,Rect panel,bool open,double margin)
        {
            if(Contains(trigger,p))return true;
            if(!open || panel.IsEmpty)return false;
            var r=panel;r.Inflate(margin,margin);
            return Contains(r,p);
        }
    }

    // Open/close timing. Closed -> Arming when the pointer enters (not while a button is held, so a
    // drag across the top edge never opens it) -> Open after the open delay -> Leaving when the pointer
    // goes -> Closed after the close delay, unless it comes back. A fullscreen app closes it at once.
    // Pin() opens it from the keyboard or UI Automation; then the pointer must enter and leave first.
    internal sealed class IslandHoverMachine
    {
        internal enum Phase{Closed,Arming,Open,Leaving}
        internal Phase State{get;private set;}
        internal int OpenDelay=IslandDashboardSettings.DefaultOpenDelay,CloseDelay=IslandDashboardSettings.DefaultCloseDelay;
        internal bool Pinned{get;private set;}
        bool entered;
        long since;
        internal bool IsOpen{get{return State==Phase.Open || State==Phase.Leaving;}}
        internal bool Update(bool inside,bool blocked,bool pressed,long now)
        {
            if(blocked){Close();return false;}
            switch(State){
                case Phase.Closed:
                    if(inside && !pressed){State=Phase.Arming;since=now;if(OpenDelay<=0)State=Phase.Open;}
                    break;
                case Phase.Arming:
                    if(!inside || pressed)State=Phase.Closed;
                    else if(now-since>=OpenDelay)State=Phase.Open;
                    break;
                case Phase.Open:
                    if(inside)entered=true;
                    else if(!Pinned || entered){
                        State=Phase.Leaving;since=now;
                        if(CloseDelay<=0)Close();
                    }
                    break;
                case Phase.Leaving:
                    if(inside)State=Phase.Open;
                    else if(now-since>=CloseDelay)Close();
                    break;
            }
            return IsOpen;
        }
        internal void Pin(){State=Phase.Open;Pinned=true;entered=false;}
        internal void Close(){State=Phase.Closed;Pinned=false;entered=false;}
    }

    // The island's hover dashboard: the pill morphs (size and corner radius) into the panel and the
    // sections fade in, staggered; it collapses back after the close delay.
    internal sealed partial class IslandWindow
    {
        IslandDashboardSettings.Choice dashboard;
        IslandDashboardView dashView;
        IslandDashboardFeed feed;
        DispatcherTimer hoverPoll;
        readonly IslandHoverMachine hover=new IslandHoverMachine();
        bool dashShown,dashAnimating,dashOpening,dashResize,interactive;
        long dashStarted;
        double dashDuration,fromW,fromH,fromR,toW,toH,toR,dashW,dashH,dashR;

        internal bool DashboardEnabled{get{return dashView!=null;}}
        internal bool DashboardShown{get{return dashShown;}}
        bool DashboardVisible{get{return dashShown || dashAnimating;}}
        double SurfaceWidth{get{return dashView==null?IslandFace.NoticeWidth:Math.Max(IslandFace.NoticeWidth,dashView.PanelWidth+24);}}
        double SurfaceHeight{get{return dashView==null?IslandFace.NoticeHeight:Math.Max(IslandFace.NoticeHeight,dashView.MaxPanelHeight);}}

        void SetupDashboard(Json layout)
        {
            dashboard=IslandDashboardSettings.Read(layout);
            if(!dashboard.Enabled)return;
            hover.OpenDelay=dashboard.OpenDelay;hover.CloseDelay=dashboard.CloseDelay;
            dashView=new IslandDashboardView(layout,dashboard.Visible,dashboard.Size){Visibility=Visibility.Hidden,
                HorizontalAlignment=HorizontalAlignment.Center,VerticalAlignment=VerticalAlignment.Top};
            dashView.Command=RunCommand;
            Content=null;
            var stack=new System.Windows.Controls.Grid();
            stack.Children.Add(face);stack.Children.Add(dashView);
            Content=stack;
            feed=new IslandDashboardFeed(Dispatcher,IslandPreferences.Flag(layout,"notifications"),Published);
            hoverPoll=new DispatcherTimer(DispatcherPriority.Input,Dispatcher){Interval=TimeSpan.FromMilliseconds(150)};
            hoverPoll.Tick+=delegate{PollHover();};
            Loaded+=delegate{if(!closed)hoverPoll.Start();};
            Closed+=delegate{hoverPoll.Stop();StopDashFrames();feed.Dispose();};
        }

        void Published(IslandDashboardData data)
        {
            if(dashView==null || closed)return;
            dashView.Update(data);
            // New content (a notification, a longer title) while open: ease the shape to fit.
            if(dashShown && !dashAnimating && Math.Abs(dashView.PanelHeight+face.NeckExtra-dashH)>.5){dashResize=true;BeginDash(true);}
        }

        static long Milliseconds(){return Stopwatch.GetTimestamp()*1000/Stopwatch.Frequency;}

        void PollHover()
        {
            if(closed || source==null || dashView==null)return;
            NativePoint p;NativeRect win;
            if(!GetCursorPos(out p) || !GetWindowRect(source.Handle,out win))return;
            uint dpi=GetDpiForWindow(source.Handle);
            double s=dpi==0?1:dpi/96.0;
            var pill=PillRect(win,s);
            var trigger=IslandHoverZone.Trigger(pill,dashboard.Radius?dashboard.Reach*s:0,2*s);
            var point=new Point(p.X,p.Y);
            bool open=hover.IsOpen;
            bool inside=IslandHoverZone.Inside(point,trigger,PanelRect(win,s),open || DashboardVisible,6*s);
            bool pressed=(GetAsyncKeyState(0x01)&0x8000)!=0 || (GetAsyncKeyState(0x02)&0x8000)!=0;
            bool blocked=(inside || open) && FullscreenInFront();
            var before=hover.State;
            bool want=hover.Update(inside,blocked,pressed,Milliseconds());
            if(before==IslandHoverMachine.Phase.Closed && hover.State==IslandHoverMachine.Phase.Arming)feed.Prefetch();
            if(want && !dashShown)OpenDashboard();
            else if(!want && dashShown)CloseDashboard();
            // Sample quickly only near the island; elsewhere a slow poll costs next to nothing.
            bool near=hover.State!=IslandHoverMachine.Phase.Closed || DashboardVisible ||
                (Math.Abs(p.X-(trigger.Left+trigger.Right)/2)<trigger.Width/2+240*s && p.Y>=pill.Top-160*s && p.Y<pill.Bottom+160*s);
            var interval=TimeSpan.FromMilliseconds(near?30:150);
            if(hoverPoll.Interval!=interval)hoverPoll.Interval=interval;
        }

        Rect PillRect(NativeRect win,double s)
        {
            double cx=(win.Left+win.Right)/2.0,w=IslandFace.IdleWidth*s;
            if(anchor!=null){
                if(face.Neck>0)return new Rect(anchor.Left,anchor.Top,anchor.Right-anchor.Left,anchor.Bottom-anchor.Top);
                return new Rect(cx-w/2,anchor.Top,w,anchor.Bottom-anchor.Top);
            }
            return new Rect(cx-w/2,win.Top,w,Math.Max(face.RestHeight,IslandFace.IdleHeight)*s);
        }
        Rect PanelRect(NativeRect win,double s)
        {
            if(!DashboardVisible)return Rect.Empty;
            double cx=(win.Left+win.Right)/2.0,w=Math.Max(dashW,dashView.PanelWidth)*s,h=Math.Max(dashH,dashView.PanelHeight+face.NeckExtra)*s;
            double top=anchor!=null?Math.Min(anchor.Top,win.Top):win.Top;
            return new Rect(cx-w/2,top,w,win.Top+h-top);
        }

        static bool IsShellOrOverlayWindow(IntPtr w)
        {
            var name=new StringBuilder(64);GetClassName(w,name,64);
            var c=name.ToString();
            if(c=="Progman" || c=="WorkerW" || c=="Shell_TrayWnd" || c=="Shell_SecondaryTrayWnd" ||
               c=="DesktopStudio.Runtime.Tile.1" || c=="DesktopStudio.Runtime.Edge.1")return true;
            return (GetWindowLongPtr(w,-20).ToInt64() & 0x00000020L)!=0; // WS_EX_TRANSPARENT
        }
        static bool IsTitledMaximized(IntPtr w)
        {
            // A maximised window with a title bar is not fullscreen, even where it covers the screen.
            return IsZoomed(w) && (GetWindowLongPtr(w,-16).ToInt64() & 0x00C00000L)==0x00C00000L;
        }
        // A fullscreen game, video or presentation on the island's display: never open over it.
        bool FullscreenInFront()
        {
            if(source==null)return false;
            var islandMonitor=MonitorFromWindow(source.Handle,2);
            var info=new MonitorInfo{Size=Marshal.SizeOf(typeof(MonitorInfo))};
            if(!GetMonitorInfo(islandMonitor,ref info))return false;
            var front=GetForegroundWindow();
            int state;
            // SHQueryUserNotificationState is global across monitors; only apply it when the
            // foreground app is on this island's display.
            if(front!=IntPtr.Zero && front!=source.Handle && MonitorFromWindow(front,2)==islandMonitor &&
               !IsShellOrOverlayWindow(front) &&
               SHQueryUserNotificationState(out state)==0 && (state==3 || state==4 || (state==2 && !IsTitledMaximized(front))))
                return true;
            bool found=false;
            EnumWindows((w,l)=>{
                if(w==source.Handle || !IsWindowVisible(w) || IsIconic(w) || IsShellOrOverlayWindow(w) || IsTitledMaximized(w))return true;
                int cloaked;
                if(DwmGetWindowAttribute(w,14,out cloaked,4)==0 && cloaked!=0)return true;
                if(MonitorFromWindow(w,2)!=islandMonitor)return true;
                NativeRect r;
                if(GetWindowRect(w,out r) && r.Left<=info.Monitor.Left && r.Top<=info.Monitor.Top && r.Right>=info.Monitor.Right && r.Bottom>=info.Monitor.Bottom){
                    found=true;
                    return false;
                }
                return true;
            },IntPtr.Zero);
            return found;
        }

        void OpenDashboard()
        {
            if(dashView==null || closed)return;
            // Feedback in flight yields; an interrupted notification returns once the dashboard closes.
            hold.Stop();
            if(activeNotice!=null){pending.AddFirst(activeNotice);activeNotice=null;}
            levelShowing=false;
            StopFrames();
            feed.Start();
            if(!dashAnimating){dashView.Settled=false;dashView.Update(feed.Last??new IslandDashboardData());}
            dashView.Settled=true;
            dashView.Relayout();
            dashShown=true;dashResize=false;
            SetInteractive(true);
            dashView.Visibility=Visibility.Visible;
            BeginDash(true);
        }
        void CloseDashboard()
        {
            if(!dashShown)return;
            dashShown=false;dashResize=false;
            SetInteractive(false);
            BeginDash(false);
        }
        internal void ExpandDashboard()
        {
            if(dashView==null || closed)return;
            hover.Pin();
            if(!dashShown){feed.Prefetch();OpenDashboard();}
        }
        internal void CollapseDashboard(){hover.Close();CloseDashboard();}

        void BeginDash(bool opening)
        {
            // Start from wherever the shape is: the resting pill, level feedback, or a morph in flight.
            if(!dashAnimating && !dashResize){dashW=current.Width;dashH=current.Height;dashR=face.Radius;}
            fromW=dashW;fromH=dashH;fromR=dashR;
            if(opening){toW=dashView.OuterWidth(face);toH=dashView.PanelHeight+face.NeckExtra;toR=IslandDashboardSettings.PanelRadius(face.BaseRadius);}
            else {toW=IslandFace.IdleWidth;toH=face.RestHeight;toR=face.BaseRadius;}
            dashOpening=opening;dashStarted=Stopwatch.GetTimestamp();
            dashDuration=dashResize?.18:opening?.26:.2;
            if(!dashResize){face.SetIdle();}
            if(!SystemParameters.ClientAreaAnimation){ApplyDash(1);FinishDash();return;}
            ApplyDash(0);
            if(!dashAnimating){dashAnimating=true;CompositionTarget.Rendering+=DashFrame;}
        }
        void DashFrame(object sender,EventArgs args){AdvanceDash(Stopwatch.GetTimestamp());}
        void AdvanceDash(long now)
        {
            double t=Math.Min(1,Math.Max(0,(now-dashStarted)/(Stopwatch.Frequency*dashDuration)));
            ApplyDash(t);
            if(t>=1)FinishDash();
        }
        void ApplyDash(double t)
        {
            double e=dashOpening?IslandDashboardView.Spring(t):Ease(t);
            dashW=Blend(fromW,toW,e);dashH=Blend(fromH,toH,e);dashR=Blend(fromR,toR,e);
            face.SetRadius(dashR);
            face.SetFrame(dashW,dashH,0,0);
            current=new Frame(dashW,dashH,0,0);start=end=current;
            if(dashOpening){if(!dashResize)dashView.Reveal(t);}
            else dashView.Fade(1-t/.45);
            dashView.ClipTo(face,dashW,dashH);
            material.UpdateRegion();
        }
        void FinishDash()
        {
            StopDashFrames();
            if(dashOpening){dashResize=false;dashView.Reveal(1);return;}
            dashView.Visibility=Visibility.Hidden;dashView.Settled=false;
            feed.Stop();
            face.SetRadius(face.BaseRadius);
            face.SetIdle();
            current=start=end=Rest;
            material.UpdateRegion();
            if(pending.Count>0 && !closed){var next=pending.First.Value;pending.RemoveFirst();ShowNotice(next);}
        }
        void StopDashFrames()
        {
            if(dashAnimating){CompositionTarget.Rendering-=DashFrame;dashAnimating=false;}
        }
        // Lock, sleep or a reload: drop the dashboard without animating.
        void DropDashboard()
        {
            if(dashView==null)return;
            hover.Close();StopDashFrames();
            bool was=dashShown;dashShown=false;dashResize=false;
            if(was || dashView.Visibility==Visibility.Visible){
                SetInteractive(false);dashView.Visibility=Visibility.Hidden;feed.Stop();face.SetRadius(face.BaseRadius);
            }
        }

        void SetInteractive(bool on)
        {
            interactive=on;
            if(source==null)return;
            var hwnd=source.Handle;
            long ex=GetWindowLongPtr(hwnd,-20).ToInt64();
            ex=on?(ex & ~0x20L):(ex | 0x20L);  // WS_EX_TRANSPARENT only while collapsed
            SetWindowLongPtr(hwnd,-20,new IntPtr(ex));
        }

        void RunCommand(string command)
        {
            if(command=="toggle:dnd"){Launch("ms-settings:notifications");return;}
            if(command=="toggle:vpn"){Launch("ms-settings:network-vpn");return;}
            if(feed!=null && feed.Run(command))return;
            if(command=="toggle:wifi")Launch("ms-settings:network-wifi");
            else if(command=="toggle:bluetooth")Launch("ms-settings:bluetooth");
        }
        void Launch(string uri)
        {
            try{using(Process.Start(new ProcessStartInfo(uri){UseShellExecute=true})){}}catch(Exception){}
            CollapseDashboard();
        }

        delegate bool EnumWindowsProc(IntPtr hwnd,IntPtr lparam);
        [DllImport("user32.dll")]static extern bool EnumWindows(EnumWindowsProc proc,IntPtr lparam);
        [DllImport("user32.dll")]static extern bool IsWindowVisible(IntPtr hwnd);
        [DllImport("user32.dll")]static extern bool IsIconic(IntPtr hwnd);
        [DllImport("dwmapi.dll")]static extern int DwmGetWindowAttribute(IntPtr hwnd,int attr,out int value,int size);
        [DllImport("user32.dll")]static extern bool GetCursorPos(out NativePoint point);
        [DllImport("user32.dll")]static extern bool GetWindowRect(IntPtr hwnd,out NativeRect rect);
        [DllImport("user32.dll")]static extern uint GetDpiForWindow(IntPtr hwnd);
        [DllImport("user32.dll")]static extern short GetAsyncKeyState(int key);
        [DllImport("user32.dll")]static extern IntPtr GetForegroundWindow();
        [DllImport("user32.dll")]static extern bool IsZoomed(IntPtr hwnd);
        [DllImport("user32.dll",CharSet=CharSet.Unicode)]static extern int GetClassName(IntPtr hwnd,StringBuilder name,int count);
        [DllImport("shell32.dll")]static extern int SHQueryUserNotificationState(out int state);

        // Self-test hooks.
        internal IslandDashboardView DashboardView{get{return dashView;}}
        internal IslandHoverMachine Hover{get{return hover;}}
        internal IslandFace Face{get{return face;}}
        internal bool Interactive{get{return interactive;}}
        internal double DashWidth{get{return dashW;}}
        internal double DashHeight{get{return dashH;}}
        internal void FinishDashboardAnimation(){if(dashAnimating)AdvanceDash(dashStarted+(long)(Stopwatch.Frequency*dashDuration)+1);}
        internal void DashboardFrameAt(double t){ApplyDash(t);}
    }
}
