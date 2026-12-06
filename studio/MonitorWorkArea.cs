using System;
using System.Drawing;
using System.Runtime.InteropServices;
using System.Windows.Forms;

namespace DesktopStudio
{
    [Flags] internal enum MonitorSides { None=0,Left=1,Top=2,Right=4,Bottom=8,All=15 }
    internal struct MonitorContact
    {
        internal MonitorSides Available,AutoHideStrip,ReplacedNativeEdge;
        internal int NativeTaskbarPixels;
        internal System.Windows.Thickness Reveal;
    }

    internal struct PreviewDisplayAreas
    {
        internal readonly System.Windows.Rect Screen, Bars, Work;
        internal readonly Rectangle WorkPixels;
        internal PreviewDisplayAreas(Rectangle monitor,Rectangle beforeStudio,Rectangle workingArea,uint dpiX,uint dpiY)
        {
            Screen=Relative(monitor,monitor,dpiX,dpiY);
            Bars=Relative(beforeStudio,monitor,dpiX,dpiY);
            Work=Relative(workingArea,monitor,dpiX,dpiY);
            WorkPixels=workingArea;
        }
        static System.Windows.Rect Relative(Rectangle area,Rectangle monitor,uint dpiX,uint dpiY)
        {
            return new System.Windows.Rect((area.Left-monitor.Left)*96.0/dpiX,(area.Top-monitor.Top)*96.0/dpiY,
                area.Width*96.0/dpiX,area.Height*96.0/dpiY);
        }
    }

    internal static class MonitorWorkArea
    {
        const string EdgeWindowClass = "DesktopStudio.Runtime.Edge.1";

        [DllImport("user32.dll", CharSet=CharSet.Unicode)]
        static extern IntPtr FindWindowEx(IntPtr parent, IntPtr after, string className, string title);

        [DllImport("user32.dll", CharSet=CharSet.Unicode)]
        static extern IntPtr GetProp(IntPtr window, string property);
        [DllImport("user32.dll")] static extern bool GetWindowRect(IntPtr window,out NativeRect rect);
        [DllImport("user32.dll")] static extern uint GetDpiForWindow(IntPtr window);
        [StructLayout(LayoutKind.Sequential)] struct NativeRect { public int Left,Top,Right,Bottom; }

        [StructLayout(LayoutKind.Sequential)]
        struct AppBar
        {
            public uint Size;public IntPtr Window;public uint Callback,Edge;
            public int Left,Top,Right,Bottom;public IntPtr Param;
        }
        [DllImport("shell32.dll")] static extern UIntPtr SHAppBarMessage(uint message,ref AppBar bar);

