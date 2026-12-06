using System;
using System.Globalization;
using System.Runtime.InteropServices;
using System.Windows;
using System.Windows.Interop;
using System.Windows.Media;
using Microsoft.Win32;
using Json=System.Collections.Generic.Dictionary<string,object>;

namespace DesktopStudio
{
    // Shared by the editor and Studio's flyout process. Only the surface tint changes alpha.
    internal sealed class SurfaceMaterial
    {
        readonly Window window;
        readonly Func<Geometry> contour;
        readonly Action updatePaint;
        HwndSource source;
        internal bool BlurActive {get;private set;}
        readonly PanelBackdrop backdrop=new PanelBackdrop();
        internal IntPtr BackdropWindow {get{return backdrop.Handle;}}
        int opacity=100;
        bool blur;
        static bool? transparencyEnabled;

        internal static bool WindowsBlurEnabled()
        {
            if(!transparencyEnabled.HasValue){
                object value=Registry.GetValue(@"HKEY_CURRENT_USER\Software\Microsoft\Windows\CurrentVersion\Themes\Personalize","EnableTransparency",1);
                transparencyEnabled=!(value is int) || (int)value!=0;
            }
            return transparencyEnabled.Value && !SystemParameters.HighContrast;
        }
        internal static int Opacity(Json theme)
        {
            object v;
            if(SystemParameters.HighContrast || !theme.TryGetValue("backgroundOpacity",out v))return 100;
            return Math.Max(0,Math.Min(100,Convert.ToInt32(v,CultureInfo.InvariantCulture)));
        }
        internal static bool WantsBlur(Json theme)
        {
            object v;return theme.TryGetValue("backdropBlur",out v) && v is bool && (bool)v;
        }
        internal static Brush Tint(Brush brush,int amount)
        {
            if(amount==100)return brush;
            var result=brush.CloneCurrentValue();result.Opacity*=amount/100.0;result.Freeze();return result;
        }
        internal SurfaceMaterial(Window w,Func<Geometry> shape,Action repaint)
        {
            window=w;contour=shape;updatePaint=repaint;
            w.SourceInitialized+=delegate{
                source=HwndSource.FromHwnd(new WindowInteropHelper(w).Handle);
                if(source!=null){source.AddHook(OnMessage);Apply();}
            };
            w.Loaded+=delegate{UpdateRegion();};
            w.SizeChanged+=delegate{UpdateRegion();};
            w.StateChanged+=delegate{UpdateRegion();};
            w.DpiChanged+=delegate{UpdateRegion();};
            w.Closed+=delegate{
                backdrop.Close();
                if(source!=null && !source.IsDisposed)source.RemoveHook(OnMessage);
                source=null;
            };
        }
        internal void Configure(Json theme)
        {
            opacity=Opacity(theme);blur=WantsBlur(theme);Apply();
        }
        IntPtr OnMessage(IntPtr hwnd,int msg,IntPtr wp,IntPtr lp,ref bool handled)
        {
            if(msg==0x1a || msg==0x031a || msg==0x031e){
                transparencyEnabled=null;
                window.Dispatcher.BeginInvoke((Action)delegate{if(source!=null){updatePaint();UpdateRegion();}});
            }
            if(msg==0x02E0){ // WM_DPICHANGED
                long raw=wp.ToInt64();
                int dx=(int)(raw&0xFFFF),dy=(int)((raw>>16)&0xFFFF);
                if(dx>0 && dy>0)Apply(true,new Matrix(dx/96.0,0,0,dy/96.0,0,0));
                else UpdateRegion();
            }
            if(msg==0x0047 && BlurActive)backdrop.Follow(hwnd); // WM_WINDOWPOSCHANGED
            return IntPtr.Zero;
        }
        internal void UpdateRegion(){Apply(true);}
        void Apply(bool geometryChanged=false,Matrix? scaleOverride=null)
        {
            if(source==null || source.IsDisposed)return;
            bool requested=blur && opacity<100 && WindowsBlurEnabled();
            if(!requested){
                backdrop.Close();BlurActive=false;
            }else if(geometryChanged || !BlurActive){
                Matrix scale;
                if(scaleOverride.HasValue){
                    scale=scaleOverride.Value;
                }else{
                    var target=source.CompositionTarget;
                    if(target==null)return;
                    scale=target.TransformToDevice;
                }
                BlurActive=backdrop.Apply(source.Handle,Interior(contour(),scale),scale);
            }
        }
        // The blur region has binary pixel coverage. Shrink the outline by one device pixel so blur
        // never shows outside the antialiased border, at the corners in particular.
        internal static Geometry Interior(Geometry shape,Matrix scale)
        {
            if(shape==null || shape.Bounds.IsEmpty)return shape;
            double pixel=1/Math.Max(.5,scale.M11);
            var rim=shape.GetWidenedPathGeometry(new Pen(Brushes.Black,2*pixel),.1,ToleranceType.Absolute);
            var inner=Geometry.Combine(shape,rim,GeometryCombineMode.Exclude,null,.1,ToleranceType.Absolute);
            return inner.Bounds.IsEmpty?shape:inner;
        }
    }

