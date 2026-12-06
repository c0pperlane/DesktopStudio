using System;
using System.Windows;
using System.Windows.Controls;

namespace DesktopStudio
{
    internal sealed partial class Editor
    {
        static void TestPreviewHitContours()
        {
            var theme=Format.Skin("Midnight");
            theme["radius"]=20;
            foreach(bool compact in new[]{false,true})
            foreach(double zoom in new[]{.4,1,1.5}){
                var item=Format.Widget("launcher",compact?"top":"desktop","left",100,40);
                var art=new WidgetArt(item,theme,compact,100,40,DateTime.Now);
                var placement=new Rect(12,23,100*zoom,40*zoom);
                var corner=new Point(zoom,zoom);
                AssertDrag(!art.ContainsFace(corner,placement.Width,placement.Height),"floating corner passes the pointer through");
                AssertDrag(art.ContainsFace(new Point(50*zoom,zoom),placement.Width,placement.Height),"floating face includes the middle of the rim");
                AssertDrag(!art.IntersectsSelection(new Rect(12,23,zoom,zoom),placement),"marquee in an empty corner misses");
                AssertDrag(art.IntersectsSelection(new Rect(12+48*zoom,23,4*zoom,3*zoom),placement),"marquee crossing a rim selects the face");
            }
        }
        void TestSharedHover()
        {
            var canvas=new Canvas();
            var theme=Format.Skin("Midnight");theme["radius"]=20;
            var shared=Format.Preset(Format.Presets[0]);shared["topBarBackdrop"]="continuous";
            var placement=new Rect(10,10,100,40);
            var barArt=new WidgetArt(Format.Widget("spacer","top","left",100,40),theme,true,100,40,DateTime.Now){SharedBacking=true};
            var button=new WidgetArt(Format.Widget("launcher","top","left",50,40),theme,true,50,40,DateTime.Now);
            button.SetBarMaterial(shared,"top");
            var slot=new Rect(placement.X,placement.Y,50,40);
            var inside=new Point(30,25);var corner=new Point(11,11);var empty=new Point(85,28);
            BarFace previous;
            bool hadBar=barFaces.TryGetValue("top",out previous);
            ShowPointedItem(Get<Canvas>("PreviewCanvas"),null);
            try{
                barFaces["top"]=new BarFace{Art=barArt,Bounds=placement};
                bounds.Add(button.ItemId,slot);
                canvas.Children.Add(button);
                AssertDrag(PointedItemAt(canvas,inside)==button && PointedItemAt(canvas,corner)==null &&
                    PointedItemAt(canvas,empty)==null,"shared item hits its slot intersected with the bar");
                AssertDrag(!IntersectsPreviewItem(button,slot,new Rect(corner,new Size(1,1))) &&
                    IntersectsPreviewItem(button,slot,new Rect(inside,new Size(1,1))),"shared marquee follows the backing");
                ShowPointedItem(canvas,button);
                var highlight=pointerHighlight.Data;
                AssertDrag(highlight.FillContains(inside) && !highlight.FillContains(corner) && !highlight.FillContains(empty),
                    "shared hover tint stops at the bar contour and the neighboring slot");
                ShowPointedItem(canvas,button);
                AssertDrag(highlight==pointerHighlight.Data,"pointer movement within a button retains its hover geometry");
            }finally{
                ShowPointedItem(canvas,null);
                bounds.Remove(button.ItemId);
                if(hadBar)barFaces["top"]=previous;else barFaces.Remove("top");
            }
        }
    }
}
