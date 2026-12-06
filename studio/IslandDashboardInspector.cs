using System;
using System.Linq;
using System.Windows;
using System.Windows.Automation;
using System.Windows.Controls;
using System.Windows.Media;
using Json=System.Collections.Generic.Dictionary<string,object>;

namespace DesktopStudio
{
    // Appearance › Island: the hover dashboard's options, its section list (shown, and in what
    // order) and a static preview of the expanded island.
    internal sealed partial class Editor
    {
        void IslandDashboardInspector()
        {
            var choice=IslandDashboardSettings.Read(layout);
            Section("Hover dashboard");
            Check("Expand on hover",choice.Enabled,value=>
                Change(()=>IslandPreferences.Set(layout,"expandOnHover",value),value?"The island now expands into a dashboard on hover.":"Turned off the island dashboard."));
            if(!choice.Enabled){
                Explain("Point at the island to grow it into a dashboard with media, the calendar, quick toggles and system meters.");
                return;
            }
            Explain("The island grows into a dashboard while you point at it and closes shortly after you move away. It never opens over a fullscreen app or during a drag. Screen readers can expand it from the island.");
            Select("Hover zone",new[]{"The island only","Around the island"},choice.Radius?1:0,
                i=>SetDashboard("zone",i==1?"radius":"pill","Updated the hover zone."));
            if(choice.Radius)DashboardNumber("radius","Zone radius (DIP)",choice.Reach,0,IslandDashboardSettings.MaxReach);
            DashboardNumber("openDelay","Open delay (ms)",choice.OpenDelay,0,IslandDashboardSettings.MaxOpenDelay);
            DashboardNumber("closeDelay","Close delay (ms)",choice.CloseDelay,0,IslandDashboardSettings.MaxCloseDelay);
            Select("Panel size",IslandDashboardSettings.SizeLabels,Math.Max(0,Array.IndexOf(IslandDashboardSettings.Sizes,choice.Size)),
                i=>SetDashboard("size",IslandDashboardSettings.Sizes[i],"Updated the dashboard size."));
            Label("Sections");
            Explain("Sections fill the shortest column in this order.");
            var list=new StackPanel{Margin=new Thickness(0,2,0,0)};
            AutomationProperties.SetName(list,"Dashboard sections");
            for(int i=0;i<choice.Sections.Count;i++)list.Children.Add(SectionRow(choice.Sections[i].Key,choice.Sections[i].Value,i,choice.Sections.Count));
            Side.Children.Add(list);
            if(choice.Sections.Any(s=>s.Key=="notifications" && s.Value) && !IslandPreferences.Flag(layout,"notifications"))
                Explain("Notifications appear once Windows notifications is on for the island.");
            var view=new Viewbox{Stretch=Stretch.Uniform,StretchDirection=StretchDirection.DownOnly,IsHitTestVisible=false,
                Child=IslandDashboardView.Preview(layout,IslandDashboardData.Sample(DateTime.Now),1)};
            var frame=new Border{Background=SystemParameters.HighContrast?SystemColors.WindowBrush:DashboardBackdrop(),
                Child=view,Padding=new Thickness(10,0,10,10),Margin=new Thickness(0,10,0,0),CornerRadius=new CornerRadius(7),ClipToBounds=true};
            AutomationProperties.SetName(frame,"Dashboard preview");
            Side.Children.Add(frame);
        }

        static Brush DashboardBackdrop()
        {
            var b=new LinearGradientBrush(Color.FromRgb(0x24,0x2B,0x45),Color.FromRgb(0x5B,0x3A,0x5E),new Point(0,0),new Point(1,1));
            b.Freeze();return b;
        }

        void SetDashboard(string key,object value,string message)
        {
            Change(()=>IslandDashboardSettings.Set(layout,key,value),message);
        }

        void DashboardNumber(string key,string title,int value,int min,int max)
        {
            Label(title);
            Side.Children.Add(TextField(title,value.ToString(),text=>{
                int n;
                if(!Int32.TryParse(text,out n) || n<min || n>max){Refresh();NoteError(title+" must be between "+min+" and "+max+".");return;}
                SetDashboard(key,n,"Updated "+title.ToLowerInvariant()+".");
            }));
        }

        FrameworkElement SectionRow(string id,bool shown,int index,int count)
        {
            string name=IslandDashboardSettings.Label(id);
            var row=new DockPanel{Margin=new Thickness(0,1,0,1)};
            Func<string,string,int,bool,Button> arrow=(glyph,label,delta,enabled)=>{
                var icon=new TextBlock{Text=glyph,FontFamily=new FontFamily("Segoe Fluent Icons, Segoe MDL2 Assets"),FontSize=10,
                    HorizontalAlignment=HorizontalAlignment.Center,VerticalAlignment=VerticalAlignment.Center};
                var b=new Button{Content=icon,Width=30,MinHeight=26,Padding=new Thickness(0),HorizontalContentAlignment=HorizontalAlignment.Center,
                    Margin=new Thickness(4,0,0,0),IsEnabled=enabled,ToolTip=label};
                AutomationProperties.SetName(b,label);
                b.Click+=delegate{
                    if(building)return;
                    Change(()=>IslandDashboardSettings.Move(layout,id,delta),"Moved "+name+(delta<0?" up.":" down."));
                    FocusSectionArrow(name,delta);
                };
                return b;
            };
            var down=arrow("","Move "+name+" down",1,index<count-1);
            var up=arrow("","Move "+name+" up",-1,index>0);
            DockPanel.SetDock(down,Dock.Right);DockPanel.SetDock(up,Dock.Right);
            row.Children.Add(down);row.Children.Add(up);
            var box=new CheckBox{Content=name,IsChecked=shown,VerticalAlignment=VerticalAlignment.Center};
            AutomationProperties.SetHelpText(box,"Position "+(index+1)+" of "+count);
            box.Click+=delegate{
                if(building)return;
                bool on=box.IsChecked==true;
                Change(()=>IslandDashboardSettings.Show(layout,id,on),(on?"Showing ":"Hid ")+name+" in the island dashboard.");
            };
            row.Children.Add(box);
            return row;
        }

        // The inspector is rebuilt after each change; keep keyboard focus on the moved section's arrow.
        void FocusSectionArrow(string name,int delta)
        {
            window.Dispatcher.BeginInvoke(System.Windows.Threading.DispatcherPriority.Loaded,new Action(()=>{
                string wanted="Move "+name+(delta<0?" up":" down"),other="Move "+name+(delta<0?" down":" up");
                var buttons=MergedElements(Side).OfType<Button>().ToList();
                var target=buttons.FirstOrDefault(b=>AutomationProperties.GetName(b)==wanted && b.IsEnabled)??
                           buttons.FirstOrDefault(b=>AutomationProperties.GetName(b)==other && b.IsEnabled);
                if(target!=null)target.Focus();
            }));
        }
    }
}
