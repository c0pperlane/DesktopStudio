using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.Runtime.InteropServices;
using System.Windows;
using System.Windows.Interop;
using System.Windows.Media;
using System.Windows.Media.Imaging;
using System.Windows.Threading;
using Microsoft.Win32;
using Json=System.Collections.Generic.Dictionary<string,object>;

namespace DesktopStudio.Panels
{
    internal sealed partial class IslandWindow : Window
    {
        sealed class Notice
        {
            internal readonly string App,Title,Body;
            internal Notice(string app,string title,string body){App=app;Title=title;Body=body;}
        }
        struct Frame
        {
            internal double Width,Height,Level,Reveal;
            internal Frame(double width,double height,double level,double reveal)
            {Width=width;Height=height;Level=level;Reveal=reveal;}
            internal static Frame Rest {get{return new Frame(IslandFace.IdleWidth,IslandFace.IdleHeight,0,0);}}
        }
        readonly IslandFace face;
        readonly SurfaceMaterial material;
        readonly DispatcherTimer hold;
        readonly LinkedList<Notice> pending=new LinkedList<Notice>();
        Notice activeNotice;
        bool levelShowing,lastBrightness,lastMuted,closed,animating,positionQueued;
        Frame current=Frame.Rest, start=Frame.Rest, end=Frame.Rest;
        long started;
        double duration;
        HwndSource source;

