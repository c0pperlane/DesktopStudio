using System;
using System.Runtime.InteropServices;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Interop;
using System.Windows.Media;

namespace DesktopStudio
{
    // A see-through copy of a dragged widget that follows the pointer outside the editor window.
    // It never takes focus or the mouse, so drop targets and the editor's drag keep working.
    internal sealed class DropGhost : Window
    {
        const int GWL_EXSTYLE=-20;
        const long WS_EX_TRANSPARENT=0x20,WS_EX_LAYERED=0x80000,WS_EX_TOOLWINDOW=0x80,WS_EX_NOACTIVATE=0x08000000;
        const int WM_DPICHANGED=0x02E0,WM_MOUSEACTIVATE=0x0021,MA_NOACTIVATE=3,WM_NCHITTEST=0x0084,HTTRANSPARENT=-1;
        const uint SWP_NOACTIVATE=0x10,SWP_SHOWWINDOW=0x40,SWP_NOOWNERZORDER=0x200;
        static readonly IntPtr HWND_TOPMOST=new IntPtr(-1);
        [DllImport("user32.dll",EntryPoint="GetWindowLongPtrW")]static extern IntPtr GetWindowLongPtr(IntPtr hwnd,int index);
        [DllImport("user32.dll",EntryPoint="SetWindowLongPtrW")]static extern IntPtr SetWindowLongPtr(IntPtr hwnd,int index,IntPtr value);
        [DllImport("user32.dll")]static extern bool SetWindowPos(IntPtr hwnd,IntPtr after,int x,int y,int cx,int cy,uint flags);

        // Labels are drawn at this logical height beside the widget, away from the bar's screen edge.
        internal const double LabelHeight=24;
        readonly Viewbox view=new Viewbox{Stretch=Stretch.Fill};
        readonly Canvas surface=new Canvas();
        readonly Border outline=new Border{CornerRadius=new CornerRadius(8),IsHitTestVisible=false};
        readonly Border tag=new Border{CornerRadius=new CornerRadius(6),Padding=new Thickness(8,2,8,2),Height=LabelHeight-4};
        readonly TextBlock label=new TextBlock{FontSize=12,Foreground=Brushes.White,VerticalAlignment=VerticalAlignment.Center};
        FrameworkElement art;
        IntPtr hwnd;
        int lastLeft,lastTop,lastWidth,lastHeight;
        bool hasPlacement,applyingPlace;

        internal DropGhost()
        {
            WindowStyle=WindowStyle.None;AllowsTransparency=true;Background=Brushes.Transparent;
            ResizeMode=ResizeMode.NoResize;ShowInTaskbar=false;ShowActivated=false;Topmost=true;Focusable=false;
            IsHitTestVisible=false;SizeToContent=SizeToContent.Manual;Opacity=.82;
            Left=-32000;Top=-32000;Title="Desktop Studio drag";
            tag.Child=label;
            tag.Background=new SolidColorBrush(Color.FromArgb(0xE6,0x1F,0x1F,0x1F));
            surface.Children.Add(outline);surface.Children.Add(tag);
            view.Child=surface;Content=view;
            DpiChanged+=delegate{ApplyLastPlacement(IsVisible);};
            IsVisibleChanged+=delegate{if(IsVisible)ApplyLastPlacement(true);};
            SourceInitialized+=delegate{
                hwnd=new WindowInteropHelper(this).Handle;
                long ex=GetWindowLongPtr(hwnd,GWL_EXSTYLE).ToInt64();
                SetWindowLongPtr(hwnd,GWL_EXSTYLE,new IntPtr(ex|WS_EX_TRANSPARENT|WS_EX_LAYERED|WS_EX_TOOLWINDOW|WS_EX_NOACTIVATE));
                var source=HwndSource.FromHwnd(hwnd);
                if(source!=null)source.AddHook(Hook);
            };
        }
        IntPtr Hook(IntPtr window,int msg,IntPtr w,IntPtr l,ref bool handled)
        {
            if(msg==WM_MOUSEACTIVATE){handled=true;return new IntPtr(MA_NOACTIVATE);}
            if(msg==WM_NCHITTEST){handled=true;return new IntPtr(HTTRANSPARENT);}
            return IntPtr.Zero;
        }
        void ApplyLastPlacement(bool show)
        {
            if(!hasPlacement || hwnd==IntPtr.Zero || applyingPlace)return;
            applyingPlace=true;
            try{
                uint flags=SWP_NOACTIVATE|SWP_NOOWNERZORDER|(show?SWP_SHOWWINDOW:0);
                SetWindowPos(hwnd,HWND_TOPMOST,lastLeft,lastTop,lastWidth,lastHeight,flags);
            }finally{applyingPlace=false;}
        }

        // Replaces the drawing. width and height are the widget's logical size in DIP.
        internal void SetArt(FrameworkElement next,double width,double height,string name,Brush accent,bool labelAbove)
        {
            if(art!=null)surface.Children.Remove(art);
            art=next;
            ArtWidth=Math.Max(1,width);ArtHeight=Math.Max(1,height);LabelAbove=labelAbove;
            double top=labelAbove?LabelHeight:0;
            surface.Width=FrameWidth;surface.Height=ArtHeight+LabelHeight;
            if(art!=null){
                art.Width=ArtWidth;art.Height=ArtHeight;
                Canvas.SetLeft(art,0);Canvas.SetTop(art,top);
                surface.Children.Insert(0,art);
            }
            outline.Width=ArtWidth;outline.Height=ArtHeight;Canvas.SetLeft(outline,0);Canvas.SetTop(outline,top);
            outline.BorderBrush=accent;
            label.Text=name;
            tag.BorderBrush=accent;tag.BorderThickness=new Thickness(1);
            Canvas.SetLeft(tag,0);Canvas.SetTop(tag,labelAbove?0:ArtHeight+4);
        }
        // Room for the label beside a narrow item.
        double FrameWidth {get{return Math.Max(ArtWidth,96);}}
        internal double ArtWidth {get;private set;}
        internal double ArtHeight {get;private set;}
        internal bool LabelAbove {get;private set;}
        // A snapped ghost shows a solid outline; a free one a faint dashed hint.
        internal void SetSnapped(bool snapped)
        {
            outline.BorderThickness=new Thickness(snapped?2:1);
            outline.Opacity=snapped?1:.45;
        }
        // Places the widget's top-left corner at a physical pixel, sized for a display scale.
        internal void Place(int left,int top,double scale)
        {
            if(hwnd==IntPtr.Zero)hwnd=new WindowInteropHelper(this).EnsureHandle();
            int width=Math.Max(1,(int)Math.Round(FrameWidth*scale));
            int height=Math.Max(1,(int)Math.Round((ArtHeight+LabelHeight)*scale));
            int y=LabelAbove?top-(int)Math.Round(LabelHeight*scale):top;
            lastLeft=left;lastTop=y;lastWidth=width;lastHeight=height;hasPlacement=true;
            double s=scale>0?scale:1,px,py;
            EditorPlacement.PrimaryScale(out px,out py);
            Left=left/px;Top=y/py;
            Width=width/s;Height=height/s;
            ApplyLastPlacement(IsVisible);
        }
    }
}