    // WPF presents a layered window through UpdateLayeredWindow. A desktop
    // composition target on that HWND would cover the text and other WPF content.
    // Keep the clipped host brush immediately below the WPF surface instead.
    internal sealed class PanelBackdrop
    {
        internal IntPtr Handle {get;private set;}
        IntPtr visual;
        bool following;
        static bool helperUnavailable;
        internal bool Apply(IntPtr owner,Geometry shape,Matrix scale)
        {
            if(!helperUnavailable && shape!=null && !shape.Bounds.IsEmpty && shape.Bounds.Width>0 && shape.Bounds.Height>0){
                var region=MakeRegion(shape,scale);
                if(region!=IntPtr.Zero){
                    try{
                        NativeRect bounds;
                        if(Handle==IntPtr.Zero && GetWindowRect(owner,out bounds)){
                            const int noRedirection=0x200000,noActivate=0x8000000,toolWindow=0x80,transparent=0x20,topmost=0x8;
                            const uint popup=0x80000000,disabled=0x08000000;
                            int ex=noRedirection|noActivate|toolWindow|transparent;
                            if((GetWindowLong(owner,-20)&topmost)!=0)ex|=topmost;
                            Handle=CreateWindowEx(ex,"STATIC",null,popup|disabled,
                                bounds.Left,bounds.Top,bounds.Right-bounds.Left,bounds.Bottom-bounds.Top,IntPtr.Zero,IntPtr.Zero,IntPtr.Zero,IntPtr.Zero);
                        }
                        if(Handle!=IntPtr.Zero && StudioBackdropUpdate(ref visual,Handle,region) && SetWindowRgn(Handle,region,false)!=0){
                            region=IntPtr.Zero; // Windows owns this HRGN after SetWindowRgn succeeds.
                            Follow(owner);
                            return true;
                        }
                    }catch(DllNotFoundException){helperUnavailable=true;}
                    catch(EntryPointNotFoundException){helperUnavailable=true;}
                    catch(BadImageFormatException){helperUnavailable=true;}
                    finally{if(region!=IntPtr.Zero)DeleteObject(region);}
                }
            }
            Close();
            return false;
        }
        internal void Follow(IntPtr owner)
        {
            if(Handle==IntPtr.Zero || following)return;
            following=true;
            try{
                if(!IsWindowVisible(owner) || IsIconic(owner)){
                    if(IsWindowVisible(Handle))ShowWindow(Handle,0);
                    return;
                }
                NativeRect bounds,previous;
                if(!GetWindowRect(owner,out bounds))return;
                const int topmost=0x8;
                bool ownerTopmost=(GetWindowLong(owner,-20)&topmost)!=0;
                bool handleTopmost=(GetWindowLong(Handle,-20)&topmost)!=0;
                if(IsWindowVisible(Handle) && ownerTopmost==handleTopmost && GetWindow(owner,2)==Handle && GetWindowRect(Handle,out previous)
                    && previous.Left==bounds.Left && previous.Top==bounds.Top && previous.Right==bounds.Right && previous.Bottom==bounds.Bottom)return;
                const int noActivate=0x10,show=0x40,noOwnerZOrder=0x200;
                if(ownerTopmost && !handleTopmost)
                    SetWindowPos(Handle,new IntPtr(-1),bounds.Left,bounds.Top,bounds.Right-bounds.Left,bounds.Bottom-bounds.Top,noActivate|show|noOwnerZOrder);
                else if(!ownerTopmost && handleTopmost)
                    SetWindowPos(Handle,new IntPtr(-2),bounds.Left,bounds.Top,bounds.Right-bounds.Left,bounds.Bottom-bounds.Top,noActivate|show|noOwnerZOrder);
                SetWindowPos(Handle,owner,bounds.Left,bounds.Top,bounds.Right-bounds.Left,bounds.Bottom-bounds.Top,noActivate|show|noOwnerZOrder);
            }finally{following=false;}
        }
        internal void Close()
        {
            if(Handle==IntPtr.Zero)return;
            var hwnd=Handle;Handle=IntPtr.Zero;
            ShowWindow(hwnd,0);
            if(visual!=IntPtr.Zero)StudioBackdropClose(ref visual);
            DestroyWindow(hwnd);
        }
        static IntPtr MakeRegion(Geometry shape,Matrix scale)
        {
            var path=shape.GetFlattenedPathGeometry(.25,ToleranceType.Absolute);
            var points=new System.Collections.Generic.List<PixelPoint>();
            var lengths=new System.Collections.Generic.List<int>();
            Action<Point> add=p=>{if(path.Transform!=null)p=path.Transform.Transform(p);p=scale.Transform(p);points.Add(new PixelPoint{X=(int)Math.Round(p.X),Y=(int)Math.Round(p.Y)});};
            foreach(var fig in path.Figures){
                if(!fig.IsFilled)continue;
                int start=points.Count;
                add(fig.StartPoint);
                foreach(var segment in fig.Segments){
                    var line=segment as LineSegment;if(line!=null)add(line.Point);
                    var lines=segment as PolyLineSegment;if(lines!=null)foreach(var p in lines.Points)add(p);
                }
                if(points.Count-start>=3)lengths.Add(points.Count-start);
                else points.RemoveRange(start,points.Count-start);
            }
            return lengths.Count==0?IntPtr.Zero:CreatePolyPolygonRgn(points.ToArray(),lengths.ToArray(),lengths.Count,path.FillRule==FillRule.EvenOdd?1:2);
        }
        [StructLayout(LayoutKind.Sequential)]struct NativeRect{internal int Left,Top,Right,Bottom;}
        [StructLayout(LayoutKind.Sequential)]struct PixelPoint{internal int X,Y;}
        [DefaultDllImportSearchPaths(DllImportSearchPath.ApplicationDirectory|DllImportSearchPath.System32)]
        [DllImport("StudioBackdrop.dll",CallingConvention=CallingConvention.Cdecl,ExactSpelling=true)]static extern bool StudioBackdropUpdate(ref IntPtr visual,IntPtr hwnd,IntPtr region);
        [DefaultDllImportSearchPaths(DllImportSearchPath.ApplicationDirectory|DllImportSearchPath.System32)]
        [DllImport("StudioBackdrop.dll",CallingConvention=CallingConvention.Cdecl,ExactSpelling=true)]static extern void StudioBackdropClose(ref IntPtr visual);
        [DllImport("user32.dll",CharSet=CharSet.Unicode)]static extern IntPtr CreateWindowEx(int ex,string type,string name,uint style,int x,int y,int width,int height,IntPtr parent,IntPtr menu,IntPtr instance,IntPtr param);
        [DllImport("user32.dll")]static extern bool DestroyWindow(IntPtr hwnd);
        [DllImport("user32.dll")]static extern bool GetWindowRect(IntPtr hwnd,out NativeRect bounds);
        [DllImport("user32.dll")]static extern int GetWindowLong(IntPtr hwnd,int index);
        [DllImport("user32.dll")]static extern bool SetWindowPos(IntPtr hwnd,IntPtr after,int x,int y,int width,int height,uint flags);
        [DllImport("user32.dll")]static extern IntPtr GetWindow(IntPtr hwnd,int command);
        [DllImport("user32.dll")]static extern bool IsWindowVisible(IntPtr hwnd);
        [DllImport("user32.dll")]static extern bool IsIconic(IntPtr hwnd);
        [DllImport("user32.dll")]static extern bool ShowWindow(IntPtr hwnd,int command);
        [DllImport("user32.dll")]static extern int SetWindowRgn(IntPtr h,IntPtr r,bool draw);
        [DllImport("gdi32.dll")]static extern IntPtr CreatePolyPolygonRgn(PixelPoint[] p,int[] lengths,int count,int mode);
        [DllImport("gdi32.dll")]static extern bool DeleteObject(IntPtr h);
    }
}
