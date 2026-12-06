using System;
using System.Collections;
using System.Collections.Generic;
using System.IO;
using System.Linq;
using System.Web.Script.Serialization;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Media;
using System.Windows.Media.Imaging;
using Json=System.Collections.Generic.Dictionary<string,object>;

namespace DesktopStudio.Panels
{
    internal static class IslandDashboardTests
    {
        static void Check(bool ok,string failure){if(!ok)throw new InvalidOperationException("Island dashboard: "+failure);}

        internal static void Run(string renderDir)
        {
            HoverZone();
            Timing();
            Settings();
            Window();
            if(renderDir!=null)Render(renderDir);
            Console.WriteLine("PASS   island hover dashboard: zone, timing, section order, morph and renders");
        }

        static void HoverZone()
        {
            // A 104 x 10 pill at the top centre of a 1000 px screen, scale 1.
            var pill=new Rect(448,0,104,10);
            var only=IslandHoverZone.Trigger(pill,0,2);
            var wide=IslandHoverZone.Trigger(pill,48,2);
            Check(IslandHoverZone.Contains(only,new Point(500,0)) && IslandHoverZone.Contains(only,new Point(448,11)),"The pill and its slop open the dashboard.");
            Check(!IslandHoverZone.Contains(only,new Point(447,5)) && !IslandHoverZone.Contains(only,new Point(500,12)) && !IslandHoverZone.Contains(only,new Point(552,5)),
                "Outside the pill-only zone stays closed (right and bottom edges are exclusive).");
            Check(IslandHoverZone.Contains(wide,new Point(400,5)) && IslandHoverZone.Contains(wide,new Point(599,5)) &&
                  !IslandHoverZone.Contains(wide,new Point(399,5)) && !IslandHoverZone.Contains(wide,new Point(600,5)),"The radius widens the zone by N on both sides.");
            var panel=new Rect(200,0,600,320);
            Check(!IslandHoverZone.Inside(new Point(300,200),wide,panel,false,6),"A closed island ignores the panel area.");
            Check(IslandHoverZone.Inside(new Point(300,200),wide,panel,true,6) && IslandHoverZone.Inside(new Point(805,325),wide,panel,true,6) &&
                  !IslandHoverZone.Inside(new Point(807,200),wide,panel,true,6),"An open dashboard stays open over the panel and its margin only.");
            Check(IslandHoverZone.Trigger(Rect.Empty,48,2).IsEmpty && !IslandHoverZone.Inside(new Point(0,0),Rect.Empty,Rect.Empty,true,6),"No pill, no zone.");
            // Scaled 150%: the caller passes reach and slop in pixels.
            var scaled=IslandHoverZone.Trigger(new Rect(422,0,156,15),48*1.5,3);
            Check(scaled.Left==350 && scaled.Right==650 && scaled.Bottom==18,"Reach and slop scale with the display.");
        }