        readonly IslandAnchor anchor;
        readonly string targetMonitor;
        Frame Rest {get{return new Frame(IslandFace.IdleWidth,face.RestHeight,0,0);}}
        internal IslandWindow(Json layout):this(layout,null,null){}
        internal IslandWindow(Json layout,IslandAnchor bar):this(layout,bar,null){}
        internal IslandWindow(Json layout,IslandAnchor bar,string monitor)
        {
            anchor=bar;
            targetMonitor=monitor;
            Title="Desktop Studio Dynamic Island";
            WindowStyle=WindowStyle.None;ResizeMode=ResizeMode.NoResize;
            AllowsTransparency=true;Background=Brushes.Transparent;
            ShowActivated=false;ShowInTaskbar=false;Focusable=false;Topmost=true;
            WindowStartupLocation=WindowStartupLocation.Manual;Left=0;Top=0;
            Width=IslandFace.NoticeWidth;Height=IslandFace.NoticeHeight;
            face=anchor==null?new IslandFace(layout):new IslandFace(layout,anchor.Fill,anchor.Opacity);Content=face;
            var theme=PanelPreferences.Child(layout,"theme");
            if(anchor!=null){
                // Match the bar's material so the island reads as part of it.
                theme=new Json(theme);theme["backgroundOpacity"]=anchor.Opacity;theme["backdropBlur"]=anchor.Blur;
            }
            current=start=end=Rest;
            material=new SurfaceMaterial(this,face.WindowContour,delegate{material.Configure(theme);face.InvalidateVisual();});
            material.Configure(theme);
            hold=new DispatcherTimer(DispatcherPriority.Normal,Dispatcher);
            hold.Tick+=delegate{FinishHold();};
            SourceInitialized+=delegate{
                var hwnd=new WindowInteropHelper(this).Handle;
                source=HwndSource.FromHwnd(hwnd);source.AddHook(WindowMessage);
                var ex=GetWindowLongPtr(hwnd,-20).ToInt64();
                SetWindowLongPtr(hwnd,-20,new IntPtr((ex | 0x08000000 | 0x00000080 | 0x00000020) & ~0x00040000L));
                SystemEvents.DisplaySettingsChanged+=DisplayChanged;
                PositionWindow();
            };
            SetupDashboard(layout);
            Closed+=delegate{
                closed=true;hold.Stop();StopFrames();pending.Clear();activeNotice=null;
                if(source!=null){SystemEvents.DisplaySettingsChanged-=DisplayChanged;source.RemoveHook(WindowMessage);source=null;}
            };
        }
        void DisplayChanged(object sender,EventArgs args)
        {
            if(!Dispatcher.HasShutdownStarted)Dispatcher.BeginInvoke((Action)QueuePosition);
        }
        void QueuePosition()
        {
            if(closed || positionQueued)return;
            positionQueued=true;
            Dispatcher.BeginInvoke((Action)delegate{positionQueued=false;if(!closed)PositionWindow();},DispatcherPriority.Loaded);
        }
        internal struct MonitorEntry { internal IntPtr Handle; internal string Device; internal bool Primary; internal NativeRect Bounds; }
        internal static List<MonitorEntry> ConnectedMonitors()
        {
            var list=new List<MonitorEntry>();
            EnumDisplayMonitors(IntPtr.Zero,IntPtr.Zero,(IntPtr m,IntPtr dc,ref NativeRect r,IntPtr data)=>{
                var info=new MonitorInfoEx{Size=Marshal.SizeOf(typeof(MonitorInfoEx))};
                if(GetMonitorInfoEx(m,ref info))
                    list.Add(new MonitorEntry{Handle=m,Device=info.Device??"",Primary=(info.Flags&1)!=0,Bounds=info.Monitor});
                return true;
            },IntPtr.Zero);
            list.Sort((a,b)=>a.Primary!=b.Primary?(a.Primary?-1:1):String.Compare(a.Device,b.Device,StringComparison.Ordinal));
            return list;
        }
        internal static IntPtr ResolveMonitor(string spec)
        {
            if(String.IsNullOrWhiteSpace(spec) || String.Equals(spec,"primary",StringComparison.OrdinalIgnoreCase))
                return MonitorFromWindow(IntPtr.Zero,1);
            var list=ConnectedMonitors();
            int index;
            if(Int32.TryParse(spec,out index) && index>=0 && index<list.Count)
                return list[index].Handle;
            foreach(var m in list)
                if(String.Equals(m.Device,spec,StringComparison.OrdinalIgnoreCase))return m.Handle;
            return MonitorFromWindow(IntPtr.Zero,1);
        }
        internal static string MonitorDeviceAt(int x,int y)
        {
            var m=MonitorFromPoint(new NativePoint{X=x,Y=y},2);
            var info=new MonitorInfoEx{Size=Marshal.SizeOf(typeof(MonitorInfoEx))};
            return GetMonitorInfoEx(m,ref info)?info.Device:null;
        }
        void PositionWindow()
        {
            if(source==null)return;
            var monitor=ResolveMonitor(targetMonitor);
            if(anchor!=null){
                // Hang from the bar's lower edge, covering its bottom border so no seam shows.
                var bar=MonitorFromPoint(new NativePoint{X=(anchor.Left+anchor.Right)/2,Y=(anchor.Top+anchor.Bottom)/2},2);
                if(String.IsNullOrEmpty(targetMonitor) || String.Equals(targetMonitor,"primary",StringComparison.OrdinalIgnoreCase) || bar==monitor){
                    uint ax,ay;
                    if(GetDpiForMonitor(bar,0,out ax,out ay)!=0 || ax==0 || ay==0){ax=ay=96;}
                    double sx=ax/96.0,sy=ay/96.0;
                    // An item narrower than the island (such as a centred date) is joined through a neck
                    // as wide as the item's flat lower edge; a full-width bar keeps the straight attachment.
                    double itemWidth=(anchor.Right-anchor.Left)/sx,itemHeight=(anchor.Bottom-anchor.Top)/sy;
                    double flat=itemWidth-2*Math.Min(face.Radius,itemHeight/2);
                    face.Neck=itemWidth<IslandFace.NoticeWidth && flat>8?flat:0;
                    Width=SurfaceWidth;Height=SurfaceHeight+face.NeckExtra;
                    int pw=(int)Math.Round(Width*sx),ph=(int)Math.Round(Height*sy),overlap=Math.Max(1,(int)Math.Round(1.5*sy));
                    SetWindowPos(source.Handle,new IntPtr(-1),(anchor.Left+anchor.Right-pw)/2,anchor.Bottom-overlap,pw,ph,0x0010);
                    return;
                }
            }
            face.Neck=0;
            var info=new MonitorInfo{Size=Marshal.SizeOf(typeof(MonitorInfo))};
            if(!GetMonitorInfo(monitor,ref info))return;
            uint dx,dy;
            if(GetDpiForMonitor(monitor,0,out dx,out dy)!=0 || dx==0 || dy==0){dx=dy=96;}
            int span=info.Monitor.Right-info.Monitor.Left,depth=info.Monitor.Bottom-info.Monitor.Top;
            double scaleX=dx/96.0,scaleY=dy/96.0;
            Width=Math.Min(SurfaceWidth,span/scaleX);Height=Math.Min(SurfaceHeight,depth/scaleY);
            int width=(int)Math.Round(Width*scaleX),height=(int)Math.Round(Height*scaleY);
            SetWindowPos(source.Handle,new IntPtr(-1),info.Monitor.Left+(span-width)/2,info.Monitor.Top,width,height,0x0010);
        }
        IntPtr WindowMessage(IntPtr hwnd,int msg,IntPtr wparam,IntPtr lparam,ref bool handled)
        {
            if(msg==0x0084 && !interactive){handled=true;return new IntPtr(-1);} // HTTRANSPARENT unless the dashboard is open
            if(msg==0x0021){handled=true;return new IntPtr(3);} // MA_NOACTIVATE
            if(msg==0x02E0 || msg==0x007E)QueuePosition();
            return IntPtr.Zero;
        }
        [StructLayout(LayoutKind.Sequential)]internal struct NativeRect{internal int Left,Top,Right,Bottom;}
        [StructLayout(LayoutKind.Sequential)]struct MonitorInfo{internal int Size;internal NativeRect Monitor,Work;internal uint Flags;}
        [StructLayout(LayoutKind.Sequential,CharSet=CharSet.Unicode)]struct MonitorInfoEx{internal int Size;internal NativeRect Monitor,Work;internal uint Flags;[MarshalAs(UnmanagedType.ByValTStr,SizeConst=32)]internal string Device;}
        delegate bool EnumMonitorsProc(IntPtr monitor,IntPtr dc,ref NativeRect area,IntPtr data);
        [DllImport("user32.dll")]static extern bool EnumDisplayMonitors(IntPtr dc,IntPtr clip,EnumMonitorsProc proc,IntPtr data);
        [DllImport("user32.dll",EntryPoint="GetWindowLongPtrW")]static extern IntPtr GetWindowLongPtr(IntPtr hwnd,int index);
        [DllImport("user32.dll",EntryPoint="SetWindowLongPtrW")]static extern IntPtr SetWindowLongPtr(IntPtr hwnd,int index,IntPtr value);
        [DllImport("user32.dll")]static extern IntPtr MonitorFromWindow(IntPtr hwnd,uint flags);
        [StructLayout(LayoutKind.Sequential)]struct NativePoint{internal int X,Y;}
        [DllImport("user32.dll")]static extern IntPtr MonitorFromPoint(NativePoint point,uint flags);
        [DllImport("user32.dll",CharSet=CharSet.Unicode)]static extern bool GetMonitorInfo(IntPtr monitor,ref MonitorInfo info);
        [DllImport("user32.dll",EntryPoint="GetMonitorInfoW",CharSet=CharSet.Unicode)]static extern bool GetMonitorInfoEx(IntPtr monitor,ref MonitorInfoEx info);
        [DllImport("shcore.dll")]static extern int GetDpiForMonitor(IntPtr monitor,int mode,out uint dx,out uint dy);
        [DllImport("user32.dll")]static extern bool SetWindowPos(IntPtr hwnd,IntPtr after,int x,int y,int width,int height,uint flags);

