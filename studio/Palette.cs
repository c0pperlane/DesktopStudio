using System;
using System.Collections.Generic;
using System.ComponentModel;
using System.Linq;
using System.Text.RegularExpressions;
using System.Windows;
using System.Windows.Media;

namespace DesktopStudio
{
    internal static class Palette
    {
        static readonly Dictionary<string,SolidColorBrush> brushes=new Dictionary<string,SolidColorBrush>(StringComparer.OrdinalIgnoreCase);
        static readonly Dictionary<string,Color> original=new Dictionary<string,Color>(StringComparer.OrdinalIgnoreCase);
        static bool attached;
        internal static Brush Get(string hex)
        {
            SolidColorBrush result;
            if(!brushes.TryGetValue(hex,out result)){
                var color=(Color)ColorConverter.ConvertFromString(hex);
                original[hex]=color;
                result=new SolidColorBrush(Map(color));brushes[hex]=result;
            }
            return result;
        }
        internal static Brush InkOn(string background)
        {
            // WCAG contrast picks the ink, so mid-tone accents still get readable text.
            return Get(Wcag.Ink(background));
        }
        internal static Brush Tint(string a,string b,double weight)
        {
            return Get(TintHex(a,b,weight));
        }
        internal static string TintHex(string a,string b,double weight)
        {
            var first=(Color)ColorConverter.ConvertFromString(a);var second=(Color)ColorConverter.ConvertFromString(b);
            return String.Format("#{0:X2}{1:X2}{2:X2}",(byte)(first.R+(second.R-first.R)*weight),(byte)(first.G+(second.G-first.G)*weight),(byte)(first.B+(second.B-first.B)*weight));
        }
        static Color Map(Color color)
        {
            if(!SystemParameters.HighContrast)return color;
            int light=(color.R*30+color.G*59+color.B*11)/100;
            if(light>120)return SystemColors.WindowTextColor;
            if(light>75)return SystemColors.HighlightColor;
            if(light>51)return SystemColors.ActiveBorderColor;
            return SystemColors.WindowColor;
        }
        internal static string Prepare(string xaml)
        {
            // The templates and code-built controls share these mutable brushes when Windows changes accessibility settings.
            var colors = new HashSet<string>();
            // One icon font everywhere: Segoe Fluent Icons with the MDL2 fallback.
            xaml=xaml.Replace("FontFamily=\"Segoe MDL2 Assets\"","FontFamily=\""+StudioIcons.FamilyName+"\"");
            string dynamic=Regex.Replace(xaml,@"(?<key>Foreground|Background|BorderBrush|Stroke|Fill|SelectionBrush|CaretBrush|Value)=""(?<color>#[0-9A-Fa-f]{6}|White)""",m=>{
                string color=m.Groups["color"].Value.ToUpperInvariant();
                if(color=="WHITE")color="#FFFFFF";
                colors.Add(color);return m.Groups["key"].Value+"=\"{DynamicResource StudioBrush"+color.Substring(1)+"}\"";
            });
            foreach(string c in colors)Get(c);
            return dynamic;
        }
        static void SetStrokeWidths(Window window,DpiScale dpi)
        {
            // Pens are centered on their path. Whole device pixels keep their weight consistent
            // when Windows moves the editor to a monitor at another scale.
            double scale=dpi.DpiScaleX;
            double normal=Math.Max(1,Math.Round(1.5*scale,MidpointRounding.AwayFromZero))/scale;
            double focus=Math.Max(1,Math.Round(2*scale,MidpointRounding.AwayFromZero))/scale;
            window.Resources["ControlBorderWidth"]=new Thickness(normal);
            window.Resources["FocusBorderWidth"]=new Thickness(focus);
            window.Resources["ControlPenWidth"]=normal;
            window.Resources["FocusPenWidth"]=focus;
        }
        internal static void Attach(Window window)
        {
            SetStrokeWidths(window,VisualTreeHelper.GetDpi(window));
            window.SourceInitialized+=delegate{SetStrokeWidths(window,VisualTreeHelper.GetDpi(window));};
            window.DpiChanged+=delegate(object sender,DpiChangedEventArgs e){SetStrokeWidths(window,e.NewDpi);};
            foreach(var item in brushes.ToArray())window.Resources["StudioBrush"+item.Key.Substring(1).ToUpperInvariant()]=item.Value;
            window.Resources["dim"]=Get("#BABABA");
            if(attached)return;
            attached=true;
            SystemParameters.StaticPropertyChanged+=delegate(object sender,PropertyChangedEventArgs e){
                if(e.PropertyName!="HighContrast" && !String.IsNullOrEmpty(e.PropertyName))return;
                foreach(var item in brushes.ToArray()){
                    if(!item.Value.IsFrozen)item.Value.Color=Map(original[item.Key]);
                }
            };
        }
    }
}

