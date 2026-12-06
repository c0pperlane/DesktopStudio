using System;
using System.IO;
using System.Runtime.InteropServices;
using System.Windows;
using System.Windows.Media;
using System.Windows.Media.Imaging;
using Json = System.Collections.Generic.Dictionary<string, object>;

namespace DesktopStudio
{
    // The wallpaper the live editor shows behind the widgets: the image Windows shows on that
    // display, placed with the same fit, so the overlay looks like the desktop it covers.
    // A dynamic wallpaper is applied as an ordinary Windows image, so it is found the same way.
    internal sealed class LiveWallpaper
    {
        internal Brush Brush;          // monitor DIPs, 0,0 at the display's top-left corner
        internal string ImagePath = "";
        internal string Fit = "fill";
        internal string VideoPath;      // a video wallpaper plays muted on top of the image

        [ComImport, Guid("B92B56A9-8B55-4E14-9A89-0199BBB6F93B"), InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
        interface IDesktopWallpaper
        {
            void SetWallpaper([MarshalAs(UnmanagedType.LPWStr)] string monitorId, [MarshalAs(UnmanagedType.LPWStr)] string wallpaper);
            [return: MarshalAs(UnmanagedType.LPWStr)] string GetWallpaper([MarshalAs(UnmanagedType.LPWStr)] string monitorId);
            [return: MarshalAs(UnmanagedType.LPWStr)] string GetMonitorDevicePathAt(uint monitorIndex);
            uint GetMonitorDevicePathCount();
            NativeRect GetMonitorRECT([MarshalAs(UnmanagedType.LPWStr)] string monitorId);
            void SetBackgroundColor(uint color);
            uint GetBackgroundColor();
            void SetPosition(int position);
            int GetPosition();
        }
        [StructLayout(LayoutKind.Sequential)] struct NativeRect { public int Left, Top, Right, Bottom; }
        [ComImport, Guid("C2CF3110-460E-4fc1-B9D0-8A1C0C9CC4BD")] class DesktopWallpaperClass {}

        [DllImport("user32.dll", CharSet=CharSet.Unicode)]
        static extern bool SystemParametersInfo(int action, int param, System.Text.StringBuilder value, int flags);

        // Windows' positions: center, tile, stretch, fit, fill, span.
        static readonly string[] Positions = {"center","tile","stretch","fit","fill","span"};

        internal static LiveWallpaper For(System.Drawing.Rectangle monitorPixels, double scale, Size monitorDips, Json layout, Json theme)
        {
            var result = new LiveWallpaper();
            Color background = Color.FromRgb(0, 0, 0);
            IDesktopWallpaper paper = null;
            try
            {
                paper = (IDesktopWallpaper)new DesktopWallpaperClass();
                uint count = paper.GetMonitorDevicePathCount();
                for (uint i = 0; i < count; i++)
                {
                    try
                    {
                        string id = paper.GetMonitorDevicePathAt(i);
                        if (String.IsNullOrEmpty(id)) continue;
                        var r = paper.GetMonitorRECT(id);
                        if (r.Left != monitorPixels.Left || r.Top != monitorPixels.Top ||
                            (r.Right - r.Left) != monitorPixels.Width || (r.Bottom - r.Top) != monitorPixels.Height) continue;
                        result.ImagePath = paper.GetWallpaper(id) ?? "";
                        break;
                    }
                    catch (Exception) { }
                }
                try
                {
                    int position = paper.GetPosition();
                    if (position >= 0 && position < Positions.Length) result.Fit = Positions[position];
                }
                catch (Exception) { }
                try
                {
                    uint bgr = paper.GetBackgroundColor();
                    background = Color.FromRgb((byte)(bgr & 0xFF), (byte)((bgr >> 8) & 0xFF), (byte)((bgr >> 16) & 0xFF));
                }
                catch (Exception) { }
            }
            catch (Exception) { }
            finally
            {
                if (paper != null) try { Marshal.ReleaseComObject(paper); } catch (Exception) { }
            }
            if (!File.Exists(result.ImagePath))
            {
                var text = new System.Text.StringBuilder(1024);
                try { if (SystemParametersInfo(0x73, text.Capacity, text, 0)) result.ImagePath = text.ToString(); } catch (Exception) { }
            }
            if (!File.Exists(result.ImagePath))
            {
                // Windows keeps the decoded copy of the current image here, also for slideshows.
                string transcoded = Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.ApplicationData), @"Microsoft\Windows\Themes\TranscodedWallpaper");
                result.ImagePath = File.Exists(transcoded) ? transcoded : "";
            }
            if (WallpaperSettings.IsVideo(layout))
            {
                var video = WallpaperSettings.Get(layout);
                string path = Format.S(video, "path");
                if (File.Exists(path)) { result.VideoPath = path; result.Fit = Format.S(video, "fit", "fill"); }
            }
            result.Brush = result.Build(monitorPixels, scale, monitorDips, background, theme);
            return result;
        }

