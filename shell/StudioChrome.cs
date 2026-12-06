using System;
using System.Drawing;
using System.Drawing.Drawing2D;
using System.Runtime.InteropServices;
using System.Windows.Forms;

namespace DesktopStudio.Chrome
{
    internal static class Surface
    {
        public static Color Base { get { return SystemInformation.HighContrast ? SystemColors.Window : Color.FromArgb(17, 17, 17); } }
        public static Color Panel { get { return SystemInformation.HighContrast ? SystemColors.Window : Color.FromArgb(28, 28, 28); } }
        public static Color Raised { get { return SystemInformation.HighContrast ? SystemColors.Control : Color.FromArgb(41, 41, 41); } }
        public static Color Hover { get { return SystemInformation.HighContrast ? SystemColors.Highlight : Color.FromArgb(54, 54, 54); } }
        public static Color Border { get { return SystemInformation.HighContrast ? SystemColors.WindowText : Color.FromArgb(64, 64, 64); } }
        public static Color Text { get { return SystemInformation.HighContrast ? SystemColors.WindowText : Color.FromArgb(242, 242, 242); } }
        public static Color Muted { get { return SystemInformation.HighContrast ? SystemColors.WindowText : Color.FromArgb(186, 186, 186); } }
        public static Color Accent { get { return SystemInformation.HighContrast ? SystemColors.Highlight : Color.FromArgb(222, 222, 222); } }
        public static Color AccentText { get { return SystemInformation.HighContrast ? SystemColors.HighlightText : Color.FromArgb(24, 24, 24); } }

        // Studio's fonts: "Segoe UI Variable Text, Segoe UI" for text and "Segoe Fluent Icons, Segoe MDL2
        // Assets" for glyphs. GDI+ has no fallback lists, so pick the first installed family.
        static string textFont, iconFont;
        public static string TextFontName { get { if(textFont==null) textFont=FirstInstalled("Segoe UI Variable Text","Segoe UI"); return textFont; } }
        public static string IconFontName { get { if(iconFont==null) iconFont=FirstInstalled("Segoe Fluent Icons","Segoe MDL2 Assets"); return iconFont; } }
        public static string FirstInstalled(params string[] names)
        {
            foreach(var name in names) {
                try { using(var family=new FontFamily(name)) return family.Name; }
                catch(ArgumentException) {}
            }
            return names[names.Length-1];
        }
        public static Font TextFont(float size, FontStyle style=FontStyle.Regular) { return new Font(TextFontName, size, style); }
        public static Font SemiboldFont(float size)
        {
            // Variable fonts expose Semibold as a named instance; GDI+ falls back to Bold otherwise.
            string semibold=FirstInstalled("Segoe UI Variable Text Semibold","Segoe UI Semibold");
            return new Font(semibold, size);
        }
        public static Font IconFont(float size) { return new Font(IconFontName, size); }

        // A keyboard focus ring that never matches a fill: a 2px ring in Text colour drawn just inside
        // the bounds, separated from the shape it surrounds by a gap of the background colour.
        public static void PaintFocusRing(Graphics g, RectangleF bounds, float radius)
        {
            float dpi=g.DpiX/96f, width=Math.Max(2f,2f*dpi);
            var ring=RectangleF.Inflate(bounds,-width/2,-width/2);
            var prior=g.SmoothingMode;
            g.SmoothingMode=SmoothingMode.AntiAlias;
            using(var path=Shape(ring,radius))
            using(var pen=new Pen(SystemInformation.HighContrast?SystemColors.HighlightText:Text,width))
                g.DrawPath(pen,path);
            g.SmoothingMode=prior;
        }

        public static GraphicsPath Shape(RectangleF rect, float radius)
        {
            var path = new GraphicsPath();
            float d = Math.Min(radius * 2, Math.Min(rect.Width, rect.Height));
            if(d <= 1) { path.AddRectangle(rect); return path; }
            path.AddArc(rect.X, rect.Y, d, d, 180, 90);
            path.AddArc(rect.Right - d, rect.Y, d, d, 270, 90);
            path.AddArc(rect.Right - d, rect.Bottom - d, d, d, 0, 90);
            path.AddArc(rect.X, rect.Bottom - d, d, d, 90, 90);
            path.CloseFigure();
            return path;
        }

        public static void PaintShape(Graphics g, RectangleF rect, float radius, Color fill, Color stroke)
        {
            if(rect.Width < 1 || rect.Height < 1) return;
            var prior = g.SmoothingMode;
            g.SmoothingMode = SmoothingMode.AntiAlias;
            using(var path = Shape(rect, radius))
            using(var brush = new SolidBrush(fill))
            using(var pen = new Pen(stroke)) {
                g.FillPath(brush, path);
                if(stroke.A != 0) g.DrawPath(pen, path);
            }
            g.SmoothingMode = prior;
        }

