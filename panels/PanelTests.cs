using System;
using System.Collections.Generic;
using System.IO;
using System.Linq;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Input;
using System.Windows.Media;
using Json=System.Collections.Generic.Dictionary<string,object>;

namespace DesktopStudio.Panels
{
    internal static class PanelTests
    {
        static void Check(bool value,string failure){if(!value)throw new InvalidOperationException(failure);}
        // Lays an unshown panel out at its width and saves it over a mid-grey backdrop, for visual checks.
        internal static void Render(PanelWindow panel,string file)
        {
            var root=panel.Frame;
            double width=Double.IsNaN(panel.Width)?360:panel.Width;
            root.Measure(new Size(width,Double.PositiveInfinity));
            root.Arrange(new Rect(0,0,width,root.DesiredSize.Height));
            root.UpdateLayout();
            int w=(int)Math.Ceiling(width),h=(int)Math.Ceiling(Math.Max(1,root.DesiredSize.Height));
            var visual=new DrawingVisual();
            using(var dc=visual.RenderOpen()){
                dc.DrawRectangle(new SolidColorBrush(Color.FromRgb(0x5A,0x5A,0x5A)),null,new Rect(0,0,w,h));
                dc.DrawRectangle(new VisualBrush(root){Stretch=Stretch.None,AlignmentX=AlignmentX.Left,AlignmentY=AlignmentY.Top},null,new Rect(0,0,w,h));
            }
            var image=new System.Windows.Media.Imaging.RenderTargetBitmap(w,h,96,96,PixelFormats.Pbgra32);
            image.Render(visual);
            var encoder=new System.Windows.Media.Imaging.PngBitmapEncoder();
            encoder.Frames.Add(System.Windows.Media.Imaging.BitmapFrame.Create(image));
            Directory.CreateDirectory(Path.GetDirectoryName(file));
            using(var stream=File.Create(file))encoder.Save(stream);
        }
        static void Click(Button b){b.RaiseEvent(new RoutedEventArgs(System.Windows.Controls.Primitives.ButtonBase.ClickEvent,b));}
        static string Caption(Button b){return ((TextBlock)((StackPanel)b.Content).Children[1]).Text;}
        internal static void Run(string renderDir=null)
        {
            WallpaperHost.Test();
            StartPanel.Test();
            TrayPanel.Test();
            Check(TrayPanel.Label(" Discord")=="Discord" && TrayPanel.Label("Clock 22:03\n‎21/‎11/‎2026")=="Clock 22:03" &&
                  TrayPanel.Label("Tray Input Indicator English (United Kingdom)\r\nGerman")=="Tray Input Indicator English (United Kingdom)",
                "Tray button names must use their first readable line.");
            var trayButtons=new List<string>{"Safely Remove Hardware","Steam - synchronizing","Discord","Spotify Free"};
            Check(TrayPanel.Match(trayButtons,TrayPanel.Candidates(@"C:\missing\Discord.exe",""))==2 &&
                  TrayPanel.Match(trayButtons,TrayPanel.Candidates(@"C:\missing\steam.exe","Steam - synchronizing"))==1 &&
                  TrayPanel.Match(trayButtons,TrayPanel.Candidates(@"C:\missing\Spotify.exe","Spotify"))==3 &&
                  TrayPanel.Match(trayButtons,TrayPanel.Candidates(@"C:\missing\nvcontainer.exe",""))==-1,
                "Tray icons must open the button that belongs to their executable.");
            var model=new Json{{"theme",new Json{{"radius",18},{"panel","#242424"}}}};
            foreach(var name in PanelPreferences.Names)
                Check(PanelPreferences.Get(model,name).Count==0,"Older profiles must use the Windows default.");
            Check(!model.ContainsKey("shellPanels"),"Opening Appearance must preserve an existing profile.");
            var settings=PanelPreferences.Get(model,"start",true);
            settings["host"]="studio";settings["width"]=412;settings["radius"]=24;settings["accent"]="#C2AD80";
            settings["showIcons"]=false;settings["columns"]=3;settings["pinsFirst"]=false;settings["appGrid"]=true;
            PanelPreferences.Validate(model);
            foreach(var entry in new Json{{"host","other"},{"spacing",3},{"width",42},{"panel","red"},{"showValue",3},{"columns",7},{"font",""}}){
                var good=new Json(settings);settings[entry.Key]=entry.Value;
                bool rejected=false;try{PanelPreferences.Validate(model);}catch(FormatException){rejected=true;}
                Check(rejected,"Invalid panel option accepted: "+entry.Key);
                settings.Clear();foreach(var item in good)settings[item.Key]=item.Value;
            }
            var list=new[]{new StartPanel.AppEntry{Name="Studio",Id="s"},new StartPanel.AppEntry{Name="Audio studio",Id="a"},new StartPanel.AppEntry{Name="Paint",Id="p"}};
            Check(StartPanel.Filter(list," STU ").Select(x=>x.Id).SequenceEqual(new[]{"s","a"}),"Installed app search order.");
            string dir=Path.Combine(Path.GetTempPath(),"desktop-studio-panels-"+Guid.NewGuid().ToString("N"));
            Directory.CreateDirectory(dir);
            try{
                string pinFile=Path.Combine(dir,"pins.json");
                StartPanel.SavePins(pinFile,new List<string>{"a","s"});
                StartPanel.SavePins(pinFile,new List<string>{"s","p"});
                Check(StartPanel.LoadPins(pinFile).SequenceEqual(new[]{"s","p"}),"Start pin edits must survive reopening.");
                var start=new PanelWindow("start",Path.Combine(dir,"profile.json"),model,"Start test",0,0);
                StartPanel.Build(start);
                Check(start.Radius==24 && start.Width<=412 && start.Width>0 && start.MaxHeight<=680 && start.HeaderControls.Children.OfType<Border>().Any(b=>b.Child is TextBox),"Start style and fixed search field.");
                var sections=start.Body.Children.OfType<TextBlock>().Select(t=>t.Text).ToList();
                Check(sections.IndexOf("All apps")<sections.IndexOf("Pinned"),"Pin placement must match the editor.");
                start.Close();
                PanelSupportTests.Run(dir);
                // Start: power tiles, confirmation, Enter's target and arrow keys.
                var full=new Json{{"theme",new Json{{"panel","#202020"},{"accent","#3DBA6A"},{"radius",15},{"backgroundOpacity",50},{"backdropBlur",true}}},
                    {"shellPanels",new Json{{"start",new Json{{"host","studio"},{"sections",new[]{"user","search","pins","apps","power"}},{"showHeader",true}}}}}};
                PanelPreferences.Validate(full);
                var menuWindow=new PanelWindow("start",Path.Combine(dir,"profile.json"),full,"Start test 2",0,0);
                var menu=StartPanel.Build(menuWindow);
                menu.UseApps(new List<StartPanel.AppEntry>{new StartPanel.AppEntry{Name="Studio",Id="s"},new StartPanel.AppEntry{Name="Audio studio",Id="a"},new StartPanel.AppEntry{Name="Paint",Id="p"}});
                var power=menuWindow.Body.Children.OfType<System.Windows.Controls.Primitives.UniformGrid>().Last();
                var tiles=power.Children.OfType<Button>().ToList();
                Check(tiles.Select(Caption).SequenceEqual(new[]{"Lock","Sleep","Sign out","Restart","Shut down"}),"Start power tiles: Lock, Sleep, Sign out, Restart, Shut down.");
                var head=menuWindow.Frame.Child as DockPanel;
                var close=head==null?null:head.Children.OfType<DockPanel>().SelectMany(d=>d.Children.OfType<Button>()).FirstOrDefault();
                Check(close!=null && close.FontFamily==PanelWindow.IconFont && (string)close.Content=="","The panel close button uses the icon font's close glyph.");
                menu.Search.Text="stu";
                Check(menu.DefaultResult()!=null && menu.DefaultResult().Id=="s" && menu.DefaultButton!=null && menu.DefaultButton.BorderBrush==menuWindow.Accent &&
                      menu.FirstApp()==menu.DefaultButton && System.Windows.Automation.AutomationProperties.GetItemStatus(menu.DefaultButton).IndexOf("Enter",StringComparison.Ordinal)>=0,
                    "While searching, Enter's target is outlined, announced and first for the Down arrow.");
                Check(KeyboardNavigation.GetDirectionalNavigation(menuWindow.Body.Children.OfType<StackPanel>().First(p=>p.Children.OfType<Button>().Any()))==KeyboardNavigationMode.Contained,
                    "Arrow keys move within the results.");
                if(renderDir!=null)Render(menuWindow,Path.Combine(renderDir,"start-search.png"));
                Check(menu.ResultsCaption=="2 results" && menu.ResultsAnnounced>0,"The search result count is shown and announced.");
                int announced=menu.ResultsAnnounced;
                menu.Search.Text="zzz";
                Check(menu.ResultsCaption=="No results" && menu.ResultsAnnounced==announced+1,"An empty search announces no results.");
                menu.Search.Text="";
                Check(menu.ResultsCaption=="All apps","Clearing the search restores the All apps caption.");
                Check(menu.DefaultButton==null && menu.DefaultResult()==null && menu.FirstApp()!=null,"Without a search nothing is outlined; Down goes to the first app.");
                if(renderDir!=null)Render(menuWindow,Path.Combine(renderDir,"start.png"));
                bool ran=false;
                var confirm=menu.ConfirmTile("","Restart","restart",()=>ran=true);
                Click(confirm);
                Check(!ran && menu.Armed && Caption(confirm)=="Confirm" && confirm.BorderBrush==menuWindow.Accent,"The first press of a power tile only asks for confirmation.");
                if(renderDir!=null){power.Children.Add(confirm);Render(menuWindow,Path.Combine(renderDir,"start-confirm.png"));power.Children.Remove(confirm);}
                Check(menuWindow.BeforeEscape() && !menu.Armed && Caption(confirm)=="Restart" && !ran,"Esc cancels a pending power action.");
                Check(!menuWindow.BeforeEscape(),"With nothing pending Esc closes the menu.");
                Click(confirm);Click(confirm);
                Check(ran,"A second press confirms the power action."); // and closes the menu
                // Transparency effects off: the frame is drawn opaque.
                var opaque=SystemLook.Material(new Json{{"backgroundOpacity",50}},false,false);
                Check(SurfaceMaterial.Opacity(opaque)==100,"Opaque material when transparency effects are off.");
                // A resident panel restarts only for its own settings, after the debounce.
                string profile=Path.Combine(dir,"resident.json");
                File.WriteAllText(profile,"{\"theme\":{\"panel\":\"#202020\"},\"shellPanels\":{\"control\":{\"width\":360}},\"widgets\":[1]}");
                var resident=new PanelWindow("control",profile,ProfileFile.Load(profile),"Resident test",0,0){Resident=true};
                File.WriteAllText(profile,"{\"widgets\":[1,2],\"shellPanels\":{\"control\":{\"width\":360}},\"theme\":{\"panel\":\"#202020\"}}");
                resident.CheckProfile();
                Check(!resident.RestartRequested,"A widget edit must not restart the control center.");
                File.WriteAllText(profile,"{\"widgets\":[1,2],\"shellPanels\":{\"control\":{\"width\":380}},\"theme\":{\"panel\":\"#202020\"}}");
                resident.CheckProfile();
                Check(resident.RestartRequested,"A control center edit restarts it while hidden.");
                if(resident.IsLoaded)resident.Close();
                var notice=new PanelWindow("notifications",pinFile,model,"Notifications test",0,0);
                Check(notice.Radius==18,"Panel style must inherit the profile.");
                NotificationPanel.Test(notice);notice.Close();
                var center=new PanelWindow("control",pinFile,model,"Control center test",0,0);
                Check(center.Width>=300 && center.Width<=380,"The control center opens at its Windows-like width.");
                ControlCenter.Test(center);center.Close();
                if(renderDir!=null){
                    var shown=new PanelWindow("control",pinFile,new Json{{"theme",new Json{{"panel","#202020"},{"accent","#CECECE"},{"radius",15}}}},"Control center render",0,0);
                    ControlCenter.Build(shown);
                    Render(shown,Path.Combine(renderDir,"control.png"));
                    shown.Close();
                }
                MonitorBrightness.Test();
                Check(MonitorBrightness.FriendlyNames()!=null,"Monitor model names are read from the display configuration.");
                IndicatorPanel.Test();
                IslandWindow.Test();IslandSources.Test();NotificationHistory.Test();IslandDashboardTests.Run(renderDir);
                if(NotificationPanel.ShortError("Bad thing happened.\r\nMore detail\r\nAt C:\\x.ps1:9 char:9\r\n+ throw")!="Bad thing happened. More detail")
                    throw new Exception("Registration errors must drop the PowerShell trace.");
                Console.WriteLine("PASS   panel preferences, Start search/pins, notification fixtures and indicator controls");
            }finally{Directory.Delete(dir,true);}
        }
    }
}