        Brush Build(System.Drawing.Rectangle monitorPixels, double scale, Size monitor, Color background, Json theme)
        {
            BitmapSource image = null;
            if (ImagePath.Length > 0)
            {
                try
                {
                    var bitmap = new BitmapImage();
                    bitmap.BeginInit();
                    bitmap.CacheOption = BitmapCacheOption.OnLoad;
                    bitmap.CreateOptions = BitmapCreateOptions.IgnoreColorProfile;
                    using (var stream = new FileStream(ImagePath, FileMode.Open, FileAccess.Read, FileShare.ReadWrite | FileShare.Delete))
                    {
                        // Decode no larger than the display needs: a 6K photo on a 1440p screen stays light.
                        var frame = BitmapDecoder.Create(stream, BitmapCreateOptions.DelayCreation, BitmapCacheOption.None).Frames[0];
                        stream.Position = 0;
                        int wanted = Math.Max(monitorPixels.Width, monitorPixels.Height) * 2;
                        if (frame.PixelWidth > wanted && Fit != "center" && Fit != "tile") bitmap.DecodePixelWidth = wanted;
                        bitmap.StreamSource = stream;
                        bitmap.EndInit();
                    }
                    bitmap.Freeze();
                    image = bitmap;
                }
                catch (Exception) { image = null; }
            }
            if (image == null)
            {
                // No readable image: Studio's own backdrop keeps the scene legible.
                ImagePath = "";
                return WidgetArt.Wallpaper(theme);
            }
            var group = new DrawingGroup();
            var bounds = new Rect(0, 0, monitor.Width, monitor.Height);
            using (var dc = group.Open())
            {
                var fill = new SolidColorBrush(background); fill.Freeze();
                dc.DrawRectangle(fill, null, bounds);
                dc.PushClip(new RectangleGeometry(bounds));
                // Image pixels map to display pixels; one display pixel is 1/scale DIP.
                double iw = image.PixelWidth / scale, ih = image.PixelHeight / scale;
                if (Fit == "tile")
                {
                    var tile = new ImageBrush(image) { TileMode = TileMode.Tile, Stretch = Stretch.Fill,
                        ViewportUnits = BrushMappingMode.Absolute, Viewport = new Rect(0, 0, iw, ih) };
                    tile.Freeze();
                    dc.DrawRectangle(tile, null, bounds);
                }
                else dc.DrawImage(image, Place(Fit, iw, ih, monitor));
                dc.Pop();
            }
            group.Freeze();
            var brush = new DrawingBrush(group) { ViewboxUnits = BrushMappingMode.Absolute, Viewbox = bounds,
                ViewportUnits = BrushMappingMode.Absolute, Viewport = bounds, Stretch = Stretch.Fill };
            RenderOptions.SetBitmapScalingMode(brush, BitmapScalingMode.HighQuality);
            brush.Freeze();
            return brush;
        }

        // Where Windows draws an iw x ih image on a monitor of the given size (all in DIPs).
        internal static Rect Place(string fit, double iw, double ih, Size monitor)
        {
            double mw = monitor.Width, mh = monitor.Height;
            if (iw <= 0 || ih <= 0) return new Rect(0, 0, mw, mh);
            switch (fit)
            {
                case "stretch": return new Rect(0, 0, mw, mh);
                case "center": return new Rect((mw - iw) / 2, (mh - ih) / 2, iw, ih);
                case "fit":
                {
                    double s = Math.Min(mw / iw, mh / ih);
                    return new Rect((mw - iw * s) / 2, (mh - ih * s) / 2, iw * s, ih * s);
                }
                default:
                {
                    // fill and span: cover the display, cropping the overflow equally on both sides.
                    double s = Math.Max(mw / iw, mh / ih);
                    return new Rect((mw - iw * s) / 2, (mh - ih * s) / 2, iw * s, ih * s);
                }
            }
        }

        internal static void SelfTest()
        {
            var cover = Place("fill", 1000, 500, new Size(800, 800));
            var fit = Place("fit", 1000, 500, new Size(800, 800));
            if (Math.Abs(cover.Height - 800) > 1e-9 || Math.Abs(cover.X + 400) > 1e-9 || Math.Abs(fit.Width - 800) > 1e-9 || Math.Abs(fit.Y - 200) > 1e-9)
                throw new InvalidOperationException("Live editor wallpaper placement is wrong.");
        }
    }
}
