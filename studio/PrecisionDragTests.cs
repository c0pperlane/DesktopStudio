using System;
using System.Linq;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Input;
using Json = System.Collections.Generic.Dictionary<string, object>;

namespace DesktopStudio
{
    // Self-tests for precision placement (PrecisionDrag.cs) and bar inner edges (BarEdgeGuides.cs),
    // run from TestLiveEditor with a simulated clock.
    internal sealed partial class Editor
    {
        static Json SnapPaddings(params int[] paddings)
        {
            return new Json{{"enabled",true},{"edges",true},{"centers",false},{"reference","work"},{"paddings",paddings.Cast<object>().ToArray()}};
        }

        // Live edit: a slow drag lands on 45 beside a 46 DIP padding guide, the drop saves 45, picking
        // the widget again snaps, and a flick out of precise placement snaps again. Resizing too.
        void TestLivePrecision(LiveSession s,string id)
        {
            double now=0;var oldClock=precisionClock;precisionClock=()=>now;
            try{
                layout["dragSnap"]=SnapPaddings(46);
                var area=PlacementArea("work");
                var insets=BarInsetsFor("work",area,id);
                int first=Double.IsNaN(insets.Left)?0:LogicalDip(insets.Left);
                var at=bounds[id];var down=new Point(at.X+at.Width/2,at.Y+at.Height/2);
                Func<double,Point> to=x=>new Point(x+area.X+(down.X-at.X),down.Y+20);
                LiveExpect(StartPreviewDrag(down),"a drag must start on the widget");
                foreach(double x in new[]{first+120.0,first+90,first+60,first+49}){now+=16;UpdatePreviewDrag(to(x));s.AfterDragUpdate();}
                LiveExpect(drag.X==first+46 && !PreciseDrag(drag),"a quick approach must snap to the 46 DIP padding, got x "+drag.X);
                for(int i=1;i<=40;++i){now+=16;UpdatePreviewDrag(to(first+49-i*.1));}
                for(int i=0;i<3;++i){now+=16;UpdatePreviewDrag(to(first+45));}
                s.AfterDragUpdate();
                LiveExpect(PreciseDrag(drag),"slow movement must switch to precise placement");
                LiveExpect(drag.X==first+45,"precise placement must land on 45 beside the 46 guide, got x "+drag.X);
                LiveExpect(drag.VerticalGuide.Visibility!=Visibility.Visible,"precise placement must not show a snap guide");
                LiveExpect(s.ReadPrecise && s.ReadEdgeX==45 && s.ReadText.Contains("Precise"),"the readout must show the 45 DIP padding and the Precise chip: "+s.ReadText);
                now+=16;FinishPreviewDrag(to(first+45));
                var w=Format.Each(layout).First(x=>Format.S(x,"id")==id);
                LiveExpect(drag==null && Format.N(w,"x",0)==first+45,"the drop must save exactly the shown 45, got "+Format.N(w,"x",0));
                LiveExpect(LogicalDip(bounds[id].X-area.X)==first+45,"the widget must be drawn where it was saved");

                // Picking it again: snapping is back.
                at=bounds[id];down=new Point(at.X+at.Width/2,at.Y+at.Height/2);
                to=x=>new Point(x+area.X+(down.X-at.X),down.Y+20);
                LiveExpect(StartPreviewDrag(down),"a second drag must start");
                foreach(double x in new[]{first+80.0,first+60,first+48}){now+=16;UpdatePreviewDrag(to(x));}
                LiveExpect(!PreciseDrag(drag) && drag.X==first+46,"picking the widget again must snap again, got x "+drag.X);
                for(int i=1;i<=60;++i){now+=16;UpdatePreviewDrag(to(first+48-i*.05));}
                LiveExpect(PreciseDrag(drag) && drag.X==first+45,"slow movement must enter precise placement again, got x "+drag.X);
                foreach(double x in new[]{first+90.0,first+130,first+90,first+49}){now+=16;UpdatePreviewDrag(to(x));}
                LiveExpect(!PreciseDrag(drag) && drag.X==first+46,"a quick flick must bring snapping back, got x "+drag.X);
                CancelPreviewDrag();

                // Resize handles: slow movement switches the content stops and edge guides off too.
                Choose(id);
                var rr=bounds[id];var edge=new Point(rr.Right,rr.Top+rr.Height/2);
                now+=16;s.BeginResize(1,0,edge);
                for(int i=1;i<=30;++i){now+=16;s.UpdateResize(new Point(edge.X+i*.1,edge.Y),ModifierKeys.None);}
                LiveExpect(s.ResizePrecise && s.ReadPrecise,"slow resizing must switch to precise placement");
                s.CommitResize();
                w=Format.Each(layout).First(x=>Format.S(x,"id")==id);
                LiveExpect(Format.N(w,"width",0)==LogicalDip(rr.Width)+3,"a precise resize must keep the exact width, got "+Format.N(w,"width",0));
                Undo();
            }finally{precisionClock=oldClock;if(drag!=null)CancelPreviewDrag();}
        }