        internal static int NativeBarThickness(Rectangle rect,Rectangle monitor,MonitorSides edge)
        {
            bool side=edge==MonitorSides.Left || edge==MonitorSides.Right;
            int depth=side?rect.Width:rect.Height,length=side?rect.Height:rect.Width;
            return depth>2 && depth<=(side?monitor.Width:monitor.Height)/2 && length>=(side?monitor.Height:monitor.Width)/2?depth:0;
        }
        static MonitorSides TraySide(Rectangle rect,Rectangle monitor)
        {
            if(rect.Width>=rect.Height)
                return Math.Abs(rect.Top-monitor.Top)<Math.Abs(rect.Bottom-monitor.Bottom)?MonitorSides.Top:MonitorSides.Bottom;
            return Math.Abs(rect.Left-monitor.Left)<Math.Abs(rect.Right-monitor.Right)?MonitorSides.Left:MonitorSides.Right;
        }
        internal static MonitorContact Contact(Screen screen,Rectangle work,uint dpi=96)
        {
            var bounds=screen.Bounds;
            var hidden=MonitorSides.None;
            var bar=new AppBar{Size=(uint)Marshal.SizeOf(typeof(AppBar))};
            var owners=new IntPtr[4];
            for(uint i=0;i<4;i++){
                bar.Edge=i;bar.Left=bounds.Left;bar.Top=bounds.Top;bar.Right=bounds.Right;bar.Bottom=bounds.Bottom;
                owners[i]=(IntPtr)unchecked((long)SHAppBarMessage(11,ref bar).ToUInt64()); // ABM_GETAUTOHIDEBAREX
                if(owners[i]!=IntPtr.Zero)hidden|=(MonitorSides)(1<<(int)i);
            }
            var edge=MonitorSides.None;
            int pixels=0;
            IntPtr primary=FindWindowEx(IntPtr.Zero,IntPtr.Zero,"Shell_TrayWnd",null);
            IntPtr tray=IntPtr.Zero;
            if(screen.Primary){
                tray=primary;
                bool autoHide=(SHAppBarMessage(4,ref bar).ToUInt64()&1)!=0;
                if(SHAppBarMessage(5,ref bar)!=UIntPtr.Zero && bar.Edge<4){
                    edge=(MonitorSides)(1<<(int)bar.Edge);
                    pixels=NativeBarThickness(Rectangle.FromLTRB(bar.Left,bar.Top,bar.Right,bar.Bottom),bounds,edge);
                    if(autoHide)hidden|=edge;
                }
            }else{
                IntPtr next=IntPtr.Zero;
                while((next=FindWindowEx(IntPtr.Zero,next,"Shell_SecondaryTrayWnd",null))!=IntPtr.Zero){
                    if(Array.IndexOf(owners,next)>=0){tray=next;break;}
                    if(String.Equals(Screen.FromHandle(next).DeviceName,screen.DeviceName,StringComparison.OrdinalIgnoreCase))tray=next;
                }
            }
            NativeRect raw;
            if(tray!=IntPtr.Zero && GetWindowRect(tray,out raw)){
                var rect=Rectangle.FromLTRB(raw.Left,raw.Top,raw.Right,raw.Bottom);
                if(edge==MonitorSides.None)edge=TraySide(rect,bounds);
                if(pixels==0)pixels=NativeBarThickness(rect,bounds,edge);
            }
            var replaced=MonitorSides.None;
            if(edge!=MonitorSides.None && tray!=IntPtr.Zero && GetProp(tray,"DesktopStudio.NativeTaskbar.Owner.1")!=IntPtr.Zero){
                int gap=edge==MonitorSides.Left?work.Left-bounds.Left:edge==MonitorSides.Top?work.Top-bounds.Top:
                    edge==MonitorSides.Right?bounds.Right-work.Right:bounds.Bottom-work.Bottom;
                if(gap==0 || ((hidden&edge)!=0?gap>0 && gap<=2:gap==pixels))replaced=edge;
                hidden&=~edge;
            }
            if(!screen.Primary && pixels==0 && primary!=IntPtr.Zero){
                uint sourceDpi=GetDpiForWindow(primary);
                var reference=Screen.PrimaryScreen;
                if(sourceDpi!=0 && reference!=null){
                    int primaryDepth=Contact(reference,reference.WorkingArea,sourceDpi).NativeTaskbarPixels;
                    pixels=(int)Math.Round(primaryDepth*(double)dpi/sourceDpi,MidpointRounding.AwayFromZero);
                }
            }
            var result=Contact(bounds,work,hidden);
            result.NativeTaskbarPixels=pixels;result.ReplacedNativeEdge=replaced;
            return result;
        }

        internal static MonitorContact Contact(Rectangle bounds,Rectangle work,MonitorSides hidden)
        {
            var result=new MonitorContact();
            Func<MonitorSides,int,int> contact=(side,gap)=>{
                if((hidden&side)==0){
                    if(gap==0)result.Available|=side;
                    return 0;
                }
                // Windows may reserve up to two physical pixels to reveal its auto-hidden bar.
                if(gap>=0 && gap<=2)result.AutoHideStrip|=side;
                return Math.Max(0,2-gap);
            };
            result.Reveal=new System.Windows.Thickness(
                contact(MonitorSides.Left,work.Left-bounds.Left),contact(MonitorSides.Top,work.Top-bounds.Top),
                contact(MonitorSides.Right,bounds.Right-work.Right),contact(MonitorSides.Bottom,bounds.Bottom-work.Bottom));
            return result;
        }

        internal static Rectangle BeforeStudio(Screen screen)
        {
            var available=screen.WorkingArea;
            var bounds=screen.Bounds;
            IntPtr host=IntPtr.Zero;
            while((host=FindWindowEx(IntPtr.Zero,host,EdgeWindowClass,null))!=IntPtr.Zero)
            {
                if(!String.Equals(Screen.FromHandle(host).DeviceName,screen.DeviceName,StringComparison.OrdinalIgnoreCase))continue;
                // The resident appbar records its monitor size before reserving any bands.
                // Older runtimes have no published size; Windows supplies their fallback.
                long width=GetProp(host,"DesktopStudio.WorkWidth").ToInt64();
                long height=GetProp(host,"DesktopStudio.WorkHeight").ToInt64();
                if(width>0 && width>=available.Width && width<=bounds.Width &&
                   height>0 && height>=available.Height && height<=bounds.Height){
                    long left=GetProp(host,"DesktopStudio.WorkInsetLeft").ToInt64()-1;
                    long top=GetProp(host,"DesktopStudio.WorkInsetTop").ToInt64()-1;
                    if(left<0 || left+width>bounds.Width)left=Math.Min(available.Left-bounds.Left,bounds.Width-width);
                    if(top<0 || top+height>bounds.Height)top=Math.Min(available.Top-bounds.Top,bounds.Height-height);
                    return new Rectangle(bounds.Left+(int)left,bounds.Top+(int)top,(int)width,(int)height);
                }
            }
            return available;
        }
    }
}