        [DllImport("dwmapi.dll")]
        static extern int DwmSetWindowAttribute(IntPtr hwnd, int attribute, ref int value, int size);
        public static void ThemeWindow(Form form)
        {
            form.BackColor=Base; form.ForeColor=Text;
            form.HandleCreated += delegate {
                try {
                    int enabled=SystemInformation.HighContrast?0:1, rounded=2;
                    DwmSetWindowAttribute(form.Handle,20,ref enabled,sizeof(int));
                    DwmSetWindowAttribute(form.Handle,33,ref rounded,sizeof(int));
                } catch(DllNotFoundException) {}
            };
        }
    }

    internal sealed class SurfacePanel : Panel
    {
        public SurfacePanel() { DoubleBuffered = true; BackColor=Surface.Panel; }
        protected override void OnPaintBackground(PaintEventArgs e)
        {
            var g=e.Graphics;
            g.Clear(Parent == null ? Surface.Base : Parent.BackColor);
            float dpi=g.DpiX/96f;
            Surface.PaintShape(g,new RectangleF(.5f,.5f,Width-1,Height-1),20*dpi,BackColor,Surface.Border);
        }
        protected override void OnResize(EventArgs e) { base.OnResize(e);Invalidate(); }
    }

    internal sealed class SurfaceButton : Button
    {
        public bool Prominent { get; set; }
        public bool Selected { get; set; }
        bool hover, pressed;
        public SurfaceButton()
        {
            FlatStyle=FlatStyle.Flat;
            FlatAppearance.BorderSize=0;
            ForeColor=Surface.Text;
            Padding=new Padding(13,5,13,5);
            Height=34;
            UseVisualStyleBackColor=false;
            SetStyle(ControlStyles.UserPaint|ControlStyles.AllPaintingInWmPaint|ControlStyles.OptimizedDoubleBuffer|ControlStyles.ResizeRedraw,true);
        }
        protected override void OnPaint(PaintEventArgs e)
        {
            var g=e.Graphics; float dpi=g.DpiX/96f;
            g.Clear(Parent==null?Surface.Base:Parent.BackColor);
            Color fill=Prominent?Surface.Accent:Selected?Surface.Hover:Surface.Raised;
            Color ink=Prominent?Surface.AccentText:Surface.Text;
            if(hover && Enabled && !Prominent) { fill=Surface.Hover;if(SystemInformation.HighContrast)ink=SystemColors.HighlightText; }
            if(pressed && Enabled) fill=Prominent?ControlPaint.Light(fill):ControlPaint.Dark(fill,.16f);
            if(!Enabled) { fill=Surface.Panel; ink=SystemInformation.HighContrast?SystemColors.GrayText:Color.FromArgb(130,130,130); }
            var rect=new RectangleF(1,1,Width-2,Height-2);
            bool focusRing=Focused&&ShowFocusCues;
            if(focusRing) {
                // The ring sits outside the button shape with a background-coloured gap, so it stays
                // visible on the light Prominent fill as well as on the dark ones.
                float inset=Math.Max(4f,4f*dpi);
                Surface.PaintFocusRing(g,new RectangleF(0,0,Width,Height),13*dpi+inset/2);
                rect=RectangleF.Inflate(new RectangleF(0,0,Width,Height),-inset,-inset);
            }
            Surface.PaintShape(g,rect,13*dpi,fill,Selected?Surface.Accent:Surface.Border);
            TextFormatFlags flags=TextFormatFlags.VerticalCenter|TextFormatFlags.HorizontalCenter|TextFormatFlags.SingleLine|TextFormatFlags.EndEllipsis;
            if(!UseMnemonic)flags|=TextFormatFlags.NoPrefix;
            else if(!ShowKeyboardCues)flags|=TextFormatFlags.HidePrefix;
            TextRenderer.DrawText(g,Text,Font,Rectangle.Inflate(ClientRectangle,-5,-1),ink,flags);
        }
        protected override void OnMouseEnter(EventArgs e){hover=true;Invalidate();base.OnMouseEnter(e);}
        protected override void OnMouseLeave(EventArgs e){hover=false;pressed=false;Invalidate();base.OnMouseLeave(e);}
        protected override void OnMouseDown(MouseEventArgs e){pressed=e.Button==MouseButtons.Left;Invalidate();base.OnMouseDown(e);}
        protected override void OnMouseUp(MouseEventArgs e){pressed=false;Invalidate();base.OnMouseUp(e);}
        protected override void OnGotFocus(EventArgs e){base.OnGotFocus(e);Invalidate();}
        protected override void OnLostFocus(EventArgs e){base.OnLostFocus(e);Invalidate();}
    }
}
