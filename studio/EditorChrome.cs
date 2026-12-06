using System;
using System.Runtime.InteropServices;
using System.Windows;
using System.Windows.Automation;
using System.Windows.Controls;
using System.Windows.Interop;
using System.Windows.Markup;
using System.Windows.Media;
using System.Windows.Shell;

namespace DesktopStudio
{
    // WPF's standard framed target blends semi-transparent brushes onto an opaque window.
    // A per-pixel window keeps the editor content opaque and lets DWM compose its background.
    internal static class EditorChrome
    {
        delegate IntPtr FrameProcedure(IntPtr hwnd,uint message,IntPtr wp,IntPtr lp,UIntPtr id,UIntPtr data);
        [DllImport("comctl32.dll")]static extern bool SetWindowSubclass(IntPtr hwnd,FrameProcedure callback,UIntPtr id,UIntPtr data);
        [DllImport("comctl32.dll")]static extern bool RemoveWindowSubclass(IntPtr hwnd,FrameProcedure callback,UIntPtr id);
        [DllImport("comctl32.dll")]static extern IntPtr DefSubclassProc(IntPtr hwnd,uint message,IntPtr wp,IntPtr lp);
        [StructLayout(LayoutKind.Sequential)]struct NativeRect{public int Left,Top,Right,Bottom;}
        [StructLayout(LayoutKind.Sequential)]struct MonitorInfo{public int Size;public NativeRect Monitor,Work;public uint Flags;}
        [StructLayout(LayoutKind.Sequential)]struct MinMaxInfo{public int ReservedX,ReservedY,MaxSizeX,MaxSizeY,MaxPositionX,MaxPositionY,MinTrackX,MinTrackY,MaxTrackX,MaxTrackY;}
        [DllImport("user32.dll")]static extern IntPtr MonitorFromWindow(IntPtr hwnd,uint flags);
        [DllImport("user32.dll")]static extern bool GetMonitorInfo(IntPtr monitor,ref MonitorInfo info);
        [DllImport("user32.dll")]static extern bool GetWindowRect(IntPtr hwnd,out NativeRect rect);
        [DllImport("user32.dll")]static extern bool SetWindowPos(IntPtr hwnd,IntPtr after,int x,int y,int width,int height,uint flags);
        [DllImport("user32.dll")]static extern bool IsZoomed(IntPtr hwnd);
        [DllImport("user32.dll")]static extern bool IsIconic(IntPtr hwnd);
        // A frameless window maximizes over the whole monitor; keep it inside the work area so the
        // caption buttons are not hidden under the top bar and the bottom row not under the dock.
        static void FitMaximizedToWorkArea(IntPtr hwnd,IntPtr lp)
        {
            var info=new MonitorInfo();info.Size=Marshal.SizeOf(typeof(MonitorInfo));
            if(!GetMonitorInfo(MonitorFromWindow(hwnd,2),ref info))return;
            var limits=(MinMaxInfo)Marshal.PtrToStructure(lp,typeof(MinMaxInfo));
            limits.MaxPositionX=info.Work.Left-info.Monitor.Left;limits.MaxPositionY=info.Work.Top-info.Monitor.Top;
            limits.MaxSizeX=info.Work.Right-info.Work.Left;limits.MaxSizeY=info.Work.Bottom-info.Work.Top;
            limits.MaxTrackX=Math.Max(limits.MaxTrackX,limits.MaxSizeX);limits.MaxTrackY=Math.Max(limits.MaxTrackY,limits.MaxSizeY);
            Marshal.StructureToPtr(limits,lp,false);
        }
        static void RefreshChrome(Window window)
        {
            var chrome=WindowChrome.GetWindowChrome(window);
            if(chrome==null)return;
            chrome.ResizeBorderThickness=SystemParameters.WindowResizeBorderThickness;
            chrome.CaptionHeight=HeaderHeight(window);
        }
        // The caption is the app header itself (Studio.xaml "Header"): brand, views, actions and the
        // MinimizeBtn / MaximizeBtn / CloseBtn buttons share one row, and its empty space drags the window.
        const string Frame=@"<ControlTemplate xmlns='http://schemas.microsoft.com/winfx/2006/xaml/presentation'
            xmlns:x='http://schemas.microsoft.com/winfx/2006/xaml' TargetType='Window'>
          <Border Background='{TemplateBinding Background}'>
            <AdornerDecorator><ContentPresenter/></AdornerDecorator>
          </Border>
        </ControlTemplate>";
        internal static double HeaderHeight(Window window)
        {
            var root=window.FindName("Root") as Grid;
            return root!=null && root.RowDefinitions.Count>0 && root.RowDefinitions[0].Height.IsAbsolute?root.RowDefinitions[0].Height.Value:56;
        }

