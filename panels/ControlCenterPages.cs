using System;
using System.Collections.Generic;
using System.Globalization;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Controls.Primitives;
using System.Windows.Markup;
using System.Windows.Media;
using System.Windows.Media.Animation;
using System.Windows.Threading;

namespace DesktopStudio.Panels
{
    // The control center's pages (the main view and one picker at a time). The current page sets
    // the height; when it changes (a page switch, a list that fills in, a row that expands) the
    // height eases from where it is to the new one instead of jumping, and the window follows it
    // through SizeToContent. Pages slide and fade as they change. Without animations, or while the
    // panel is hidden, everything snaps.
    internal sealed class PageHost : Panel
    {
        internal static readonly DependencyProperty ShownHeightProperty = DependencyProperty.Register("ShownHeight", typeof(double), typeof(PageHost),
            new FrameworkPropertyMetadata(Double.NaN, FrameworkPropertyMetadataOptions.AffectsMeasure));
        internal Func<bool> CanAnimate = delegate { return false; };
        internal const double Travel = 36;
        UIElement current;
        double target = Double.NaN, start;
        bool animating, snapNext;
        int generation;

        internal PageHost() { ClipToBounds = true; }
        internal UIElement Current { get { return current; } }
        internal bool Animating { get { return animating; } }

        // Longer moves take a little longer, within Windows' quick range.
        internal static double Duration(double from, double to)
        {
            return Math.Max(150, Math.Min(280, 130 + Math.Abs(to - from) * 0.45));
        }

        // direction: 1 slides the page in from the right (forward), -1 from the left (back), 0 snaps.
        internal void Show(UIElement page, int direction)
        {
            if (page == null || page == current) return;
            if (!InternalChildren.Contains(page)) InternalChildren.Add(page);
            var old = current;
            current = page;
            bool motion = direction != 0 && CanAnimate();
            page.Visibility = Visibility.Visible;
            page.IsHitTestVisible = true;
            if (old != null) {
                old.IsHitTestVisible = false;
                if (motion) Leave(old, direction);
                else { Still(old); old.Visibility = Visibility.Collapsed; }
            }
            if (motion) Enter(page, direction); else { Still(page); snapNext = true; }
            InvalidateMeasure();
        }

        static TranslateTransform Move(UIElement page)
        {
            var move = page.RenderTransform as TranslateTransform;
            if (move == null || move.IsFrozen) page.RenderTransform = move = new TranslateTransform();
            return move;
        }
        static void Still(UIElement page)
        {
            page.BeginAnimation(UIElement.OpacityProperty, null);
            page.Opacity = 1;
            var move = Move(page);
            move.BeginAnimation(TranslateTransform.XProperty, null);
            move.X = 0;
        }
        static void Enter(UIElement page, int direction)
        {
            var ease = new CubicEase { EasingMode = EasingMode.EaseOut };
            Move(page).BeginAnimation(TranslateTransform.XProperty, new DoubleAnimation(direction * Travel, 0, TimeSpan.FromMilliseconds(230)) { EasingFunction = ease });
            page.BeginAnimation(UIElement.OpacityProperty, new DoubleAnimation(0, 1, TimeSpan.FromMilliseconds(190)) { BeginTime = TimeSpan.FromMilliseconds(40), EasingFunction = ease });
            page.Opacity = 0;
        }
        void Leave(UIElement page, int direction)
        {
            var ease = new CubicEase { EasingMode = EasingMode.EaseIn };
            Move(page).BeginAnimation(TranslateTransform.XProperty, new DoubleAnimation(0, -direction * Travel, TimeSpan.FromMilliseconds(160)) { EasingFunction = ease });
            var fade = new DoubleAnimation(1, 0, TimeSpan.FromMilliseconds(130)) { EasingFunction = ease };
            fade.Completed += delegate { if (page != current) { Still(page); page.Visibility = Visibility.Collapsed; } };
            page.BeginAnimation(UIElement.OpacityProperty, fade);
        }

        double Shown()
        {
            if (!animating) return target;
            double value = (double)GetValue(ShownHeightProperty);
            return Double.IsNaN(value) ? start : value;
        }

        protected override Size MeasureOverride(Size available)
        {
            var inner = new Size(available.Width, Double.PositiveInfinity);
            double width = 0;
            foreach (UIElement child in InternalChildren) {
                child.Measure(inner);
                width = Math.Max(width, child.DesiredSize.Width);
            }
            double natural = current == null ? 0 : current.DesiredSize.Height;
            if (Double.IsNaN(target) || snapNext || !CanAnimate()) {
                snapNext = false;
                if (animating) StopHeight();
                target = natural;
            } else if (Math.Abs(natural - target) > 0.5) {
                double from = Shown();
                target = natural;
                if (Math.Abs(from - natural) > 0.5) StartHeight(from, natural);
                else if (animating) StopHeight();
            }
            return new Size(width, animating ? Shown() : natural);
        }