        static void Timing()
        {
            var m=new IslandHoverMachine{OpenDelay=150,CloseDelay=300};
            Check(!m.Update(true,false,false,0) && m.State==IslandHoverMachine.Phase.Arming,"Entering arms the dashboard.");
            Check(!m.Update(true,false,false,149),"It waits for the open delay.");
            Check(m.Update(true,false,false,150) && m.State==IslandHoverMachine.Phase.Open,"It opens after the open delay.");
            Check(m.Update(false,false,false,200) && m.State==IslandHoverMachine.Phase.Leaving,"Leaving starts the close delay.");
            Check(m.Update(false,false,false,499),"It stays open during the close delay.");
            Check(!m.Update(false,false,false,500) && m.State==IslandHoverMachine.Phase.Closed,"It closes after the close delay.");
            // Coming back during the close delay cancels it.
            m.Update(true,false,false,1000);m.Update(true,false,false,1200);m.Update(false,false,false,1300);
            Check(m.Update(true,false,false,1500) && m.State==IslandHoverMachine.Phase.Open && m.Update(false,false,false,1600) && m.Update(false,false,false,1899) && !m.Update(false,false,false,1900),
                "Returning during the close delay keeps it open and restarts the delay on the next exit.");
            // Leaving before the open delay never opens; a held button (a drag) never arms.
            m.Update(true,false,false,2000);m.Update(false,false,false,2100);
            Check(m.State==IslandHoverMachine.Phase.Closed && !m.Update(true,false,false,2400),"A pass-through shorter than the open delay is ignored.");
            m.Close();
            Check(!m.Update(true,false,true,3000) && m.State==IslandHoverMachine.Phase.Closed && !m.Update(true,false,true,3500),"Dragging across the zone never opens it.");
            m.Update(true,false,false,3600);
            Check(!m.Update(true,false,true,3700) && m.State==IslandHoverMachine.Phase.Closed,"Pressing while armed cancels.");
            // Fullscreen closes it at once and keeps it closed.
            m.Update(true,false,false,4000);m.Update(true,false,false,4200);
            Check(m.IsOpen && !m.Update(true,true,false,4210) && m.State==IslandHoverMachine.Phase.Closed && !m.Update(true,true,false,5000),"A fullscreen app closes and blocks it.");
            // Zero delays: instant.
            var z=new IslandHoverMachine{OpenDelay=0,CloseDelay=0};
            Check(z.Update(true,false,false,0) && !z.Update(false,false,false,1),"Zero delays open and close immediately.");
            // Pinned from UI Automation: the pointer must enter and leave before it closes.
            var p=new IslandHoverMachine{OpenDelay=150,CloseDelay=300};
            p.Pin();
            Check(p.Update(false,false,false,0) && p.Update(false,false,false,5000),"A pinned dashboard ignores a pointer that never came.");
            p.Update(true,false,false,6000);p.Update(false,false,false,6100);
            Check(p.Update(false,false,false,6399) && !p.Update(false,false,false,6400) && !p.Pinned,"Once the pointer has been over it, leaving closes it.");
        }

        static Json Profile(object sections,string size="medium")
        {
            return new Json{{"version",1},{"theme",new Json{{"panel","#1C1C1E"},{"border","#3A3A3C"},{"text","#F2F2F2"},{"muted","#A8A8AD"},{"accent","#8AB4F8"},{"radius",22}}},
                {"dynamicIsland",new Json{{"enabled",true},{"expandOnHover",true},
                    {"dashboard",new Json{{"zone","radius"},{"radius",64},{"openDelay",150},{"closeDelay",300},{"size",size},{"sections",sections}}}}}};
        }

        static void Settings()
        {
            var empty=new Json();
            var defaults=IslandDashboardSettings.Read(empty);
            Check(!defaults.Enabled && !defaults.Radius && defaults.Reach==48 && defaults.OpenDelay==150 && defaults.CloseDelay==300 && defaults.Size=="medium",
                "Defaults: off, pill zone, 150/300 ms, medium.");
            Check(defaults.Visible.SequenceEqual(new[]{"media","clock","toggles","system"}) && defaults.Sections.Count==6,"Default sections and order.");
            Check(!empty.ContainsKey("dynamicIsland"),"Reading must not create settings.");
            var layout=new Json();
            Check(IslandDashboardSettings.Move(layout,"storage",-1) && IslandDashboardSettings.Move(layout,"storage",-1),"Moving a section up.");
            Check(!IslandDashboardSettings.Move(layout,"media",-1),"The first section cannot move up.");
            IslandDashboardSettings.Show(layout,"storage",true);IslandDashboardSettings.Show(layout,"clock",false);
            // Persistence: serialise and read back as Panels.exe would.
            var text=new JavaScriptSerializer().Serialize(layout);
            var back=new JavaScriptSerializer().Deserialize<Json>(text);
            IslandPreferences.Validate(back);
            var order=IslandDashboardSettings.Sections(back).Select(s=>s.Key).ToArray();
            Check(order.SequenceEqual(new[]{"media","clock","toggles","storage","system","notifications"}),"Section order survives a save: "+String.Join(",",order));
            Check(IslandDashboardSettings.Read(back).Visible.SequenceEqual(new[]{"media","toggles","storage","system"}),"Section visibility survives a save.");
            // Older or hand-edited lists: unknown ids dropped, missing ones appended.
            var partial=Profile(new ArrayList{new Json{{"id","system"}},new Json{{"id","media"},{"show",false}}});
            Check(IslandDashboardSettings.Sections(partial).Select(s=>s.Key).SequenceEqual(new[]{"system","media","clock","toggles","notifications","storage"}) &&
                  IslandDashboardSettings.Read(partial).Visible.SequenceEqual(new[]{"system","clock","toggles"}),"Missing sections are appended with their defaults.");
            foreach(var bad in new object[]{
                new Json{{"zone","edge"}},new Json{{"radius",-1}},new Json{{"radius",401}},new Json{{"openDelay",2.5}},new Json{{"closeDelay","300"}},
                new Json{{"size","huge"}},new Json{{"sections","media"}},new Json{{"sections",new ArrayList{new Json{{"id","weather"}}}}},
                new Json{{"sections",new ArrayList{new Json{{"id","media"}},new Json{{"id","media"}}}}},
                new Json{{"sections",new ArrayList{new Json{{"id","media"},{"show",1}}}}},"compact"}){
                bool rejected=false;
                try{IslandPreferences.Validate(new Json{{"dynamicIsland",new Json{{"dashboard",bad}}}});}catch(FormatException){rejected=true;}
                Check(rejected,"Invalid dashboard settings accepted: "+new JavaScriptSerializer().Serialize(bad));
            }
            bool flag=false;try{IslandPreferences.Validate(new Json{{"dynamicIsland",new Json{{"expandOnHover","yes"}}}});}catch(FormatException){flag=true;}
            Check(flag,"Expand on hover must be true or false.");
            Check(IslandDashboardView.Spring(0)==0 && Math.Abs(IslandDashboardView.Spring(1)-1)<1e-9 && IslandDashboardView.Spring(.25)>.45 &&
                  Enumerable.Range(1,100).All(i=>IslandDashboardView.Spring(i/100.0)>=IslandDashboardView.Spring((i-1)/100.0)),"The spring rises monotonically from 0 to 1 without overshoot.");
        }

