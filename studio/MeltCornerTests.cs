using System;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Media;
using System.Windows.Media.Imaging;
using Json=System.Collections.Generic.Dictionary<string,object>;

namespace DesktopStudio
{
    internal sealed partial class Editor
    {
        static void TestCornerPixels(string edge,CornerEnds ends,bool backing,double dpi)
        {
            bool side=Format.Vertical(edge);
            const int length=132,depth=40,offset=16;
            int w=side?depth:length,h=side?length:depth;
            var theme=Format.Skin("Midnight");theme["background"]="#185A32";theme["border"]="#FFFFFF";
            theme["finish"]="outline";theme["accent"]="#FFFFFF";theme["radius"]=24;
            var panel=new Canvas{Width=w+offset*2,Height=h+offset*2};
            var art=new WidgetArt(Format.Widget("spacer","dock","left",w,h),theme,true,w,h,DateTime.Now){
                Width=w,Height=h,SharedBacking=backing};
            art.SetAttachment(edge,"melt",ends,true);
            panel.Children.Add(art);Canvas.SetLeft(art,offset);Canvas.SetTop(art,offset);
            VisualTreeHelper.SetRootDpi(panel,new DpiScale(dpi,dpi));
            panel.Measure(new Size(panel.Width,panel.Height));panel.Arrange(new Rect(0,0,panel.Width,panel.Height));panel.UpdateLayout();
            int width=(int)(panel.Width*dpi),height=(int)(panel.Height*dpi);
            var image=new RenderTargetBitmap(width,height,96*dpi,96*dpi,PixelFormats.Pbgra32);
            image.Render(panel);var pixels=new byte[width*height*4];image.CopyPixels(pixels,width*4,0);
            Func<double,double,Point> at=(u,v)=>edge=="left"?new Point(v,u):edge=="right"?new Point(w-v,u):
                edge=="top"?new Point(u,v):new Point(u,h-v);
            Func<Point,int,int> channel=(p,c)=>pixels[4*((int)Math.Floor((p.Y+offset)*dpi)*width+(int)Math.Floor((p.X+offset)*dpi))+c];
            for(int pass=0;pass<2;pass++){
                bool start=pass==0,joined=(ends&(start?CornerEnds.Start:CornerEnds.End))!=0;
                var tip=at(start?1:length-1,depth+1);
                var gap=at(start?8:length-8,depth+8);
                var wall=at(start?.5:length-.5,depth*.5);
                bool projects=joined && !SystemParameters.HighContrast;
                if((channel(tip,3)>180)!=projects || art.ContainsFace(tip,w,h)!=projects || channel(gap,3)>5 || art.ContainsFace(gap,w,h))
                    throw new Exception("Melt return paint and hit region differ on "+edge+", "+ends+", "+dpi+"×.");
                if(art.IntersectsSelection(new Rect(tip.X,tip.Y,.1,.1),new Rect(0,0,w,h))!=projects)
                    throw new Exception("Selection box misses a projected Melt return on "+edge+".");
                if(joined && (channel(wall,3)<245 || (!SystemParameters.HighContrast && channel(wall,2)>70)))
                    throw new Exception("Painted seam at a monitor wall on "+edge+" ("+ends+").");
            }
        }
        void TestMeltCorners()
        {
            TestAttachedTaskbarAtScreenBorder();
            const CornerEnds both=CornerEnds.Start|CornerEnds.End;
            foreach(string edge in new[]{"top","bottom","left","right"}){
                foreach(var ends in new[]{CornerEnds.None,CornerEnds.Start,CornerEnds.End,both})
                    foreach(double dpi in new[]{1.0,1.25,1.5,2.0})TestCornerPixels(edge,ends,ends==both,dpi);
                bool side=Format.Vertical(edge);
                double w=side?36:360,h=side?240:36;
                var noDepth=EdgeShape.Contour(edge,"melt",w,h,22,0,true,both,false);
                AssertDrag(noDepth.Bounds==new Rect(0,0,w,h),"corner fill stays in logical depth when no return fits");
            }
            AssertDrag(MeltScreenEnds("top",MonitorSides.All&~MonitorSides.Left)==CornerEnds.End &&
                MeltScreenEnds("right",MonitorSides.All&~MonitorSides.Right)==CornerEnds.None &&
                PlacedMeltEnds("top",both,new Rect(0,12,100,32),300,180,1)==CornerEnds.None &&
                PlacedMeltEnds("left",both,new Rect(0,42,40,138),300,180,1)==CornerEnds.End &&
                PlacedMeltEnds("bottom",both,new Rect(0,144,300,36),300,180,1)==both,"contact requires both physical monitor boundaries");

            var old=layout;string monitor=displaySizes[MonitorIndex].Item1;
            MonitorContact contact;bool known=displaySides.TryGetValue(monitor,out contact);
            try{
                layout=Format.Parse(Format.JsonText(layout));displaySides[monitor]=new MonitorContact{Available=MonitorSides.All};
                layout["topBarEdgeStyle"]="melt";var list=Format.Widgets(layout);list.Clear();
                var app=Format.Widget("launcher","top","left",120,40);var peer=Format.Widget("clock","top","left",120,40);
                list.Add(app);list.Add(peer);Paint();
                string a=Format.S(app,"id"),b=Format.S(peer,"id");
                // Select first: choosing a new item refreshes the display list and would drop the injected contact.
                selected=a;mode="layout";
                AssertDrag(artwork[a].Ends==CornerEnds.Start && artwork[b].Ends==CornerEnds.None,"only the touching Melt widget joins the corner");
                var r=bounds[a];var tail=new Point(r.Left+ratio,SystemParameters.HighContrast?r.Top+ratio:r.Bottom+ratio);
                AssertDrag(StartPreviewDrag(tail)&&drag!=null && drag.Id==a,"projected corner can start a drag");
                var canvas=Get<Canvas>("PreviewCanvas");UpdatePreviewDrag(new Point(canvas.Width*.52,ratio*8));
                AssertDrag(drag.BarArt.Ends==CornerEnds.None && artwork[b].Ends==CornerEnds.Start,"live drag transfers the joined corner");
                CancelPreviewDrag();
                AssertDrag(artwork[a].Ends==CornerEnds.Start && artwork[b].Ends==CornerEnds.None,"cancel restores joined corners");
                layout["topBarBackdrop"]="continuous";layout["dockEdgeStyle"]="melt";
                layout["dynamicIsland"]=new Json{{"enabled",true}};
                app["group"]="center";list.Remove(peer);
                foreach(string side in new[]{"left","right"}){
                    layout["dockEdge"]=side;
                    var sidebar=Format.Widget("clock","dock","left",48,90);list.Add(sidebar);Paint();
                    var band=barFaces["top"].Bounds;
                    var area=BarCanvasArea("top","melt");
                    AssertDrag(Math.Abs(band.Top-area.Top)<.001 && barFaces["top"].Art.Ends==both,
                        "center-only shared Melt bar stays attached at both top corners");
                    double scale=displaySizes[MonitorIndex].Item4;
                    int radius=Format.N(Format.EffectiveTheme(layout,null),"radius",22);
                    double shoulder=SystemParameters.HighContrast?0:EdgeShape.Shoulder("top","melt",band.Width/ratio,band.Height/ratio,radius,false);
                    double safe=band.Bottom+(Math.Ceiling(shoulder*scale)/scale+2)*ratio;
                    AssertDrag(bounds[Format.S(sidebar,"id")].Top>=safe-.001,"side dock clears shared Melt backing return at "+side);
                    list.Remove(sidebar);
                }
            }finally{
                CancelPreviewDrag();layout=old;if(known)displaySides[monitor]=contact;else displaySides.Remove(monitor);
                Paint();
            }
        }
        void TestAttachedTaskbarAtScreenBorder()
        {
            var originalLayout=layout;
            var priorSelection=new System.Collections.Generic.List<string>(selectedIds);
            int index=MonitorIndex;
            var originalDisplay=displaySizes[index];
            string device=originalDisplay.Item1;
            PreviewDisplayAreas priorAreas;
            bool hadAreas=displayAreas.TryGetValue(device,out priorAreas);
            MonitorContact priorContact;
            bool hadContact=displaySides.TryGetValue(device,out priorContact);
            try{
                layout=Format.Parse(Format.JsonText(layout));
                foreach(string k in new[]{"dockEdgeGap","dockThickness","dockRadius","dockItemHeight"})layout.Remove(k);
                var widgets=Format.Widgets(layout);widgets.Clear();
                var item=Format.Widget("tasks","dock","center",160,40);
                widgets.Add(item);
                string id=Format.S(item,"id");
                var screen=new System.Drawing.Rectangle(-1600,-100,1200,800);
                foreach(int dpi in new[]{96,120,144,192}){
                    double scale=dpi/96.0;
                    displaySizes[index]=Tuple.Create(device,LogicalDip(1200/scale),LogicalDip(800/scale),scale);
                    foreach(string edge in new[]{"bottom","left","right"}){
                        layout["dockEdge"]=edge;
                        foreach(int gap in new[]{2,48}){
                            var bars=screen;
                            if(edge=="bottom")bars.Height-=gap;
                            else {bars.Width-=gap;if(edge=="left")bars.X+=gap;}
                            var work=System.Drawing.Rectangle.Inflate(bars,-12,-12);
                            var hidden=edge=="left"?MonitorSides.Left:edge=="right"?MonitorSides.Right:MonitorSides.Bottom;
                            displayAreas[device]=new PreviewDisplayAreas(screen,bars,work,(uint)dpi,(uint)dpi);
                            displaySides[device]=MonitorWorkArea.Contact(screen,bars,hidden);
                            foreach(string style in new[]{"flush","melt","floating"}){
                                layout["dockEdgeStyle"]=style;
                                foreach(string backing in new[]{"islands","continuous"}){
                                    layout["dockBackdrop"]=backing;
                                    Paint();
                                    var at=backing=="continuous"?barFaces["dock"].Bounds:bounds[id];
                                    var monitor=PlacementArea("screen");
                                    double distance=edge=="bottom"?monitor.Height-at.Bottom/ratio:
                                        edge=="right"?monitor.Width-at.Right/ratio:at.Left/ratio;
                                    double expected=style=="floating"?gap/scale+6:gap<=2?0:gap/scale;
                                    AssertDrag(Math.Abs(distance-expected)<.0001,
                                        "taskbar screen-border gap on "+edge+" "+style+" "+backing+" "+dpi+" DPI: "+distance+" vs "+expected);
                                    var workReference=PlacementArea("work");
                                    // Desktop widgets measure from the area before Desktop Studio's bars reserve space.
                                    AssertDrag(Math.Abs(workReference.Left-(bars.Left-screen.Left)/scale)<.0001 &&
                                        Math.Abs(workReference.Bottom-(bars.Bottom-screen.Top)/scale)<.0001,
                                        "edge attachment preserves the desktop work reference");
                                }
                            }
                        }
                    }
                }
                layout["dockEdge"]="bottom";layout["dockEdgeStyle"]="melt";layout["dockBackdrop"]="continuous";
                layout["matchWindowsTaskbarSize"]=true;
                foreach(int dpi in new[]{96,120,144,192}){
                    double scale=dpi/96.0;int nativePixels=(int)(48*scale);
                    displaySizes[index]=Tuple.Create(device,LogicalDip(screen.Width/scale),LogicalDip(screen.Height/scale),scale);
                    displayAreas[device]=new PreviewDisplayAreas(screen,screen,screen,(uint)dpi,(uint)dpi);
                    var native=MonitorWorkArea.Contact(screen,screen,MonitorSides.None);
                    native.NativeTaskbarPixels=nativePixels;displaySides[device]=native;
                    Paint();
                    var band=barFaces["dock"].Bounds;
                    double width=band.Width/ratio,height=band.Height/ratio;
                    double corner=Format.N(Format.EffectiveTheme(layout,null),"radius",22);
                    var contour=EdgeShape.Contour("bottom","melt",width,height,corner,0,false,CornerEnds.Start|CornerEnds.End);
                    double painted=SystemParameters.HighContrast?height:contour.Bounds.Height;
                    AssertDrag(Math.Abs(painted*scale-nativePixels)<.001,"native shared Melt dock includes its corner returns at "+dpi+" DPI");
                }
                layout.Remove("matchWindowsTaskbarSize");
                foreach(int gap in new[]{0,1,2,3}){
                    var before=screen;before.Height-=gap;
                    var hidden=MonitorSides.Bottom|MonitorSides.Left;
                    displaySides[device]=MonitorWorkArea.Contact(screen,before,hidden);
                    displayAreas[device]=new PreviewDisplayAreas(screen,before,before,192,192);
                    AssertDrag(MeltScreenEnds("bottom")==(gap<=2?CornerEnds.End:CornerEnds.None),
                        "Melt only joins the attachment edge and an unreserved neighboring side");
                    displaySides[device]=MonitorWorkArea.Contact(screen,before,MonitorSides.None);
                    AssertDrag(Math.Abs(BarArea("bottom","flush").Bottom-(800-gap)/2.0)<.0001,
                        "a small genuine reservation is preserved when auto-hide is off");
                }
                var shellStrip=screen;shellStrip.Height-=2;
                displayAreas[device]=new PreviewDisplayAreas(screen,shellStrip,shellStrip,192,192);
                displaySides[device]=MonitorWorkArea.Contact(screen,shellStrip,MonitorSides.Bottom);
                layout["dockEdge"]="bottom";layout["dockEdgeStyle"]="melt";layout["dockBackdrop"]="islands";
                selected=id;Paint();
                var itemBounds=bounds[id];
                var grip=GripCenter(item,itemBounds);
                AssertDrag(StartPreviewDrag(grip)&&drag.Resize,"start resizing the attached taskbar");
                UpdatePreviewDrag(new Point(grip.X+8,grip.Y-7));
                AssertDrag(Math.Abs(drag.Proposed.Bottom/ratio-400)<.0001,
                    "resize ghost stays flush to the monitor while dragging");
                CancelPreviewDrag();
            }finally{
                CancelPreviewDrag();
                selectedIds.Clear();selectedIds.UnionWith(priorSelection);
                layout=originalLayout;displaySizes[index]=originalDisplay;
                if(hadContact)displaySides[device]=priorContact;else displaySides.Remove(device);
                if(hadAreas)displayAreas[device]=priorAreas;else displayAreas.Remove(device);
                Paint();
            }
        }
    }
}