        protected override Size ArrangeOverride(Size final)
        {
            foreach (UIElement child in InternalChildren)
                child.Arrange(new Rect(0, 0, final.Width, Math.Max(child.DesiredSize.Height, 0)));
            return final;
        }

        // The animation starts after this layout pass, so it never changes a value mid-measure.
        void StartHeight(double from, double to)
        {
            animating = true;
            start = from;
            int run = ++generation;
            Dispatcher.BeginInvoke((Action)delegate {
                if (run != generation) return;
                var grow = new DoubleAnimation(from, to, TimeSpan.FromMilliseconds(Duration(from, to))) {
                    EasingFunction = new CubicEase { EasingMode = EasingMode.EaseOut } };
                grow.Completed += delegate { if (run == generation) FinishHeight(); };
                BeginAnimation(ShownHeightProperty, grow);
            }, DispatcherPriority.Render);
        }
        void StopHeight()
        {
            generation++;
            animating = false;
            Dispatcher.BeginInvoke((Action)delegate { if (!animating) BeginAnimation(ShownHeightProperty, null); }, DispatcherPriority.Render);
        }
        // The animation ended: the page's own height takes over again.
        internal void FinishHeight()
        {
            generation++;
            animating = false;
            BeginAnimation(ShownHeightProperty, null);
            InvalidateMeasure();
        }

        internal static void Test()
        {
            bool motion = false;
            var host = new PageHost { CanAnimate = delegate { return motion; } };
            var a = new Border { Height = 100 }; var b = new Border { Height = 240 };
            host.Show(a, 0);
            host.InvalidateMeasure(); host.Measure(new Size(300, Double.PositiveInfinity));
            if (host.DesiredSize.Height != 100) throw new Exception("The page host must take the current page's height.");
            host.Show(b, 1);
            host.InvalidateMeasure(); host.Measure(new Size(300, Double.PositiveInfinity));
            if (host.DesiredSize.Height != 240 || a.Visibility != Visibility.Collapsed || b.Visibility != Visibility.Visible || a.IsHitTestVisible)
                throw new Exception("Without animations a page switch must snap to the new page's height and hide the old page.");
            b.Height = 60;
            host.InvalidateMeasure(); host.Measure(new Size(300, Double.PositiveInfinity));
            if (host.DesiredSize.Height != 60) throw new Exception("A page whose content shrinks must shrink the host.");
            // With animations the host starts from the old height and only reaches the new one at the end.
            motion = true;
            b.Height = 200;
            host.InvalidateMeasure(); host.Measure(new Size(300, Double.PositiveInfinity));
            if (!host.Animating || host.DesiredSize.Height != 60) throw new Exception("An animated height change must start from the old height, not jump.");
            b.Height = 120;
            host.InvalidateMeasure(); host.Measure(new Size(300, Double.PositiveInfinity));
            if (!host.Animating || host.DesiredSize.Height != 60) throw new Exception("A retarget mid-animation must continue from the shown height.");
            host.FinishHeight();
            host.InvalidateMeasure(); host.Measure(new Size(300, Double.PositiveInfinity));
            if (host.Animating || host.DesiredSize.Height != 120) throw new Exception("When the animation ends the host must rest at the page's height.");
            host.Show(a, -1);
            host.InvalidateMeasure(); host.Measure(new Size(300, Double.PositiveInfinity));
            if (host.Current != a || !host.Animating || host.DesiredSize.Height != 120 || b.IsHitTestVisible)
                throw new Exception("Going back must ease from the picker's height to the main page's.");
            motion = false;
            host.InvalidateMeasure(); host.Measure(new Size(300, Double.PositiveInfinity));
            if (host.Animating || host.DesiredSize.Height != 100) throw new Exception("Hiding the panel must snap the height.");
            if (Duration(0, 0) != 150 || Duration(0, 2000) != 280 || !(Duration(0, 100) < Duration(0, 250)))
                throw new Exception("Page height animations must scale with distance within 150-280 ms.");
        }
    }

    // Shared look for the control center: the tiles' fill and strokes come from the panel palette
    // (ink, accent, line), the corners from its radius, the icon font is Windows 11's with the
    // older MDL2 font as fallback.
    internal sealed class ControlLook
    {
        internal readonly PanelWindow Panel;
        internal readonly Brush Fill, Card, Line, OnInk;
        internal readonly double Corner;
        internal readonly bool Motion;
        internal static readonly FontFamily Icons = new FontFamily("Segoe Fluent Icons, Segoe MDL2 Assets");
        readonly Dictionary<string, ControlTemplate> templates = new Dictionary<string, ControlTemplate>();
        readonly Dictionary<string, Style> focus = new Dictionary<string, Style>();