        internal static Geometry Contour(Window window)
        {
            if(window.WindowState==WindowState.Minimized || window.ActualWidth<=0 || window.ActualHeight<=0)return null;
            var chrome=WindowChrome.GetWindowChrome(window);
            double radius=chrome!=null && window.WindowState==WindowState.Normal?chrome.CornerRadius.TopLeft:0;
            return new RectangleGeometry(new Rect(0,0,window.ActualWidth,window.ActualHeight),radius,radius);
        }
        internal static void Attach(Window window)
        {
            window.WindowStyle=WindowStyle.None;
            window.AllowsTransparency=true;
            window.Template=(ControlTemplate)XamlReader.Parse(Frame);
            window.ApplyTemplate();
            Func<string,Button> button=name=>window.FindName(name+"Btn") as Button;
            foreach(string name in new[]{"Minimize","Maximize","Close"}){
                var caption=button(name);if(caption==null)continue;
                string which=name;
                caption.Click+=delegate{
                    if(which=="Minimize")SystemCommands.MinimizeWindow(window);
                    else if(which=="Close")SystemCommands.CloseWindow(window);
                    else if(window.WindowState==WindowState.Maximized)SystemCommands.RestoreWindow(window);
                    else SystemCommands.MaximizeWindow(window);
                };
            }
            window.StateChanged+=delegate{
                bool full=window.WindowState==WindowState.Maximized;
                var maximize=button("Maximize");if(maximize==null)return;
                maximize.Content=full?"\uE923":"\uE922";
                AutomationProperties.SetName(maximize,full?"Restore":"Maximize");
            };
            bool refitting=false;
            Action<IntPtr> refitMaximized=hwnd=>{
                if(refitting || hwnd==IntPtr.Zero || !IsZoomed(hwnd) || IsIconic(hwnd))return;
                var info=new MonitorInfo();info.Size=Marshal.SizeOf(typeof(MonitorInfo));
                if(!GetMonitorInfo(MonitorFromWindow(hwnd,2),ref info))return;
                NativeRect current;
                if(!GetWindowRect(hwnd,out current))return;
                if(current.Left==info.Work.Left && current.Top==info.Work.Top &&
                   current.Right==info.Work.Right && current.Bottom==info.Work.Bottom)return;
                refitting=true;
                try{
                    SetWindowPos(hwnd,IntPtr.Zero,info.Work.Left,info.Work.Top,
                        Math.Max(1,info.Work.Right-info.Work.Left),Math.Max(1,info.Work.Bottom-info.Work.Top),0x0004|0x0010|0x0200);
                }finally{refitting=false;}
            };
            FrameProcedure hitTest=delegate(IntPtr hwnd,uint msg,IntPtr wp,IntPtr lp,UIntPtr id,UIntPtr data){
                // Check the maximize target before WPF's WindowChrome classifies caption buttons as HTCLIENT.
                if(msg==0x84){
                    var maximize=button("Maximize");
                    if(maximize!=null && maximize.IsVisible){
                        var point=maximize.PointFromScreen(new Point((short)(lp.ToInt64()&65535),(short)((lp.ToInt64()>>16)&65535)));
                        if(point.X>=0 && point.Y>=0 && point.X<maximize.ActualWidth && point.Y<maximize.ActualHeight)return new IntPtr(9);
                    }
                }
                // Reporting HTMAXBUTTON (for snap layouts) routes the click to the non-client area, so the
                // WPF button never sees it: press and release on the frame button toggle the window here.
                if(msg==0x24){
                    var result=DefSubclassProc(hwnd,msg,wp,lp);
                    FitMaximizedToWorkArea(hwnd,lp);
                    return result;
                }
                if(msg==0x02E0){ // WM_DPICHANGED
                    var result=DefSubclassProc(hwnd,msg,wp,lp);
                    RefreshChrome(window);
                    refitMaximized(hwnd);
                    window.Dispatcher.BeginInvoke((Action)delegate{RefreshChrome(window);refitMaximized(hwnd);},System.Windows.Threading.DispatcherPriority.Send);
                    return result;
                }
                if(msg==0x0047){ // WM_WINDOWPOSCHANGED
                    var result=DefSubclassProc(hwnd,msg,wp,lp);
                    refitMaximized(hwnd);
                    return result;
                }
                if((msg==0xA1 || msg==0xA3) && wp.ToInt64()==9)return IntPtr.Zero;
                if(msg==0xA2 && wp.ToInt64()==9){
                    if(window.WindowState==WindowState.Maximized)SystemCommands.RestoreWindow(window);
                    else SystemCommands.MaximizeWindow(window);
                    return IntPtr.Zero;
                }
                return DefSubclassProc(hwnd,msg,wp,lp);
            };
            window.DpiChanged+=delegate{RefreshChrome(window);};
            IntPtr handle=IntPtr.Zero;
            window.SourceInitialized+=delegate{handle=new WindowInteropHelper(window).Handle;SetWindowSubclass(handle,hitTest,new UIntPtr(1),UIntPtr.Zero);};
            window.Closed+=delegate{if(handle!=IntPtr.Zero)RemoveWindowSubclass(handle,hitTest,new UIntPtr(1));};
            WindowChrome.SetWindowChrome(window,new WindowChrome{
                CaptionHeight=HeaderHeight(window),CornerRadius=new CornerRadius(8),GlassFrameThickness=new Thickness(0),
                ResizeBorderThickness=SystemParameters.WindowResizeBorderThickness,UseAeroCaptionButtons=false});
        }
    }
}
