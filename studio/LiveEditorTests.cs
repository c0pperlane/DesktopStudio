using System;
using System.Collections.Generic;
using System.Globalization;
using System.IO;
using System.Linq;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Input;
using System.Windows.Interop;
using System.Windows.Media;
using System.Windows.Media.Imaging;
using Json = System.Collections.Generic.Dictionary<string, object>;

namespace DesktopStudio
{
    // Live edit renders (--render-view liveedit) and self-tests. Neither puts a window on screen:
    // the overlay is laid out off-screen, or created hidden for the window lifecycle checks.
    internal sealed partial class Editor
    {
        static string LiveArg(string[] args,string name){int i=Array.IndexOf(args,name);return i>=0 && i+1<args.Length?args[i+1]:null;}

        // Studio.exe --render out.png --render-view liveedit [--render-live-state drag|precise|select|bar|library|inspector|idle]
        //   [--render-reveal 0..1] [--render-scale <factor>] --profile <copy>
        // The image is the display's real pixel size unless --render-scale picks another factor.
        internal int RenderLiveEditor(string file,string[] args)
        {
            string state=LiveArg(args,"--render-live-state")??"drag";
            double reveal;
            if(!Double.TryParse(LiveArg(args,"--render-reveal"),NumberStyles.Float,CultureInfo.InvariantCulture,out reveal))reveal=-1;
            var session=StartLive(LiveMode.Headless,LiveScreen());
            try{
                LayOutLive(session);
                if(state=="drag")SimulateLiveDrag(session);
                else if(state=="bar")SimulateLiveBarDrag(session);
                else if(state=="precise")SimulateLivePrecise(session);
                else if(state=="select" || state=="inspector"){
                    var w=LiveDesktopWidgets().FirstOrDefault();
                    if(w!=null)Choose(Format.S(w,"id"));
                    if(state=="inspector")session.OpenInspector(false);
                }
                else if(state=="library"){
                    var w=LiveDesktopWidgets().FirstOrDefault();
                    if(w!=null)Choose(Format.S(w,"id"));
                    session.WindowCommand(Key.F,ModifierKeys.Control|ModifierKeys.Shift,false);
                }
                if(state=="idle" || state=="select")session.ShowToast("Drag widgets to place them  ·  Double-click for settings  ·  Esc or Done to finish",4000);
                LayOutLive(session);
                if(reveal>=0 && reveal<1){
                    var stops=new LiveReveal(session.Root,(FrameworkElement)session.Root.Children[0],null,(Color)ColorConverter.ConvertFromString("#E0E0E0"));
                    stops.Pose(reveal,true);
                    LayOutLive(session);
                }
                double scale;
                if(!Double.TryParse(LiveArg(args,"--render-scale"),NumberStyles.Float,CultureInfo.InvariantCulture,out scale) || scale<=0 || scale>4)scale=session.Scale;
                var size=session.Size;
                var bitmap=new RenderTargetBitmap(Math.Max(1,(int)Math.Round(size.Width*scale)),Math.Max(1,(int)Math.Round(size.Height*scale)),96*scale,96*scale,PixelFormats.Pbgra32);
                bitmap.Render(session.Root);
                var encoder=new PngBitmapEncoder();encoder.Frames.Add(BitmapFrame.Create(bitmap));
                using(var stream=File.Create(file))encoder.Save(stream);
            }finally{session.Close(false);}
            return 0;
        }

        static void LayOutLive(LiveSession session)
        {
            var root=session.Root;
            root.Measure(session.Size);root.Arrange(new Rect(session.Size));root.UpdateLayout();
        }

        List<Json> LiveDesktopWidgets()
        {
            return Format.Each(layout).Where(w=>DisplayOf(w)==MonitorIndex && Format.B(w,"enabled",true) &&
                !Format.IsBar(Format.S(w,"surface")) && bounds.ContainsKey(Format.S(w,"id")))
                .OrderByDescending(w=>Format.S(w,"type")=="clock").ToList();
        }

        // Grabs a desktop widget and holds it just off the usable desktop's left padding, so the
        // ghost, its guide and the distance readouts show.
        void SimulateLiveDrag(LiveSession session)
        {
            var w=LiveDesktopWidgets().FirstOrDefault();
            if(w==null)return;
            var at=bounds[Format.S(w,"id")];
            var settings=Format.DragSnapping(layout);
            var area=PlacementArea(settings.Reference);
            int pad=settings.Paddings.Length>0?settings.Paddings[0]:0;
            var down=new Point(at.X+at.Width/2,at.Y+at.Height/2);
            if(!StartPreviewDrag(down))return;
            var target=new Point(down.X+(area.X+pad+3-at.X),down.Y+Math.Min(120,Math.Max(-120,area.Y+area.Height*.38-at.Y)));
            UpdatePreviewDrag(new Point((down.X+target.X)/2,(down.Y+target.Y)/2));
            UpdatePreviewDrag(target);
            session.AfterDragUpdate();
        }