        internal ControlLook(PanelWindow panel)
        {
            Panel = panel;
            Motion = panel.Animate;
            Corner = Math.Min(12, panel.Radius);
            Line = (Brush)panel.FindResource("PanelLine");
            bool hc = SystemParameters.HighContrast;
            Fill = hc ? SystemColors.ControlBrush : Alpha(panel.Ink, 0x1A);
            Card = hc ? Brushes.Transparent : Alpha(panel.Ink, 0x0B);
            OnInk = hc ? SystemColors.HighlightTextBrush : Contrast(panel.Accent, panel.Ink, panel.Surface);
        }

        internal static Brush Alpha(Brush brush, byte alpha)
        {
            var solid = brush as SolidColorBrush;
            if (solid == null) return brush;
            var b = new SolidColorBrush(Color.FromArgb((byte)(alpha * solid.Color.A / 255), solid.Color.R, solid.Color.G, solid.Color.B));
            b.Freeze();
            return b;
        }
        internal static double Luminance(Color c)
        {
            Func<double, double> linear = v => { v /= 255; return v <= 0.03928 ? v / 12.92 : Math.Pow((v + 0.055) / 1.055, 2.4); };
            return 0.2126 * linear(c.R) + 0.7152 * linear(c.G) + 0.0722 * linear(c.B);
        }
        internal static double Ratio(Color a, Color b)
        {
            double x = Luminance(a), y = Luminance(b);
            return (Math.Max(x, y) + 0.05) / (Math.Min(x, y) + 0.05);
        }
        // The palette colour (ink or panel) that reads best on a fill, so text on an accent tile stays legible.
        internal static Brush Contrast(Brush fill, Brush first, Brush second)
        {
            var f = fill as SolidColorBrush; var a = first as SolidColorBrush; var b = second as SolidColorBrush;
            if (f == null || a == null || b == null) return first;
            return Ratio(f.Color, a.Color) >= Ratio(f.Color, b.Color) ? first : second;
        }

        static string Number(double value) { return value.ToString("0.##", CultureInfo.InvariantCulture); }
        static string Corners(CornerRadius r) { return Number(r.TopLeft) + "," + Number(r.TopRight) + "," + Number(r.BottomRight) + "," + Number(r.BottomLeft); }

