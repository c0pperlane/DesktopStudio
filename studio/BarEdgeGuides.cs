using System;
using System.Windows;

namespace DesktopStudio
{
    // With the "work" reference, every side measures from the inner edge of the bar or dock on it:
    // the top bar's bottom edge, the dock's top edge (or its inner side edge), reserved or not. For a
    // floating bar that is the visible face's outer edge, so a 16 DIP padding leaves 16 DIP of
    // wallpaper between the bar and the widget. Positions stay relative to the work area, so widgets
    // never move when a bar changes. Mirrors the runtime's barInsets (main.cpp).
    internal struct BarInsets
    {
        // DIPs from the area's left/top edge; NaN where no bar intrudes on that side.
        internal double Left,Top,Right,Bottom;
        internal static BarInsets None{get{return new BarInsets{Left=Double.NaN,Top=Double.NaN,Right=Double.NaN,Bottom=Double.NaN};}}
    }

    internal sealed partial class Editor
    {
        // The visible extent of a bar surface on the previewed display, in DIPs.
        Rect BarExtent(string surface,string skipId)
        {
            BarFace face;
            if(barFaces.TryGetValue(surface,out face) && !face.Bounds.IsEmpty && face.Art.Visibility==Visibility.Visible)
                return new Rect(face.Bounds.X/ratio,face.Bounds.Y/ratio,face.Bounds.Width/ratio,face.Bounds.Height/ratio);
            var band=Rect.Empty;
            foreach(var w in Format.Each(layout)){
                string id=Format.S(w,"id");Rect r;
                if(id==skipId || Format.S(w,"surface")!=surface || !bounds.TryGetValue(id,out r) || r.IsEmpty)continue;
                band.Union(new Rect(r.X/ratio,r.Y/ratio,r.Width/ratio,r.Height/ratio));
            }
            return band;
        }

        BarInsets BarInsetsFor(string reference,Rect area,string skipId=null)
        {
            var insets=BarInsets.None;
            if(reference=="screen")return insets;
            foreach(string surface in new[]{"top","dock"}){
                var band=BarExtent(surface,skipId);
                if(band.IsEmpty || band.Width<=0 || band.Height<=0)continue;
                string edge=surface=="top"?"top":Format.Edge(layout,surface);
                if(edge=="top"){
                    double v=band.Bottom-area.Top;
                    if(v>.5 && v<area.Height && band.Top<area.Top+area.Height/2)insets.Top=Double.IsNaN(insets.Top)?v:Math.Max(insets.Top,v);
                }else if(edge=="bottom"){
                    double v=band.Top-area.Top;
                    if(v>0 && v<area.Height-.5 && band.Bottom>area.Top+area.Height/2)insets.Bottom=Double.IsNaN(insets.Bottom)?v:Math.Min(insets.Bottom,v);
                }else if(edge=="left"){
                    double v=band.Right-area.Left;
                    if(v>.5 && v<area.Width && band.Left<area.Left+area.Width/2)insets.Left=Double.IsNaN(insets.Left)?v:Math.Max(insets.Left,v);
                }else if(edge=="right"){
                    double v=band.Left-area.Left;
                    if(v>0 && v<area.Width-.5 && band.Right>area.Left+area.Width/2)insets.Right=Double.IsNaN(insets.Right)?v:Math.Min(insets.Right,v);
                }
            }
            return insets;
        }
    }
}
