using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.Globalization;
using System.Linq;
using System.Management;
using System.Threading.Tasks;
using System.Windows;
using System.Windows.Automation;
using System.Windows.Controls;
using System.Windows.Markup;
using System.Windows.Media;
using System.Windows.Threading;
using Microsoft.Win32;

namespace DesktopStudio.Panels
{
    static class IndicatorPanel
    {
        internal static int Percent(double value){return Double.IsNaN(value)?0:(int)Math.Max(0,Math.Min(100,Math.Round(value,MidpointRounding.AwayFromZero)));}
        internal static void Build(PanelWindow panel,bool brightness){new IndicatorControls(panel,brightness);}
        // The unfilled rail: the muted ink at about two thirds, so the rail reads at 3:1 or more on the panel.
        internal const byte RailAlpha=170;
        internal static Brush Rail(Brush muted)
        {
            var solid=muted as SolidColorBrush;
            return solid==null?muted:new SolidColorBrush(Color.FromArgb(RailAlpha,solid.Color.R,solid.Color.G,solid.Color.B));
        }
        internal static ControlTemplate MeterTemplate(int thickness)
        {
            string size=Math.Max(2,Math.Min(16,thickness)).ToString(CultureInfo.InvariantCulture);
            // Keyboard focus draws a 2 px ring in the panel's ink around the whole slider and rims the
            // thumb in ink, both well above 3:1 against the panel.
            string markup=@"<ControlTemplate xmlns='http://schemas.microsoft.com/winfx/2006/xaml/presentation' xmlns:x='http://schemas.microsoft.com/winfx/2006/xaml' TargetType='Slider'>
                <Grid Background='Transparent' Height='32'><Border x:Name='ring' BorderBrush='{DynamicResource PanelInk}' BorderThickness='2' CornerRadius='10' Margin='-5,0' Visibility='Hidden' IsHitTestVisible='False'/>
                <Track x:Name='PART_Track' Minimum='{TemplateBinding Minimum}' Maximum='{TemplateBinding Maximum}' Value='{Binding Value, RelativeSource={RelativeSource TemplatedParent}, Mode=TwoWay}'>
                <Track.DecreaseRepeatButton><RepeatButton Command='Slider.DecreaseLarge' Focusable='False'><RepeatButton.Template><ControlTemplate TargetType='RepeatButton'><Border Background='{Binding Foreground,RelativeSource={RelativeSource AncestorType=Slider}}' Height='HEIGHT' CornerRadius='5'/></ControlTemplate></RepeatButton.Template></RepeatButton></Track.DecreaseRepeatButton>
                <Track.Thumb><Thumb Width='17' Height='21'><Thumb.Template><ControlTemplate TargetType='Thumb'><Border x:Name='knob' Background='{Binding Foreground,RelativeSource={RelativeSource AncestorType=Slider}}' BorderBrush='{Binding BorderBrush,RelativeSource={RelativeSource AncestorType=Slider}}' BorderThickness='2' CornerRadius='8'/>
                  <ControlTemplate.Triggers><DataTrigger Binding='{Binding IsKeyboardFocused,RelativeSource={RelativeSource AncestorType=Slider}}' Value='True'><Setter TargetName='knob' Property='BorderBrush' Value='{DynamicResource PanelInk}'/></DataTrigger></ControlTemplate.Triggers></ControlTemplate></Thumb.Template></Thumb></Track.Thumb>
                <Track.IncreaseRepeatButton><RepeatButton Command='Slider.IncreaseLarge' Focusable='False'><RepeatButton.Template><ControlTemplate TargetType='RepeatButton'><Border Background='{Binding Background,RelativeSource={RelativeSource AncestorType=Slider}}' Height='HEIGHT' CornerRadius='5'/></ControlTemplate></RepeatButton.Template></RepeatButton></Track.IncreaseRepeatButton>
                </Track></Grid>
                <ControlTemplate.Triggers><Trigger Property='IsKeyboardFocused' Value='True'><Setter TargetName='ring' Property='Visibility' Value='Visible'/></Trigger></ControlTemplate.Triggers></ControlTemplate>";
            return (ControlTemplate)XamlReader.Parse(markup.Replace("HEIGHT",size));
        }
        internal static void Test()
        {
            if(Percent(-7)!=0 || Percent(110)!=100 || Percent(54.5)!=55 ||
                IndicatorBrightness.SupportedLevel(58,new byte[]{80,40,60})!=60 ||
                IndicatorBrightness.SupportedLevel(13,new byte[0])!=13 || MeterTemplate(10)==null)
                throw new InvalidOperationException("Volume or brightness control settings failed.");
            // Focus and rail cues reach 3:1 against the default panel.
            var surface=Color.FromRgb(0x21,0x21,0x21);
            var rail=((SolidColorBrush)Rail(new SolidColorBrush(Color.FromRgb(0xB8,0xB8,0xB8)))).Color;
            Func<byte,byte,byte> mix=(fg,bg)=>(byte)Math.Round((fg*rail.A+bg*(255-rail.A))/255.0);
            var shown=Color.FromRgb(mix(rail.R,surface.R),mix(rail.G,surface.G),mix(rail.B,surface.B));
            if(ControlLook.Ratio(shown,surface)<3)throw new InvalidOperationException("The slider rail must contrast 3:1 with the panel.");
            var template=MeterTemplate(4);
            var slider=new System.Windows.Controls.Slider{Template=template};
            slider.ApplyTemplate();
            var ring=template.FindName("ring",slider) as System.Windows.Controls.Border;
            if(ring==null || ring.BorderThickness.Left<2 || template.Triggers.Count==0)
                throw new InvalidOperationException("Sliders must draw a 2 px focus ring.");
        }
    }