        static void Window()
        {
            var plain=new IslandWindow(new Json{{"theme",new Json{{"panel","#202020"}}}});
            try{Check(!plain.DashboardEnabled && plain.DashboardView==null,"Without the option the island has no dashboard.");}finally{plain.Close();}
            var layout=Profile(new ArrayList{new Json{{"id","media"}},new Json{{"id","clock"}},new Json{{"id","toggles"}},new Json{{"id","system"}},new Json{{"id","notifications"},{"show",true}}});
            var island=new IslandWindow(layout);
            try{
                var view=island.DashboardView;
                Check(island.DashboardEnabled && view!=null && view.Visibility!=Visibility.Visible && !island.Interactive,"The dashboard starts hidden and click-through.");
                Check(view.Order.SequenceEqual(new[]{"media","clock","toggles","system","notifications"}),"The window builds the sections in order.");
                Check(view.Cards.Select(c=>System.Windows.Automation.AutomationProperties.GetName(c)).Take(2).SequenceEqual(new[]{"Media, nothing playing","Clock and calendar"}),
                    "Sections carry UI Automation names.");
                var peer=System.Windows.Automation.Peers.UIElementAutomationPeer.CreatePeerForElement(island);
                var expand=peer.GetPattern(System.Windows.Automation.Peers.PatternInterface.ExpandCollapse) as System.Windows.Automation.Provider.IExpandCollapseProvider;
                Check(expand!=null && expand.ExpandCollapseState==System.Windows.Automation.ExpandCollapseState.Collapsed,"The island offers Expand/Collapse.");
                expand.Expand();
                Check(island.DashboardShown && island.Hover.Pinned && island.Interactive && view.Visibility==Visibility.Visible,"Expand opens the dashboard and makes it clickable.");
                if(SystemParameters.ClientAreaAnimation){
                    island.DashboardFrameAt(.5);
                    Check(island.DashWidth>IslandFace.IdleWidth && island.DashWidth<view.OuterWidth(island.Face) && view.Cards.First().Opacity>0 && view.Cards.Last().Opacity<1,
                        "Halfway, the shape is between pill and panel and the sections are staggered.");
                }
                island.FinishDashboardAnimation();
                Check(Math.Abs(island.DashWidth-view.OuterWidth(island.Face))<.01 && view.Cards.All(c=>c.Opacity==1) && expand.ExpandCollapseState==System.Windows.Automation.ExpandCollapseState.Expanded,
                    "Fully open: panel size, every section shown.");
                // Feedback while open: announced, but the shape stays; a notification waits.
                int announced=island.Announced;
                island.PresentLevel(false,40,false);
                island.PresentNotification("Mail","Hello","World");
                Check(island.Announced==announced+1 && Math.Abs(island.DashWidth-view.OuterWidth(island.Face))<.01,"Level feedback does not reshape an open dashboard.");
                expand.Collapse();island.FinishDashboardAnimation();
                Check(!island.DashboardShown && !island.Interactive && view.Visibility!=Visibility.Visible,"Collapse closes it and restores click-through.");
                Check(island.Announcement=="Notification from Mail. Hello. World.","A notification that arrived while open shows after it closes.");
                island.ClearFeedback();
                Check(!island.DashboardShown && island.Hover.State==IslandHoverMachine.Phase.Closed,"Clearing feedback drops the dashboard.");
            }finally{island.Close();}
        }