        // Regression test: with Live Edit grid snapping on, dragging onto a vertical snap line (46 DIP)
        // and then dragging slowly/carefully upward along that vertical rail into a horizontal corner (46 DIP)
        // must never falsely trigger precision mode or unalign X from the vertical line.
        void TestLiveRailCornerSnap(LiveSession s,string id)
        {
            double now=0;var oldClock=precisionClock;precisionClock=()=>now;
            bool oldGrid=liveGrid;liveGrid=true;
            try{
                layout["dragSnap"]=SnapPaddings(46);
                var area=PlacementArea("work");
                var insets=BarInsetsFor("work",area,id);
                int firstX=Double.IsNaN(insets.Left)?0:LogicalDip(insets.Left);
                int firstY=Double.IsNaN(insets.Top)?0:LogicalDip(insets.Top);
                var at=bounds[id];var down=new Point(at.X+at.Width/2,at.Y+at.Height/2);
                double gx=down.X-at.X,gy=down.Y-at.Y;
                Func<double,double,Point> to=(x,y)=>new Point(x+area.X+gx,y+area.Y+gy);

                LiveExpect(StartPreviewDrag(down),"rail corner drag must start");
                double startY=firstY+140;
                foreach(double x in new[]{firstX+110.0,firstX+80,firstX+49}){now+=16;UpdatePreviewDrag(to(x,startY));s.AfterDragUpdate();}
                LiveExpect(drag.X==firstX+46 && drag.VerticalGuide.Visibility==Visibility.Visible && !PreciseDrag(drag),
                    "initial approach must snap X to vertical guide "+(firstX+46)+", got "+drag.X);

                // Pause 240 ms on the vertical line, then slide upward carefully (~45 DIP/s, then ~14 DIP/s)
                // with slight X hand jitter inside snap reach (49 DIP raw, non-grid-aligned 46 guide) into corner.
                now+=240;UpdatePreviewDrag(to(firstX+49,startY));s.AfterDragUpdate();
                LiveExpect(!PreciseDrag(drag) && drag.X==firstX+46,"pausing on a snap rail must not unalign X, got "+drag.X);

                double curY=startY;
                while(curY>firstY+65){
                    now+=16;curY-=0.72; // 45 DIP/s (previously <80 DIP/s triggered false precision!)
                    UpdatePreviewDrag(to(firstX+49,curY));s.AfterDragUpdate();
                    LiveExpect(drag.X==firstX+46 && !PreciseDrag(drag),"careful slide along vertical guide must keep X snapped at "+(firstX+46)+", got "+drag.X);
                }
                while(curY>firstY+49){
                    now+=16;curY-=0.22; // 13.75 DIP/s very slow slide right along the vertical rail into the corner
                    double jitterX=firstX+48.5+Math.Sin(curY)*0.8;
                    UpdatePreviewDrag(to(jitterX,curY));s.AfterDragUpdate();
                    LiveExpect(drag.X==firstX+46 && drag.VerticalGuide.Visibility==Visibility.Visible,
                        "slow rail slide into corner must never unalign vertical guide, got x="+drag.X);
                }
                LiveExpect(drag.X==firstX+46 && drag.Y==firstY+46 &&
                    drag.VerticalGuide.Visibility==Visibility.Visible && drag.HorizontalGuide.Visibility==Visibility.Visible,
                    "sliding up the vertical guide must snap cleanly into the ("+(firstX+46)+", "+(firstY+46)+") corner, got ("+drag.X+", "+drag.Y+")");
                CancelPreviewDrag();
            }finally{
                liveGrid=oldGrid;
                precisionClock=oldClock;
                if(drag!=null)CancelPreviewDrag();
            }
        }