        // A slow drag that has switched to precise placement one DIP short of the first padding guide
        // (measured from a bar's inner edge when one is on that side), with its dashed readouts.
        void SimulateLivePrecise(LiveSession session)
        {
            var w=LiveDesktopWidgets().FirstOrDefault();
            if(w==null)return;
            string id=Format.S(w,"id");
            var at=bounds[id];
            var settings=Format.DragSnapping(layout);
            var area=PlacementArea(settings.Reference);
            var insets=BarInsetsFor(settings.Reference,area,id);
            int pad=settings.Paddings.Length>0?settings.Paddings[0]:16;
            int lead=Double.IsNaN(insets.Top)?0:LogicalDip(insets.Top);
            double now=0;precisionClock=()=>now;
            var down=new Point(at.X+at.Width/2,at.Y+at.Height/2);
            if(!StartPreviewDrag(down))return;
            Func<double,double,Point> to=(x,y)=>new Point(x+area.X+(down.X-at.X),y+area.Y+(down.Y-at.Y));
            double startX=Math.Max(pad+120,at.X-area.X),targetX=Math.Max(0,pad+40);
            now+=16;UpdatePreviewDrag(to(startX,lead+pad+60));
            now+=16;UpdatePreviewDrag(to(targetX+4,lead+pad+3));
            for(int i=1;i<=40;++i){now+=16;UpdatePreviewDrag(to(targetX+4-i*.1,lead+pad+3-i*.1));}
            now+=16;UpdatePreviewDrag(to(targetX,lead+pad-1));
            session.AfterDragUpdate();
        }

        // Carries a top bar widget into the next group: its neighbours make room for it.
        void SimulateLiveBarDrag(LiveSession session)
        {
            var w=Format.Each(layout).FirstOrDefault(x=>DisplayOf(x)==MonitorIndex && Format.B(x,"enabled",true) && Format.S(x,"surface")=="top" && bounds.ContainsKey(Format.S(x,"id")));
            if(w==null){SimulateLiveDrag(session);return;}
            var at=bounds[Format.S(w,"id")];
            var down=new Point(at.X+at.Width/2,at.Y+at.Height/2);
            if(!StartPreviewDrag(down))return;
            var target=new Point(PlacementArea("screen").Width*.55,down.Y);
            UpdatePreviewDrag(new Point(down.X+20,down.Y));
            UpdatePreviewDrag(target);
            session.AfterDragUpdate();
        }

        static void LiveExpect(bool ok,string message){if(!ok)throw new InvalidOperationException("Live edit: "+message);}