        // ---------------- Renders ----------------
        static void Save(FrameworkElement element,string file,double width,double height,Action<DrawingContext> backdrop)
        {
            element.Measure(new Size(width,height));element.Arrange(new Rect(0,0,width,height));element.UpdateLayout();
            int w=(int)Math.Ceiling(width),h=(int)Math.Ceiling(height);
            var visual=new DrawingVisual();
            using(var dc=visual.RenderOpen())backdrop(dc);
            var image=new RenderTargetBitmap(w*2,h*2,192,192,PixelFormats.Pbgra32);
            image.Render(visual);image.Render(element);
            var encoder=new PngBitmapEncoder();encoder.Frames.Add(BitmapFrame.Create(image));
            Directory.CreateDirectory(Path.GetDirectoryName(file));
            using(var stream=File.Create(file))encoder.Save(stream);
        }
        static void Wallpaper(DrawingContext dc,double w,double h,bool bar)
        {
            var sky=new LinearGradientBrush(Color.FromRgb(0x24,0x2B,0x45),Color.FromRgb(0x5B,0x3A,0x5E),new Point(0,0),new Point(1,1));
            dc.DrawRectangle(sky,null,new Rect(0,0,w,h));
            dc.DrawEllipse(new RadialGradientBrush(Color.FromArgb(0x70,0xE8,0x9A,0x6A),Color.FromArgb(0,0xE8,0x9A,0x6A)),null,new Point(w*.78,h*.85),w*.4,h*.5);
            if(bar)dc.DrawRectangle(new SolidColorBrush(Color.FromRgb(0x16,0x16,0x16)),null,new Rect(0,0,w,36));
        }
        static void Render(string dir)
        {
            var data=IslandDashboardData.Sample(new DateTime(2026,11,28,14,32,0));
            var all=new ArrayList{new Json{{"id","media"}},new Json{{"id","clock"}},new Json{{"id","toggles"}},new Json{{"id","system"}},
                new Json{{"id","notifications"},{"show",true}},new Json{{"id","storage"},{"show",true}}};
            foreach(var size in IslandDashboardSettings.Sizes){
                var layout=Profile(size=="large"?all:new ArrayList{new Json{{"id","media"}},new Json{{"id","clock"}},new Json{{"id","toggles"}},new Json{{"id","system"}}},size);
                var shot=IslandDashboardView.Preview(layout,data,1);
                double w=shot.Width+160,h=shot.Height+60;
                var frame=new Grid{Width=w,Height=h};shot.HorizontalAlignment=HorizontalAlignment.Center;shot.VerticalAlignment=VerticalAlignment.Top;frame.Children.Add(shot);
                Save(frame,Path.Combine(dir,"island-dashboard-"+size+".png"),w,h,dc=>Wallpaper(dc,w,h,false));
            }
            // Hanging from a top bar in the bar's fill, and a frame mid-morph.
            var merged=Profile(new ArrayList{new Json{{"id","media"}},new Json{{"id","clock"}},new Json{{"id","toggles"}},new Json{{"id","system"}}});
            foreach(var t in new[]{1.0,.18,.4}){
                var shot=IslandDashboardView.Preview(merged,data,t,"#161616",100);
                double w=shot.Width+160,h=shot.Height+70;
                var frame=new Grid{Width=w,Height=h};
                shot.HorizontalAlignment=HorizontalAlignment.Center;shot.VerticalAlignment=VerticalAlignment.Top;shot.Margin=new Thickness(0,35,0,0);
                frame.Children.Add(shot);
                Save(frame,Path.Combine(dir,t==1?"island-dashboard-bar.png":"island-dashboard-morph-"+(int)(t*100)+".png"),w,h,dc=>Wallpaper(dc,w,h,true));
            }
        }
    }
}