        // Screen readers: the island is a polite live region named after what it shows. Each volume,
        // brightness or notification change updates the name, raises LiveRegionChanged and, where the
        // framework has it (4.8), a UIA notification, so Narrator and NVDA read it without focus moving.
        internal string Announcement{get;private set;}
        internal int Announced{get;private set;}
        internal static string DescribeLevel(bool brightness,int percent,bool muted)
        {
            int value=Math.Max(0,Math.Min(100,percent));
            return brightness?"Brightness "+value+"%":muted?"Volume muted":"Volume "+value+"%";
        }
        internal static string DescribeNotice(string app,string title,string body)
        {
            var parts=new List<string>();
            foreach(var part in new[]{app,title,body}){
                var text=(part??"").Trim();
                if(text.Length>0 && !parts.Contains(text))parts.Add(text.TrimEnd('.'));
            }
            return parts.Count==0?"Notification":"Notification from "+String.Join(". ",parts.ToArray())+".";
        }
        protected override System.Windows.Automation.Peers.AutomationPeer OnCreateAutomationPeer(){return new IslandPeer(this);}
        // With the hover dashboard on, the island also offers Expand/Collapse, so a screen reader or
        // other UI Automation client can open it without a pointer.
        sealed class IslandPeer:System.Windows.Automation.Peers.WindowAutomationPeer,System.Windows.Automation.Provider.IExpandCollapseProvider
        {
            readonly IslandWindow owner;
            internal IslandPeer(IslandWindow window):base(window){owner=window;}
            public override object GetPattern(System.Windows.Automation.Peers.PatternInterface pattern)
            {
                if(pattern==System.Windows.Automation.Peers.PatternInterface.ExpandCollapse && owner.DashboardEnabled)return this;
                return base.GetPattern(pattern);
            }
            public void Expand(){owner.ExpandDashboard();}
            public void Collapse(){owner.CollapseDashboard();}
            public System.Windows.Automation.ExpandCollapseState ExpandCollapseState{
                get{return owner.DashboardShown?System.Windows.Automation.ExpandCollapseState.Expanded:System.Windows.Automation.ExpandCollapseState.Collapsed;}}
            protected override string GetHelpTextCore(){return owner.DashboardEnabled?"Point at the island or expand it to show the dashboard.":base.GetHelpTextCore();}
            protected override string GetNameCore(){return String.IsNullOrEmpty(owner.Announcement)?"Dynamic Island":owner.Announcement;}
            protected override System.Windows.Automation.Peers.AutomationControlType GetAutomationControlTypeCore(){return System.Windows.Automation.Peers.AutomationControlType.StatusBar;}
            protected override string GetClassNameCore(){return "DesktopStudio.DynamicIsland";}
        }
        void Announce(string text,bool important)
        {
            Announcement=text;
            System.Windows.Automation.AutomationProperties.SetName(this,text);
            System.Windows.Automation.AutomationProperties.SetLiveSetting(this,important?System.Windows.Automation.AutomationLiveSetting.Assertive:System.Windows.Automation.AutomationLiveSetting.Polite);
            Announced++;
            try{
                var peer=System.Windows.Automation.Peers.UIElementAutomationPeer.FromElement(this)??System.Windows.Automation.Peers.UIElementAutomationPeer.CreatePeerForElement(this);
                if(peer==null)return;
                peer.RaiseAutomationEvent(System.Windows.Automation.Peers.AutomationEvents.LiveRegionChanged);
                peer.RaiseNotificationEvent(System.Windows.Automation.AutomationNotificationKind.Other,
                    important?System.Windows.Automation.AutomationNotificationProcessing.ImportantAll:System.Windows.Automation.AutomationNotificationProcessing.MostRecent,
                    text,important?"DesktopStudio.Island.Notice":"DesktopStudio.Island.Level");
            }catch(Exception){} // no UI Automation client or an older framework: the name still carries the state
        }
        internal void PresentLevel(bool brightness,int percent,bool muted)
        {
            if(closed)return;
            Announce(DescribeLevel(brightness,percent,muted),false);
            if(DashboardVisible)return; // the open dashboard keeps its shape; the change is still announced
            if(activeNotice!=null){pending.AddFirst(activeNotice);activeNotice=null;}
            bool first=!levelShowing || brightness!=lastBrightness || (!brightness && muted!=lastMuted);
            levelShowing=true;lastBrightness=brightness;lastMuted=muted;
            CaptureFrame();
            if(first)face.CaptureOutgoing();
            face.SetLevel(brightness,percent,muted);
            Transition(new Frame(IslandFace.LevelWidth,IslandFace.LevelHeight+face.NeckExtra,face.Level,1),first);
            StartHold(1450);
        }
        internal void PresentNotification(string app,string title,string body)
        {
            if(closed)return;
            var note=new Notice(app,title,body);
            if(levelShowing || activeNotice!=null || DashboardVisible){
                // Retain recent arrivals during a burst; the full history remains in Windows.
                if(pending.Count>=32)pending.RemoveFirst();
                pending.AddLast(note);
            }else ShowNotice(note);
        }
        void ShowNotice(Notice n)
        {
            activeNotice=n;
            Announce(DescribeNotice(n.App,n.Title,n.Body),true);
            CaptureFrame();
            face.CaptureOutgoing();
            face.SetNotification(n.App,n.Title,n.Body);
            Transition(new Frame(IslandFace.NoticeWidth,IslandFace.NoticeHeight+face.NeckExtra,0,1),true);
            StartHold(4000);
        }
        void StartHold(int milliseconds)
        {
            hold.Stop();hold.Interval=TimeSpan.FromMilliseconds(milliseconds);hold.Start();
        }
        void FinishHold()
        {
            hold.Stop();levelShowing=false;activeNotice=null;
            if(pending.Count>0){
                var next=pending.First.Value;pending.RemoveFirst();ShowNotice(next);
            }else {CaptureFrame();face.ForgetOutgoing();Transition(Rest,false);}
        }
        internal void ClearFeedback()
        {
            hold.Stop();pending.Clear();levelShowing=false;activeNotice=null;StopFrames();DropDashboard();
            start=end=current=Rest;face.SetIdle();material.UpdateRegion();
        }
        static double Blend(double a,double b,double t){return a+(b-a)*t;}
        static double Ease(double t){return 1-(1-t)*(1-t)*(1-t);}
        void CaptureFrame(){if(animating)Advance(Stopwatch.GetTimestamp());}
        void Transition(Frame target,bool newMessage)
        {
            start=current;end=target;
            if(newMessage){
                if(source!=null)SetWindowPos(source.Handle,new IntPtr(-1),0,0,0,0,0x0013);
                start.Reveal=0;
            }
            duration=target.Reveal==0?.19:.25;started=Stopwatch.GetTimestamp();
            if(!SystemParameters.ClientAreaAnimation || (!newMessage && start.Width==end.Width && start.Height==end.Height && start.Level==end.Level && start.Reveal==end.Reveal)){
                Apply(end);StopFrames();return;
            }
            Apply(start);
            if(!animating){animating=true;CompositionTarget.Rendering+=RenderFrame;}
        }
        void RenderFrame(object sender,EventArgs args){Advance(Stopwatch.GetTimestamp());}
        void Advance(long now)
        {
            double t=Math.Min(1,Math.Max(0,(now-started)/(Stopwatch.Frequency*duration)));
            if(t>=1 || !SystemParameters.ClientAreaAnimation){Apply(end);StopFrames();return;}
            double eased=Ease(t);
            Apply(new Frame(Blend(start.Width,end.Width,eased),Blend(start.Height,end.Height,eased),
                Blend(start.Level,end.Level,eased),Blend(start.Reveal,end.Reveal,eased)));
        }
        void Apply(Frame next)
        {
            current=next;
            if(next.Reveal>=1)face.ForgetOutgoing();
            if(next.Reveal==0 && next.Height==face.RestHeight && end.Reveal==0)face.SetIdle();
            else face.SetFrame(next.Width,next.Height,next.Level,next.Reveal);
            material.UpdateRegion();
        }
        void StopFrames()
        {
            if(animating){CompositionTarget.Rendering-=RenderFrame;animating=false;}
        }

