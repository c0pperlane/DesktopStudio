using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Media;

namespace DesktopStudio
{
    // Precision mode. Once the pointer has moved slowly for a short dwell while a widget is dragged or
    // resized, snapping and the grid stand aside: the widget follows the pointer in whole DIPs, so a
    // padding of 45 is reachable beside a 46 DIP guide. A fast move, letting go, or picking a widget
    // again brings snapping back. Alt still places freely at any speed.
    internal sealed class PrecisionTracker
    {
        internal const double WindowMs=140,DwellMs=360,SlowSpeed=24,FastSpeed=120,MinCreepPath=0.06; // speeds in DIP/s
        readonly List<double> times=new List<double>();
        readonly List<Point> points=new List<Point>();
        double slowSinceX=Double.NaN,slowSinceY=Double.NaN;
        bool preciseX,preciseY;
        internal bool Precise{get{return preciseX||preciseY;}}
        internal bool PreciseX{get{return preciseX;}}
        internal bool PreciseY{get{return preciseY;}}
        internal double Speed{get;private set;}
        internal double SpeedX{get;private set;}
        internal double SpeedY{get;private set;}

        internal void Reset()
        {
            times.Clear();points.Clear();
            slowSinceX=slowSinceY=Double.NaN;
            preciseX=preciseY=false;
            Speed=SpeedX=SpeedY=0;
        }

        internal void ClearAxis(bool horizontal)
        {
            if(horizontal){preciseX=false;slowSinceX=Double.NaN;}
            else{preciseY=false;slowSinceY=Double.NaN;}
        }

        static void UpdateAxis(double axisPath,double axisSpeed,double crossSpeed,double totalSpeed,double dt,double t,double windowStart,ref double slowSince,ref bool precise)
        {
            if(precise)return;
            if(axisPath<MinCreepPath){
                if(crossSpeed>=SlowSpeed)slowSince=Double.NaN;
                else if(!Double.IsNaN(slowSince))slowSince+=dt;
                return;
            }
            if(axisSpeed<SlowSpeed && totalSpeed<SlowSpeed && crossSpeed<=axisSpeed*1.6+2.0){
                if(Double.IsNaN(slowSince))slowSince=windowStart;
                if(t-slowSince>=DwellMs)precise=true;
            }else slowSince=Double.NaN;
        }

        // p: the pointer in DIPs; t: milliseconds. Speed is the path over the last ~140 ms, keeping
        // one sample from before the window; stationary pauses and cross-axis slides do not prime dwell.
        internal void Update(Point p,double t)
        {
            double prevT=times.Count>0?times[times.Count-1]:t;
            if(t<prevT)t=prevT;
            double dt=t-prevT;
            times.Add(t);points.Add(p);
            while(times.Count>2 && times[1]<=t-WindowMs){times.RemoveAt(0);points.RemoveAt(0);}
            if(times.Count<2){Speed=SpeedX=SpeedY=0;return;}
            double path=0,pathX=0,pathY=0;
            for(int i=1;i<points.Count;++i){
                path+=(points[i]-points[i-1]).Length;
                pathX+=Math.Abs(points[i].X-points[i-1].X);
                pathY+=Math.Abs(points[i].Y-points[i-1].Y);
            }
            double span=Math.Max(8,Math.Min(WindowMs,t-times[0]));
            Speed=path/span*1000;
            SpeedX=pathX/span*1000;
            SpeedY=pathY/span*1000;
            if(Speed>FastSpeed){
                preciseX=preciseY=false;
                slowSinceX=slowSinceY=Double.NaN;
                return;
            }
            UpdateAxis(pathX,SpeedX,SpeedY,Speed,dt,t,times[0],ref slowSinceX,ref preciseX);
            UpdateAxis(pathY,SpeedY,SpeedX,Speed,dt,t,times[0],ref slowSinceY,ref preciseY);
        }
    }