    sealed class IndicatorControls
    {
        readonly PanelWindow panel;
        readonly bool light,compact;
        readonly Grid meter;
        readonly Slider slider;
        readonly TextBlock readout,label,glyph;
        readonly Button mute;
        readonly ComboBox displays;
        readonly IndicatorAudio audio;
        ManagementEventWatcher brightnessEvents;
        MonitorBrightness monitorBrightness;
        readonly List<MonitorBrightness> retiredBrightness=new List<MonitorBrightness>();
        List<MonitorBrightness.Display> monitors;
        bool changing,muted,writing,closeAfterWrite;
        volatile bool closed;
        int discovery;
        readonly Dictionary<MonitorBrightness.Display,int> brightnessQueue=new Dictionary<MonitorBrightness.Display,int>();
        readonly DispatcherTimer brightnessCommit;
        // Compact: the control center's rows, without the button row; the speaker glyph mutes.
        internal IndicatorControls(PanelWindow host,bool brightness,bool compactRow=false)
        {
            panel=host;light=brightness;compact=compactRow;
            string caption=light?"Display brightness":"Output volume";
            meter=new Grid{Margin=new Thickness(0,compact?8:3,0,compact?0:4)};
            meter.ColumnDefinitions.Add(new ColumnDefinition{Width=GridLength.Auto});meter.ColumnDefinitions.Add(new ColumnDefinition());meter.ColumnDefinitions.Add(new ColumnDefinition{Width=GridLength.Auto});
            label=new TextBlock{Text=caption,Foreground=panel.Muted,FontSize=13,VerticalAlignment=VerticalAlignment.Center};
            glyph=new TextBlock{Text=light?"\uE706":"\uE767",FontFamily=PanelWindow.IconFont,Foreground=panel.Accent,FontSize=19,VerticalAlignment=VerticalAlignment.Center,Margin=new Thickness(0,0,9,0)};
            readout=new TextBlock{Text="—",Foreground=panel.Ink,FontSize=compact?14:24,FontWeight=FontWeights.SemiBold,VerticalAlignment=VerticalAlignment.Center,
                Visibility=panel.Flag("showValue",true)?Visibility.Visible:Visibility.Collapsed};
            meter.Children.Add(glyph);Grid.SetColumn(label,1);meter.Children.Add(label);Grid.SetColumn(readout,2);meter.Children.Add(readout);
            panel.Body.Children.Add(meter);
            slider=new Slider{Minimum=0,Maximum=100,SmallChange=1,LargeChange=5,TickFrequency=1,IsSnapToTickEnabled=true,IsMoveToPointEnabled=true,Height=38,
                IsEnabled=false,Foreground=panel.Accent,Background=Rail(panel.Muted),BorderBrush=panel.Surface,Template=IndicatorPanel.MeterTemplate(panel.Number("meterThickness",6,2,16))};
            AutomationProperties.SetName(slider,caption);panel.Body.Children.Add(slider);
            var buttons=new WrapPanel{Margin=new Thickness(0,10,0,0)};
            if(light){
                displays=new ComboBox{Visibility=Visibility.Collapsed,Margin=new Thickness(0,2,0,4)};
                AutomationProperties.SetName(displays,"Display");panel.Body.Children.Add(displays);
                displays.SelectionChanged+=delegate{if(!changing){WriteBrightness();ShowDisplay();}};
                brightnessCommit=new DispatcherTimer{Interval=TimeSpan.FromMilliseconds(65)};
                brightnessCommit.Tick+=delegate{brightnessCommit.Stop();WriteBrightness();};
                buttons.Children.Add(panel.ActionButton("Refresh displays",FindDisplays));
            }else{
                mute=panel.ActionButton("Mute",delegate{
                    try{audio.SetMute(!muted);ReadVolume(false);}catch(Exception e){AudioUnavailable(e);}
                });mute.IsEnabled=false;buttons.Children.Add(mute);
                audio=new IndicatorAudio(rebind=>{
                    if(!closed && !panel.Dispatcher.HasShutdownStarted)panel.Dispatcher.BeginInvoke((Action)delegate{if(!closed)ReadVolume(rebind);});
                });
            }
            buttons.Children.Add(panel.ActionButton(light?"Display settings":"Sound settings",delegate{
                try{Process.Start(new ProcessStartInfo(light?"ms-settings:display":"ms-settings:sound"){UseShellExecute=true});}
                catch(Exception e){panel.Note(e.GetBaseException().Message);}
            }));
            if(!compact)panel.Body.Children.Add(buttons);
            else if(!light){
                glyph.Cursor=System.Windows.Input.Cursors.Hand;glyph.ToolTip="Mute or unmute";
                glyph.MouseLeftButtonUp+=delegate{try{audio.SetMute(!muted);ReadVolume(false);}catch(Exception e){AudioUnavailable(e);}};
            }
            slider.ValueChanged+=delegate{
                if(changing || closed || !slider.IsEnabled)return;
                int v=IndicatorPanel.Percent(slider.Value);SetText(v);
                if(light){
                    var active=CurrentDisplay();if(active==null)return;
                    brightnessQueue[active]=active.Wmi!=null?IndicatorBrightness.SupportedLevel(v,active.Wmi.Levels):v;
                    brightnessCommit.Stop();brightnessCommit.Start();
                }else try{audio.Set(v);}catch(Exception e){AudioUnavailable(e);}
            };
            panel.Closing+=delegate(object sender,System.ComponentModel.CancelEventArgs e){
                if(!light || (!writing && brightnessQueue.Count==0))return;
                // Complete the last user adjustment before this transient process exits.
                e.Cancel=true;closeAfterWrite=true;slider.IsEnabled=false;brightnessCommit.Stop();
                if(!writing)panel.Dispatcher.BeginInvoke((Action)WriteBrightness);
            };
            panel.Closed+=delegate{
                closed=true;++discovery;
                if(light){
                    SystemEvents.DisplaySettingsChanged-=DisplayChanged;
                    brightnessCommit.Stop();
                    if(brightnessEvents!=null){try{brightnessEvents.Stop();}catch(ManagementException){}brightnessEvents.Dispose();brightnessEvents=null;}
                    if(monitorBrightness!=null){monitorBrightness.Dispose();monitorBrightness=null;}
                    foreach(var old in retiredBrightness)old.Dispose();
                    retiredBrightness.Clear();
                }else audio.Dispose();
            };
            // Start the WMI + DDC/CI search from the running dispatcher. Built before Application.Run, the
            // panel has no synchronization context yet, so the await would resume off the UI thread.
            if(light){SystemEvents.DisplaySettingsChanged+=DisplayChanged;panel.Dispatcher.BeginInvoke((Action)FindDisplays,DispatcherPriority.Loaded);}
            else ReadVolume(true);
        }
        static Brush Rail(Brush muted){return IndicatorPanel.Rail(muted);}
        void SetText(int v){readout.Text=v.ToString(CultureInfo.CurrentCulture)+"%";}
        void SetValue(int v)
        {
            changing=true;
            try{slider.Value=v;SetText(v);}finally{changing=false;}
        }
        void ReadVolume(bool reconnect)
        {
            try{
                if(reconnect)audio.Connect();
                int value=audio.Read(out muted);slider.IsEnabled=mute.IsEnabled=true;
                SetValue(value);mute.Content=muted?"Unmute":"Mute";label.Text=muted?"Output muted":"Output volume";
                if(compact)glyph.Text=muted?"":"";
                panel.Note("");
            }catch(Exception e){AudioUnavailable(e);}
        }
        void AudioUnavailable(Exception error)
        {
            slider.IsEnabled=mute.IsEnabled=false;readout.Text="—";
            panel.Note("Windows could not access the default playback device. "+error.GetBaseException().Message);
        }
        MonitorBrightness.Display CurrentDisplay()
        {
            return monitors!=null && displays.SelectedIndex>=0 && displays.SelectedIndex<monitors.Count ? monitors[displays.SelectedIndex]:null;
        }
        void DisplayChanged(object sender,EventArgs eventArgs)
        {
            if(!closed && !panel.Dispatcher.HasShutdownStarted)panel.Dispatcher.BeginInvoke((Action)delegate{if(!closed)FindDisplays();});
        }
        static bool SameDisplay(MonitorBrightness.Display a,MonitorBrightness.Display b)
        {
            if(a.Wmi!=null || b.Wmi!=null)return a.Wmi!=null && b.Wmi!=null && String.Equals(a.Wmi.Instance,b.Wmi.Instance,StringComparison.OrdinalIgnoreCase);
            return String.Equals(a.Device,b.Device,StringComparison.OrdinalIgnoreCase) && a.Name==b.Name;
        }
        async void FindDisplays()
        {
            int request=++discovery;var previous=CurrentDisplay();slider.IsEnabled=false;
            if(!compact)panel.Note("Reading displays…");
            try{
                var found=await Task.Run((Func<MonitorBrightness>)MonitorBrightness.Read);
                if(closed || request!=discovery){found.Dispose();return;}
                var oldBrightness=monitorBrightness;
                monitorBrightness=found;
                if(oldBrightness!=null){if(writing)retiredBrightness.Add(oldBrightness);else oldBrightness.Dispose();}
                changing=true;
                try{
                    monitors=found.Displays;displays.Items.Clear();
                    var captions=ControlCenter.Captions(monitors);
                    for(int i=0;i<monitors.Count;i++)displays.Items.Add(captions[i]);
                    int selected=previous==null?0:monitors.FindIndex(item=>SameDisplay(item,previous));
                    if(monitors.Count>0)displays.SelectedIndex=Math.Max(0,selected);
                    displays.Visibility=monitors.Count>1?Visibility.Visible:Visibility.Collapsed;
                }finally{changing=false;}
                ShowDisplay();
                if(monitors.Any(d=>d.Wmi!=null) && brightnessEvents==null)ListenForBrightness();
            }catch(Exception e){
                if(closed || request!=discovery)return;
                monitors=null;displays.Visibility=Visibility.Collapsed;ShowDisplay();
                if(!(e is ManagementException))panel.Note("Windows could not read brightness. "+e.GetBaseException().Message);
            }
        }
        void ShowDisplay()
        {
            var current=CurrentDisplay();slider.IsEnabled=current!=null;
            if(compact){
                // The control center simply leaves out brightness on displays without Windows control.
                meter.Visibility=slider.Visibility=current==null?Visibility.Collapsed:Visibility.Visible;
                if(current!=null)SetValue(current.Percent);
                panel.Note("");
                return;
            }
            if(current==null){readout.Text="—";panel.Note("This display does not expose Windows brightness control. Use its on-screen controls or open Display settings.");}
            else{SetValue(current.Percent);panel.Note("");}
        }
        void ListenForBrightness()
        {
            try{
                brightnessEvents=new ManagementEventWatcher(IndicatorBrightness.Namespace,"SELECT InstanceName,Brightness FROM WmiMonitorBrightnessEvent");
                brightnessEvents.EventArrived+=(s,e)=>{
                    string instance=Convert.ToString(e.NewEvent["InstanceName"]);int v=Convert.ToInt32(e.NewEvent["Brightness"]);
                    if(closed || panel.Dispatcher.HasShutdownStarted)return;
                    panel.Dispatcher.BeginInvoke((Action)delegate{
                        if(closed || monitors==null || writing || brightnessQueue.Count!=0)return;
                        var display=monitors.FirstOrDefault(d=>d.Wmi!=null && d.Wmi.Instance.Equals(instance,StringComparison.OrdinalIgnoreCase));
                        if(display!=null){display.Wmi.Value=v;display.Percent=v;if(display==CurrentDisplay())SetValue(v);}
                    });
                };
                brightnessEvents.Start();
            }catch(Exception){if(brightnessEvents!=null)brightnessEvents.Dispose();brightnessEvents=null;}
        }
        async void WriteBrightness()
        {
            if(writing || brightnessQueue.Count==0)return;
            writing=true;
            try{
                while(brightnessQueue.Count!=0){
                    var pending=brightnessQueue.First();var target=pending.Key;int v=pending.Value;
                    brightnessQueue.Remove(target);
                    try{
                        var owner=monitorBrightness;
                        string problem=await Task.Run(()=>owner!=null?owner.Write(target,v):null);
                        if(problem!=null)throw new InvalidOperationException(problem);
                        if(!closed && target==CurrentDisplay() && !brightnessQueue.ContainsKey(target)){SetValue(v);panel.Note("");}
                    }catch(Exception e){
                        if(!closed && target==CurrentDisplay() && !brightnessQueue.ContainsKey(target)){SetValue(target.Percent);panel.Note("Could not set brightness. "+e.GetBaseException().Message);}
                    }
                }
            }finally{
                writing=false;
                foreach(var old in retiredBrightness)old.Dispose();
                retiredBrightness.Clear();
                if(closeAfterWrite && !closed)panel.Close();
            }
        }
    }
}