        static byte[] TestPixels(IslandFace sample)
        {
            var size=new Size(392,96);sample.Measure(size);sample.Arrange(new Rect(size));sample.UpdateLayout();
            var image=new RenderTargetBitmap(392,96,96,96,PixelFormats.Pbgra32);image.Render(sample);
            var pixels=new byte[392*96*4];image.CopyPixels(pixels,392*4,0);return pixels;
        }
        internal static void Test()
        {
            var layout=new Json{{"theme",new Json{{"panel","#202020"},{"border","#A0A0A0"}}}};
            var island=new IslandWindow(layout);
            try{
                if(island.animating || island.hold.IsEnabled || island.face.FaceHeight!=10)throw new Exception("Idle island subscribes to a timer.");
                island.PresentNotification("Calendar","Design review","Studio 2");
                island.Advance(island.started+Stopwatch.Frequency);
                byte[] previous=TestPixels(island.face);
                island.PresentLevel(false,75,false);
                if(SystemParameters.ClientAreaAnimation){
                    byte[] first=TestPixels(island.face);int differences=0;
                    for(int p=0;p<first.Length;p++)if(Math.Abs((int)previous[p]-first[p])>3)differences++;
                    if(differences>40 || island.current.Height!=IslandFace.NoticeHeight)
                        throw new Exception("Interrupting a notification jumped its artwork or outline.");
                }
                island.PresentLevel(false,68,false);
                island.PresentNotification("Notes","Saved","All changes synced.");
                if(island.pending.Count!=2 || island.end.Level!=.68)throw new Exception("Island lost a notification during level feedback.");
                island.FinishHold();
                if(island.activeNotice.Title!="Design review")throw new Exception("Island lost an interrupted notification.");
                island.FinishHold();
                if(island.activeNotice.Title!="Saved")throw new Exception("Island notification order changed.");
                island.FinishHold();island.Advance(island.started+Stopwatch.Frequency);
                if(island.animating || island.hold.IsEnabled || island.face.FaceWidth!=IslandFace.IdleWidth)throw new Exception("Island remained active after collapse.");
                // Screen readers hear each change: the island's UIA name follows it and announcements are raised.
                int before=island.Announced;
                island.PresentLevel(true,70,false);
                var peer=System.Windows.Automation.Peers.UIElementAutomationPeer.CreatePeerForElement(island);
                if(island.Announced!=before+1 || island.Announcement!="Brightness 70%" || peer==null || peer.GetName()!="Brightness 70%" ||
                   peer.GetAutomationControlType()!=System.Windows.Automation.Peers.AutomationControlType.StatusBar ||
                   System.Windows.Automation.AutomationProperties.GetLiveSetting(island)!=System.Windows.Automation.AutomationLiveSetting.Polite)
                    throw new Exception("Island level changes must be announced to screen readers.");
                if(DescribeLevel(false,40,true)!="Volume muted" || DescribeLevel(false,40,false)!="Volume 40%" ||
                   DescribeNotice("Calendar","Design review","Studio 2")!="Notification from Calendar. Design review. Studio 2." || DescribeNotice(null,"","")!="Notification")
                    throw new Exception("Island announcements are worded wrongly.");
                island.ClearFeedback();island.PresentNotification("Mail","New message","Hello.");
                if(island.Announcement!="Notification from Mail. New message. Hello." ||
                   System.Windows.Automation.AutomationProperties.GetLiveSetting(island)!=System.Windows.Automation.AutomationLiveSetting.Assertive)
                    throw new Exception("Island notifications must be announced to screen readers.");
                island.PresentLevel(true,100,false);island.ClearFeedback();
                if(island.hold.IsEnabled || island.animating || island.pending.Count!=0)throw new Exception("Island feedback was not reset.");
                var shape=EdgeShape.Contour("top","melt",264,66,22,0);
                if(!shape.FillContains(new Point(6,.5)) || shape.FillContains(new Point(6,10)) || !shape.FillContains(new Point(132,65)))
                    throw new Exception("Island did not use top Melt shoulders.");
                var face=island.face;face.SetLevel(false,68,false);byte[] pixels=TestPixels(face);
                if(pixels[(50*392+196)*4+3]==0 || pixels[(80*392+196)*4+3]!=0)throw new Exception("Island level artwork did not render at its expanded size.");
            }finally{island.Close();}
            if(IslandAnchor.From("10,0,5,40","161616","35","1")!=null || IslandAnchor.From("0,0,800,40","nothex","35","1")!=null ||
               IslandAnchor.From("0,0,800,40","161616","250","0").Opacity!=100)
                throw new Exception("Island anchors must be validated.");
            var merged=new IslandWindow(layout,IslandAnchor.From("100,0,900,40","161616","35","1"));
            try{
                if(!merged.face.Merged || merged.face.FaceHeight!=0 || merged.current.Height!=0)throw new Exception("A merged island must rest inside the bar.");
                merged.PresentLevel(false,50,false);merged.Advance(merged.started+Stopwatch.Frequency);
                if(merged.current.Height!=IslandFace.LevelHeight)throw new Exception("A merged island must grow out of the bar.");
                merged.FinishHold();merged.Advance(merged.started+Stopwatch.Frequency);
                if(merged.face.FaceHeight!=0 || merged.animating)throw new Exception("A merged island must return into the bar.");
            }finally{merged.Close();}
            // Hanging from a narrow centred item: a neck as wide as the item's flat edge, fillets, then the body.
            var hung=new IslandWindow(layout,IslandAnchor.From("1214,0,1346,36","161616","100","0"));
            try{
                var face=hung.face;face.Neck=96;face.SetLevel(false,40,false);
                if(!face.Necked(IslandFace.LevelWidth,IslandFace.LevelHeight+face.NeckExtra))throw new Exception("A narrow item must hang the island from a neck.");
                face.SetFrame(IslandFace.NoticeWidth,IslandFace.NoticeHeight,0,0);
                byte[] pixels=TestPixels(face);
                // Top row: filled across the neck at the centre, clear beside it above the body.
                if(pixels[(1*392+196)*4+3]==0 || pixels[(1*392+60)*4+3]!=0 || pixels[(40*392+60)*4+3]==0)
                    throw new Exception("The island neck did not join the item above.");
            }finally{hung.Close();}
            var mons=ConnectedMonitors();
            if(mons.Count==0 || ResolveMonitor("primary")==IntPtr.Zero || ResolveMonitor("0")!=mons[0].Handle || ResolveMonitor(mons[0].Device)!=mons[0].Handle)
                throw new Exception("Dynamic island monitor resolution failed.");
        }
    }
}