        internal void TestLiveEditor()
        {
            LiveWallpaper.SelfTest();
            string saved=Format.JsonText(layout),oldMode=mode;
            var oldHistory=history.ToList();var oldNotes=historyNotes.ToList();var oldFuture=future.ToList();var oldIds=selectedIds.ToList();
            bool oldSnap=liveSnap,oldChosen=liveSnapChosen,oldGrid=liveGrid;
            var mainCanvas=window.FindName("PreviewCanvas") as Canvas;
            var screen=LiveScreen();
            Window own=null;
            try{
                mode="layout";selected="";liveGrid=false;liveSnapChosen=false;
                // A sample profile: two desktop widgets on this display, default snapping.
                layout["dragSnap"]=new Json{{"enabled",true},{"edges",true},{"centers",true},{"reference","work"},{"paddings",new object[]{16,32}}};
                foreach(var w in Format.Each(layout).Where(x=>DisplayOf(x)==MonitorIndex && !Format.IsBar(Format.S(x,"surface"))))w["enabled"]=false;
                var a=NewWidget("cpu");var b=NewWidget("memory");
                foreach(var w in new[]{a,b}){SetDisplay(w,MonitorIndex);w["surface"]="desktop";w["enabled"]=true;w.Remove("positionReference");Format.Widgets(layout).Add(w);}
                a["x"]=137;a["y"]=301;b["x"]=640;b["y"]=301;
                Refresh();
                string ida=Format.S(a,"id"),idb=Format.S(b,"id");

                // Open: the preview is the full-size canvas, drawn at 1:1.
                var s=StartLive(LiveMode.Headless,screen);
                LayOutLive(s);
                LiveExpect(live==s && Get<Canvas>("PreviewCanvas")==s.Canvas && ratio==1,"the overlay must be the preview at ratio 1");
                var full=PlacementArea("screen");
                LiveExpect(Math.Abs(s.Canvas.Width-full.Width)<1e-9 && Math.Abs(s.Canvas.Height-full.Height)<1e-9,"the canvas must cover the display in DIPs");
                LiveExpect(s.Canvas.Children.OfType<WidgetArt>().Any(art=>art.ItemId==ida),"the overlay must draw the widgets");

                // 1:1 mapping: a widget's place is its layout position on the display's own pixels.
                double scale=displaySizes[MonitorIndex].Item4;
                var area=PlacementArea("work");
                foreach(var w in new[]{a,b}){
                    var r=bounds[Format.S(w,"id")];
                    var size=DesktopCardSizing.Measure(w,Format.EffectiveTheme(layout,w),area.Size,scale);
                    double x=area.X+PlacedPixels(Format.N(w,"x",0),(int)size.Width,area.Width,scale)/scale;
                    double y=area.Y+PlacedPixels(Format.N(w,"y",0),(int)size.Height,area.Height,scale)/scale;
                    LiveExpect(Math.Abs(r.X-x)<1e-9 && Math.Abs(r.Y-y)<1e-9,"widget "+Format.S(w,"id")+" is at "+r.TopLeft+", expected "+new Point(x,y));
                    LiveExpect(Math.Abs(r.X-area.X-Format.N(w,"x",0))<=1/scale+1e-9 && Math.Abs(r.Y-area.Y-Format.N(w,"y",0))<=1/scale+1e-9,"layout DIPs must map to the same DIPs on screen");
                    double px=r.X*scale,py=r.Y*scale;
                    LiveExpect(Math.Abs(px-Math.Round(px))<1e-6 && Math.Abs(py-Math.Round(py))<1e-6,"widgets must start on whole display pixels");
                }

                // Drag snaps to the work area's edge plus padding, with a guide and a readout.
                var ra=bounds[ida];var rb=bounds[idb];
                var down=new Point(ra.X+ra.Width/2,ra.Y+ra.Height/2);
                LiveExpect(StartPreviewDrag(down),"a drag must start on a widget");
                var target=new Point(down.X+(area.X+16+3-ra.X),down.Y+40);
                UpdatePreviewDrag(target);s.AfterDragUpdate();
                LiveExpect(drag!=null && drag.Moving && drag.X==16,"the drag must snap to the 16 DIP padding, got x "+(drag==null?-1:drag.X));
                LiveExpect(drag.VerticalGuide.Visibility==Visibility.Visible,"the snap must show its guide");
                LiveExpect(s.Chrome.Children.OfType<Border>().Any(x=>x.Child is TextBlock && ((TextBlock)x.Child).Text=="16"),"the distance readout must show 16");

                // ...and to a neighbour's outer edge: flush against the memory widget's left side.
                double flush=rb.Left-ra.Width;
                target=new Point(down.X+(flush+2.5-ra.X),down.Y);
                UpdatePreviewDrag(target);s.AfterDragUpdate();
                int expected=LogicalDip(rb.Left-area.X-drag.Width);
                LiveExpect(drag.X==expected,"the drag must snap to the neighbour's edge at "+expected+", got "+drag.X);
                LiveExpect(drag.Y==301,"the drag must line up with the neighbour's top, got y "+drag.Y);
                int historyBefore=history.Count;
                FinishPreviewDrag(target);
                LiveExpect(drag==null && Format.N(a,"x",0)==expected && history.Count==historyBefore+1,"the drop must move the widget through Change");
                LiveExpect(live==s && Get<Canvas>("PreviewCanvas")==s.Canvas,"the overlay must stay open after an edit");

                // Undo of the move.
                Undo();
                a=Format.Each(layout).First(w=>Format.S(w,"id")==ida);
                LiveExpect(Format.N(a,"x",0)==137 && Format.N(a,"y",0)==301,"Undo must put the widget back");

                // Arrow-key nudges: 1 DIP, with Shift 10 DIP, sharing one undo step.
                Choose(ida);
                LiveExpect(s.HandleCount>=9,"a selected desktop widget must show its handles and caption");
                LiveExpect(s.CanvasCommand(Key.Right,ModifierKeys.None),"Right must nudge");
                a=Format.Each(layout).First(w=>Format.S(w,"id")==ida);
                LiveExpect(Format.N(a,"x",0)==138,"Right must move 1 DIP");
                LiveExpect(s.CanvasCommand(Key.Down,ModifierKeys.Shift),"Shift+Down must nudge");
                a=Format.Each(layout).First(w=>Format.S(w,"id")==ida);
                LiveExpect(Format.N(a,"y",0)==311,"Shift+Down must move 10 DIP");
                Undo();
                a=Format.Each(layout).First(w=>Format.S(w,"id")==ida);
                LiveExpect(Format.N(a,"x",0)==137 && Format.N(a,"y",0)==301,"one Undo must take back the nudges");

                // Resize from the left handle keeps the right edge in place.
                Choose(ida);
                var before=bounds[ida];
                s.BeginResize(-1,0,new Point(before.Left,before.Top+before.Height/2));
                s.UpdateResize(new Point(before.Left-40,before.Top+before.Height/2),ModifierKeys.Alt);
                s.CommitResize();
                a=Format.Each(layout).First(w=>Format.S(w,"id")==ida);
                var after=bounds[ida];
                LiveExpect(Math.Abs(after.Right-before.Right)<=1/scale+1e-9 && after.Width>before.Width+30,"the left handle must grow the widget leftwards");
                Undo();

                // Precise placement (slow drags), snap-rail corner preservation and the top bar's inner edge.
                TestLivePrecision(s,ida);
                TestLiveRailCornerSnap(s,ida);
                TestLiveBarEdge(s,ida);

                // Tab steps through widgets; Enter opens the settings card; Esc closes it, then live edit.
                Choose("");
                LiveExpect(s.CanvasCommand(Key.Tab,ModifierKeys.None) && selectedIds.Count==1,"Tab must select a widget");
                LiveExpect(s.CanvasCommand(Key.Enter,ModifierKeys.None) && s.InspectorOpen && Side.Parent!=window.FindName("InspectorScroll"),"Enter must open the inspector in the overlay");
                LiveExpect(s.WindowCommand(Key.Escape,ModifierKeys.None,false) && !s.InspectorOpen && Side.Parent==window.FindName("InspectorScroll"),"Esc must close the inspector and return it");
                LiveExpect(s.WindowCommand(Key.Escape,ModifierKeys.None,false),"Esc must be handled");
                LiveExpect(s.Ended && live==null,"Esc must close live edit");
                LiveExpect(Get<Canvas>("PreviewCanvas")==mainCanvas,"closing must give the preview back to the thumbnail");
                LiveExpect(mainCanvas.Children.OfType<WidgetArt>().Any(),"the thumbnail must repaint after live edit");
                TestPreviewPrecisionAt175(ida);

                // Window lifecycle: a real (hidden) overlay window; switching to another app closes it,
                // Studio's own windows do not.
                if(screen!=null){
                    var h=StartLive(LiveMode.Hidden,screen);
                    LiveExpect(h.Window!=null && !h.Window.IsVisible && new WindowInteropHelper(h.Window).Handle!=IntPtr.Zero,"the overlay window must be created");
                    own=new Window{ShowInTaskbar=false,WindowStyle=WindowStyle.None,Width=1,Height=1};
                    var ownHandle=new WindowInteropHelper(own).EnsureHandle();
                    h.CheckFocus(ownHandle);
                    LiveExpect(live==h && h.Awaiting && !h.Ended,"Studio's own dialog must not close live edit");
                    h.CheckFocus(GetDesktopWindow());
                    LiveExpect(h.Ended && live==null && !h.TimersRunning,"deactivation to another app must close live edit and stop its timers");
                    bool closed=false;
                    try{h.Window.Show();}catch(InvalidOperationException){closed=true;}
                    LiveExpect(closed,"the overlay window must be closed, not hidden");
                    // Closing the main window closes it too.
                    var m=StartLive(LiveMode.Hidden,screen);
                    m.Close(false);
                    LiveExpect(m.Ended && live==null,"Close must end the session");
                }
            }finally{
                if(live!=null)live.Close(false);
                if(own!=null)own.Close();
                layout=Format.Parse(saved);Save();
                history.Clear();history.AddRange(oldHistory);historyNotes.Clear();historyNotes.AddRange(oldNotes);
                future.Clear();future.AddRange(oldFuture);
                selectedIds.Clear();selectedIds.UnionWith(oldIds);mode=oldMode;
                liveSnap=oldSnap;liveSnapChosen=oldChosen;liveGrid=oldGrid;
                Refresh();
            }
        }
    }
}