    internal sealed partial class Editor
    {
        readonly PrecisionTracker precision=new PrecisionTracker();
        object precisionOwner;
        bool precisionAnnounced;
        Point precisionAnchor;
        Stopwatch precisionWatch;
        // Milliseconds for the tracker. Self-tests run with it off unless a test supplies a clock.
        internal Func<double> precisionClock;

        double PrecisionNow()
        {
            if(precisionClock!=null)return precisionClock();
            if(test)return Double.NaN;
            if(precisionWatch==null)precisionWatch=Stopwatch.StartNew();
            return precisionWatch.Elapsed.TotalMilliseconds;
        }

        internal bool PreciseDrag(object owner){return owner!=null && owner==precisionOwner && precision.Precise;}
        internal bool PreciseAxis(object owner,bool horizontal){return owner!=null && owner==precisionOwner && (horizontal?precision.PreciseX:precision.PreciseY);}
        internal void ClearPreciseAxis(object owner,bool horizontal){if(owner!=null && owner==precisionOwner)precision.ClearAxis(horizontal);}

        // Feeds the pointer (canvas units) to the tracker for this drag or resize and returns the point
        // the placement follows. In the scaled-down Studio preview precise mode gears the pointer down
        // so one canvas pixel moves the widget one DIP; in Live edit (ratio 1) it is the pointer itself.
        internal Point TrackPrecision(object owner,Point point,bool gear)
        {
            if(owner!=precisionOwner){precisionOwner=owner;precision.Reset();precisionAnnounced=false;}
            double now=PrecisionNow();
            if(Double.IsNaN(now))return point;
            bool wasX=precision.PreciseX,wasY=precision.PreciseY,was=wasX||wasY;
            precision.Update(new Point(point.X/ratio,point.Y/ratio),now);
            if(!precision.Precise)return point;
            if(!wasX && precision.PreciseX)precisionAnchor.X=point.X;
            if(!wasY && precision.PreciseY)precisionAnchor.Y=point.Y;
            if(!was && !precisionAnnounced){
                precisionAnnounced=true;
                const string text="Precise placement: snapping paused. Move quickly or let go to snap again.";
                if(live!=null)live.Announce(text);else Announcer.Say(window.FindName("Status") as UIElement,text,false);
            }
            if(!gear || ratio>=1)return point;
            return new Point(
                precision.PreciseX?precisionAnchor.X+(point.X-precisionAnchor.X)*ratio:point.X,
                precision.PreciseY?precisionAnchor.Y+(point.Y-precisionAnchor.Y)*ratio:point.Y);
        }

        // The Studio preview's cue: a small "Precise" chip above the ghost (Live edit draws its own).
        void ShowPrecisionCue(PreviewDrag d,Rect placement)
        {
            Border chip=null;
            foreach(var child in d.Ghost.Children){var b=child as Border;if(b!=null && (b.Tag as string)=="precise"){chip=b;break;}}
            bool show=live==null && PreciseDrag(d) && !placement.IsEmpty && !Format.IsBar(d.Surface);
            if(!show){if(chip!=null)chip.Visibility=Visibility.Hidden;return;}
            if(chip==null){
                var accent=SystemParameters.HighContrast?SystemColors.HighlightBrush:Brush(Format.S(Format.EffectiveTheme(layout,d.Item),"accent"));
                var ink=SystemParameters.HighContrast?SystemColors.HighlightTextBrush:Brushes.White;
                chip=new Border{Tag="precise",Background=accent,CornerRadius=new CornerRadius(5),Padding=new Thickness(5,0,5,1),IsHitTestVisible=false,
                    Child=new TextBlock{Text="Precise",FontSize=10.5,FontWeight=FontWeights.SemiBold,Foreground=ink}};
                d.Ghost.Children.Add(chip);
            }
            chip.Measure(new Size(Double.PositiveInfinity,Double.PositiveInfinity));
            double y=placement.Top-chip.DesiredSize.Height-4;
            if(y<0)y=placement.Bottom+4;
            Canvas.SetLeft(chip,placement.Left);Canvas.SetTop(chip,y);
            chip.Visibility=Visibility.Visible;
        }
    }
}