        // A button template with smooth hover and press veils drawn in the button's own ink, so the
        // same template works on plain, filled and accent backgrounds.
        internal ControlTemplate Template(CornerRadius corners)
        {
            string key = Corners(corners);
            ControlTemplate template;
            if (templates.TryGetValue(key, out template)) return template;
            string duration = Motion ? "0:0:0.12" : "0:0:0";
            string markup = @"<ControlTemplate xmlns='http://schemas.microsoft.com/winfx/2006/xaml/presentation' xmlns:x='http://schemas.microsoft.com/winfx/2006/xaml' TargetType='ButtonBase'>
              <Grid x:Name='root' Background='Transparent' RenderTransformOrigin='0.5,0.5'>
                <Border Background='{TemplateBinding Background}' BorderBrush='{TemplateBinding BorderBrush}' BorderThickness='{TemplateBinding BorderThickness}' CornerRadius='CORNERS'/>
                <Border x:Name='hover' Background='{TemplateBinding Foreground}' Opacity='0' CornerRadius='CORNERS' IsHitTestVisible='False'/>
                <Border x:Name='press' Background='{TemplateBinding Foreground}' Opacity='0' CornerRadius='CORNERS' IsHitTestVisible='False'/>
                <ContentPresenter Margin='{TemplateBinding Padding}' HorizontalAlignment='{TemplateBinding HorizontalContentAlignment}' VerticalAlignment='{TemplateBinding VerticalContentAlignment}' RecognizesAccessKey='False'/>
              </Grid>
              <ControlTemplate.Triggers>
                <Trigger Property='IsMouseOver' Value='True'>
                  <Trigger.EnterActions><BeginStoryboard><Storyboard><DoubleAnimation Storyboard.TargetName='hover' Storyboard.TargetProperty='Opacity' To='0.08' Duration='DURATION'/></Storyboard></BeginStoryboard></Trigger.EnterActions>
                  <Trigger.ExitActions><BeginStoryboard><Storyboard><DoubleAnimation Storyboard.TargetName='hover' Storyboard.TargetProperty='Opacity' To='0' Duration='DURATION'/></Storyboard></BeginStoryboard></Trigger.ExitActions>
                </Trigger>
                <Trigger Property='IsPressed' Value='True'>
                  <Setter TargetName='press' Property='Opacity' Value='0.08'/>
                  <Setter TargetName='root' Property='RenderTransform'><Setter.Value><ScaleTransform ScaleX='0.975' ScaleY='0.975'/></Setter.Value></Setter>
                </Trigger>
                <Trigger Property='IsEnabled' Value='False'><Setter TargetName='root' Property='Opacity' Value='0.45'/></Trigger>
              </ControlTemplate.Triggers>
            </ControlTemplate>";
            template = (ControlTemplate)XamlReader.Parse(markup.Replace("CORNERS", key).Replace("DURATION", duration));
            templates[key] = template;
            return template;
        }
        // Keyboard focus draws a ring in the panel's ink around the control (never on mouse clicks).
        internal Style FocusRing(CornerRadius corners)
        {
            string key = Corners(corners);
            Style style;
            if (focus.TryGetValue(key, out style)) return style;
            string markup = @"<Style xmlns='http://schemas.microsoft.com/winfx/2006/xaml/presentation'><Setter Property='Control.Template'><Setter.Value><ControlTemplate>
                <Border Margin='-3' BorderBrush='{DynamicResource PanelInk}' BorderThickness='2' CornerRadius='CORNERS' SnapsToDevicePixels='True'/>
                </ControlTemplate></Setter.Value></Setter></Style>";
            style = (Style)XamlReader.Parse(markup.Replace("CORNERS", key));
            focus[key] = style;
            return style;
        }
        internal void Dress(ButtonBase button, CornerRadius corners)
        {
            button.Template = Template(corners);
            button.FocusVisualStyle = FocusRing(corners);
        }
        // A square icon button (mute, chevrons, footer buttons, the picker's back arrow).
        internal Button IconButton(string glyph, string name, Action click, double size = 34, double glyphSize = 15)
        {
            var b = new Button { Content = glyph, FontFamily = Icons, FontSize = glyphSize, Width = size, Height = size, Padding = new Thickness(0),
                Margin = new Thickness(0), Background = Brushes.Transparent, BorderThickness = new Thickness(0), Foreground = Panel.Ink,
                HorizontalContentAlignment = HorizontalAlignment.Center, VerticalContentAlignment = VerticalAlignment.Center, ToolTip = name };
            System.Windows.Automation.AutomationProperties.SetName(b, name);
            Dress(b, new CornerRadius(Math.Min(Corner, size / 2)));
            if (click != null) b.Click += delegate { click(); };
            return b;
        }
        // A text button in the panel's tile fill, for actions such as Connect.
        internal Button TextButton(string label, Action click, bool primary = false)
        {
            var b = new Button { Content = label, Padding = new Thickness(14, 6, 14, 6), Margin = new Thickness(0, 2, 0, 2), FontSize = 13,
                Background = primary ? Panel.Accent : Fill, Foreground = primary ? OnInk : Panel.Ink, BorderBrush = primary ? Panel.Accent : Line,
                BorderThickness = new Thickness(1), MinWidth = 88, HorizontalContentAlignment = HorizontalAlignment.Center };
            Dress(b, new CornerRadius(Math.Min(Corner, 8)));
            if (click != null) b.Click += delegate { click(); };
            return b;
        }
        internal static TextBlock Glyph(string glyph, double size, Brush ink)
        {
            var text = new TextBlock { Text = glyph, FontFamily = Icons, FontSize = size,
                VerticalAlignment = VerticalAlignment.Center, HorizontalAlignment = HorizontalAlignment.Center };
            if (ink != null) text.Foreground = ink;   // otherwise it follows its button's ink
            return text;
        }

        internal static void Test(PanelWindow panel)
        {
            var look = new ControlLook(panel);
            var black = new SolidColorBrush(Colors.Black); var white = new SolidColorBrush(Colors.White);
            if (Contrast(new SolidColorBrush(Color.FromRgb(240, 220, 120)), white, black) != black ||
                Contrast(new SolidColorBrush(Color.FromRgb(20, 60, 140)), white, black) != white)
                throw new Exception("Text on an accent tile must use the palette colour with more contrast.");
            var half = Alpha(new SolidColorBrush(Color.FromArgb(128, 10, 20, 30)), 128) as SolidColorBrush;
            if (half == null || half.Color.A != 64 || half.Color.R != 10) throw new Exception("Derived fills must keep the palette colour.");
            var button = look.IconButton("", "Settings", null);
            if (button.Template == null || look.Template(new CornerRadius(4)) != look.Template(new CornerRadius(4)) || button.FocusVisualStyle == null)
                throw new Exception("Control center buttons must share their rounded template.");
        }
    }
}
