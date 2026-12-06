using System;
using System.Windows;
using System.Windows.Automation;
using System.Windows.Controls;
using System.Windows.Media;

namespace DesktopStudio
{
    internal sealed partial class Editor
    {
        double islandCenterOffset,islandTopOffset;
        int islandSample=1;

        void IslandInspector()
        {
            Section("Dynamic island");
            IslandSwitch("Enable dynamic island","enabled");
            if(!IslandPreferences.Enabled(layout))return;
            Explain("Feedback expands from the top edge of your primary display.");
            IslandSwitch("Volume and mute","volume");
            IslandSwitch("Brightness","brightness");
            if(IslandPreferences.Flag(layout,"volume") || IslandPreferences.Flag(layout,"brightness")){
                IslandSwitch("Hide Windows' volume and brightness pop-ups","replaceNativeOsd");
                Explain("Only the island shows volume and brightness changes; Windows' own pop-ups stay hidden.");
            }
            RelatedLink("Volume and brightness panels","panels",IslandPreferences.Flag(layout,"volume")?"volume":"brightness","Panel");
            IslandSwitch("Windows notifications","notifications");
            if(IslandPreferences.Flag(layout,"notifications")){
                Explain("The island needs permission to read your notifications. The notification center is the panel that lists them.");
                Button("Notification access…",()=>StartTool("Panels.exe","--panel notifications --profile "+Q(path),"Opened notification access."));
                RelatedLink("Notification center","panels","notifications","Panel");
            }
            var view=new Viewbox{Stretch=Stretch.Uniform,StretchDirection=StretchDirection.DownOnly,IsHitTestVisible=false};
            var frame=new Border{Background=SystemParameters.HighContrast?SystemColors.WindowBrush:Brush("#111111"),
                Child=view,Padding=new Thickness(8,6,8,6),Margin=new Thickness(0,8,0,0),CornerRadius=new CornerRadius(7),ClipToBounds=true};
            Select("Island preview",new[]{"Idle","Volume","Brightness","Notification"},islandSample,
                i=>{islandSample=i;IslandSample(view);});
            IslandSample(view);Side.Children.Add(frame);
            IslandDashboardInspector();
        }

        void IslandSwitch(string label,string key)
        {
            Check(label,IslandPreferences.Flag(layout,key),value=>
                Change(()=>IslandPreferences.Set(layout,key,value),"Updated the dynamic island."));
        }

        void IslandSample(Viewbox view)
        {
            var face=new IslandFace(layout);
            if(islandSample==1)face.SetLevel(false,64,false);
            else if(islandSample==2)face.SetLevel(true,72,false);
            else if(islandSample==3)face.SetNotification("Calendar","Design review","Starts in 5 minutes");
            var canvas=new Canvas{Width=Math.Max(280,face.FaceWidth+16),Height=Math.Max(36,face.FaceHeight+8)};
            face.Width=face.FaceWidth;face.Height=face.FaceHeight;
            Canvas.SetLeft(face,(canvas.Width-face.Width)*.5);canvas.Children.Add(face);view.Child=canvas;
        }

        Rect IdleIslandBounds(double width,double zoom)
        {
            return new Rect(width/2+(islandCenterOffset-IslandFace.IdleWidth/2)*zoom,islandTopOffset*zoom,
                IslandFace.IdleWidth*zoom,IslandFace.IdleHeight*zoom);
        }

        static Rect ClearIsland(Rect at,Rect idle,double zoom,double height)
        {
            double gap=2*zoom,bottom=Math.Min(height,idle.Bottom+gap);
            if(at.Top>=bottom || at.Right<=idle.Left-gap || at.Left>=idle.Right+gap)return at;
            double top=Math.Min(bottom,Math.Max(0,height-zoom));
            return new Rect(at.Left,top,at.Width,Math.Min(at.Height,height-top));
        }

        void DrawIdleIsland(Canvas canvas,double width,double zoom)
        {
            if(MonitorIndex!=0 || !IslandPreferences.Enabled(layout))return;
            var at=new Rect((width-IslandFace.IdleWidth*zoom)/2,0,IslandFace.IdleWidth*zoom,IslandFace.IdleHeight*zoom);
            var face=new IslandFace(layout){Width=IslandFace.IdleWidth,Height=IslandFace.IdleHeight,
                RenderTransform=new ScaleTransform(zoom,zoom)};
            AutomationProperties.SetName(face,"Dynamic island");
            Canvas.SetLeft(face,at.Left);Canvas.SetTop(face,at.Top);canvas.Children.Add(face);
        }
    }
}