        // With the "work" reference, the top padding guide and readout measure from the top bar's bottom
        // edge: a floating 36 DIP bar 8 DIP from the edge puts the 16 DIP padding at y = bar bottom + 16.
        void TestLiveBarEdge(LiveSession s,string id)
        {
            layout["dragSnap"]=SnapPaddings(16,32);
            layout.Remove("dynamicIsland");
            layout["topBarEdgeStyle"]="floating";layout["topBarEdgeGap"]=8;layout["topBarThickness"]=36;
            if(!Format.Each(layout).Any(x=>DisplayOf(x)==MonitorIndex && Format.B(x,"enabled",true) && Format.S(x,"surface")=="top")){
                var clock=NewWidget("clock");SetDisplay(clock,MonitorIndex);clock["surface"]="top";clock["group"]="center";clock["enabled"]=true;
                Format.Widgets(layout).Add(clock);
            }
            Refresh();
            var area=PlacementArea("work");
            var band=BarExtent("top",null);
            var insets=BarInsetsFor("work",area,id);
            LiveExpect(!band.IsEmpty && Math.Abs(band.Height-36)<=1,"the top bar must be 36 DIP high, got "+band);
            LiveExpect(!Double.IsNaN(insets.Top) && Math.Abs(area.Top+insets.Top-band.Bottom)<1e-6,"the work area's top must measure from the bar's bottom edge");
            if(Math.Abs(area.Top-PlacementArea("screen").Top)<1e-6)
                LiveExpect(Math.Abs(insets.Top-44)<=1,"a floating bar 8 DIP from the top and 36 high must end at 44, got "+insets.Top);
            int lead=LogicalDip(insets.Top);
            var at=bounds[id];var down=new Point(at.X+at.Width/2,at.Y+at.Height/2);
            LiveExpect(StartPreviewDrag(down),"a drag must start on the widget");
            var target=new Point(down.X,down.Y+(area.Y+lead+19-at.Y));
            UpdatePreviewDrag(new Point(down.X,(down.Y+target.Y)/2));UpdatePreviewDrag(target);s.AfterDragUpdate();
            LiveExpect(drag.Y==lead+16,"the card must snap to the bar's bottom + 16 ("+(lead+16)+"), got y "+drag.Y);
            LiveExpect(drag.HorizontalGuide.Visibility==Visibility.Visible,"the bar padding guide must show");
            LiveExpect(s.ReadEdgeY==16 && s.Chrome.Children.OfType<Border>().Any(x=>x.Child is TextBlock && ((TextBlock)x.Child).Text=="16"),
                "the readout must say 16 from the bar, got "+s.ReadEdgeY+" ("+s.ReadText+")");
            CancelPreviewDrag();
            // The shared math: the lead edge replaces the area's edge for that side only.
            var prefs=new DragSnapSettings{Paddings=new[]{16,32}};
            LiveExpect(FindAxisSnap(63,900,100,prefs,false,null,false,0,Double.NaN,0,44).Position==60 &&
                FindAxisSnap(19,900,100,prefs,false,null,false,0,Double.NaN,0,44).Position==19 &&
                FindAxisSnap(19,900,100,prefs,false).Position==16 &&
                FindAxisSnap(735,900,100,prefs,false,null,false,0,Double.NaN,0,Double.NaN,852).Position==736,"bar edges in FindAxisSnap");
        }

        // The Studio preview at 175%: precise placement gears the pointer to one DIP per canvas unit
        // and the drop saves exactly 45 next to a 46 guide, drawn back at 45.
        void TestPreviewPrecisionAt175(string id)
        {
            int index=MonitorIndex;
            var originalDisplay=displaySizes[index];
            string device=originalDisplay.Item1;
            PreviewDisplayAreas priorAreas;bool hadAreas=displayAreas.TryGetValue(device,out priorAreas);
            double now=0;var oldClock=precisionClock;precisionClock=()=>now;
            try{
                const double scale=1.75;
                var screen=new System.Drawing.Rectangle(0,0,2560,1440);
                displaySizes[index]=Tuple.Create(device,LogicalDip(2560/scale),LogicalDip(1440/scale),scale);
                displayAreas[device]=new PreviewDisplayAreas(screen,screen,screen,168,168);
                layout["dragSnap"]=SnapPaddings(46);
                foreach(var x in Format.Each(layout).Where(x=>DisplayOf(x)==MonitorIndex && Format.IsBar(Format.S(x,"surface"))))x["enabled"]=false;
                Refresh();
                LiveExpect(ratio<1,"the Studio preview must be scaled down");
                var area=PlacementArea("work");
                var at=bounds[id];var down=new Point(at.X+at.Width/2,at.Y+at.Height/2);
                double gx=down.X-at.X;
                Func<double,Point> to=x=>new Point((x+area.X)*ratio+gx,down.Y+3);
                LiveExpect(StartPreviewDrag(down),"a preview drag must start");
                foreach(double x in new[]{100.0,70,49}){now+=16;UpdatePreviewDrag(to(x));}
                LiveExpect(drag.X==46 && !PreciseDrag(drag),"the preview must snap to 46 on a quick approach, got "+drag.X);
                Point entered=new Point();
                for(int i=1;i<=60 && !PreciseDrag(drag);++i){now+=16;entered=to(49-i*.02);UpdatePreviewDrag(entered);}
                LiveExpect(PreciseDrag(drag),"slow movement in the preview must switch to precise placement");
                double rawEntry=(entered.X-gx)/ratio-area.X;
                // One canvas unit is one DIP now: move the remaining distance to 45.
                double q=entered.X+(45-rawEntry);
                for(int i=1;i<=10;++i){now+=16;UpdatePreviewDrag(new Point(entered.X+(q-entered.X)*i/10,entered.Y));}
                LiveExpect(drag.X==45,"precise placement in the preview must reach 45, got "+drag.X);
                now+=16;FinishPreviewDrag(new Point(q,entered.Y));
                var w=Format.Each(layout).First(x=>Format.S(x,"id")==id);
                LiveExpect(Format.N(w,"x",0)==45,"the preview drop at 175% must save 45, got "+Format.N(w,"x",0));
                LiveExpect(LogicalDip(bounds[id].X/ratio-area.X)==45 && PlacedPixels(45,LogicalDip(bounds[id].Width/ratio),area.Width,scale)==79,
                    "45 DIP at 175% must be drawn at pixel 79");
            }finally{
                precisionClock=oldClock;
                if(drag!=null)CancelPreviewDrag();
                displaySizes[index]=originalDisplay;
                if(hadAreas)displayAreas[device]=priorAreas;else displayAreas.Remove(device);
            }
        }
    }
}
