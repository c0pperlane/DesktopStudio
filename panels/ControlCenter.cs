using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.Globalization;
using System.Linq;
using System.Threading.Tasks;
using System.Windows;
using System.Windows.Automation;
using System.Windows.Controls;
using System.Windows.Controls.Primitives;
using System.Windows.Media;
using System.Windows.Media.Animation;
using System.Windows.Threading;
using Windows.Devices.Bluetooth;
using Windows.Devices.Enumeration;
using Windows.Devices.Radios;
using Windows.Networking.Connectivity;
using Forms = System.Windows.Forms;

namespace DesktopStudio.Panels
{
    // Desktop Studio's control center, laid out like Windows 11 quick settings: a grid of rounded
    // toggle tiles (icon, name and a state line such as the network or the connected device; the
    // chevron of a split tile opens its picker), the volume slider with mute, mixer and output
    // buttons, one brightness slider for every display (built-in panels and DDC/CI monitors), and
    // a footer with the battery, Windows settings and Desktop Studio. Font, colours, corners,
    // opacity and blur come from the panel style. Opened by Win+A, the System area or any status
    // icon in a bar.
    internal sealed partial class ControlCenter
    {
        sealed class Toggle
        {
            internal Button Button, More;
            internal TextBlock Icon, Label, State;
            internal bool On, Busy, Action;
            internal int Painted = -1;
            internal Action Click;
            internal string Name, Status;
        }
        // A slider with its caption, value, icon (or mute button), extra buttons and a problem line.
        sealed class Level
        {
            internal StackPanel View;
            internal DockPanel Line;
            internal Slider Slider;
            internal TextBlock Caption, Value, Problem;
            internal FrameworkElement Icon;
            internal MonitorBrightness.Display Display;
        }

        readonly PanelWindow panel;
        readonly ControlLook look;
        readonly Toggle wifi, bluetooth, airplane, microphone, sound, display;
        readonly Toggle[] tiles;
        readonly StackPanel sliders = new StackPanel(), brightness = new StackPanel();
        readonly List<Level> brightnessLevels = new List<Level>();
        readonly TextBlock battery = new TextBlock { VerticalAlignment = VerticalAlignment.Center, FontSize = 12.5 };
        readonly TextBlock batteryIcon = ControlLook.Glyph("", 16, null);
        readonly StackPanel power = new StackPanel { Orientation = Orientation.Horizontal, VerticalAlignment = VerticalAlignment.Center };
        readonly DispatcherTimer poll;
        Radio wifiRadio, bluetoothRadio;
        IndicatorAudio speakers, mic;
        Level volumeLevel;
        Slider volume;
        Button volumeIcon;
        bool micMuted, speakersMuted, closed, changing, bluetoothQuery;
        string outputName;
        List<string> bluetoothConnected = new List<string>();
        MonitorBrightness monitors;
        int brightnessRead;

        ControlCenter(PanelWindow host)
        {
            panel = host;
            look = new ControlLook(panel);
            mainPage = new StackPanel();

            var grid = new UniformGrid { Columns = 2, Margin = new Thickness(-4, -4, -4, 6) };
            wifi = Tile("", "Wi-Fi", () => SetRadio(wifiRadio, wifi));
            bluetooth = Tile("", "Bluetooth", () => SetRadio(bluetoothRadio, bluetooth));
            airplane = Tile("", "Airplane mode", ToggleAirplane);
            microphone = Tile("", "Microphone", ToggleMicrophone);
            sound = Tile("", "Sound output", ShowOutputs, true);
            display = Tile("", "Display", () => Open("ms-settings:display"), true);
            tiles = new[] { wifi, bluetooth, airplane, microphone, sound, display };
            // Wi-Fi and Bluetooth tiles are split like Windows': the tile toggles, the chevron opens the picker.
            AttachMore(wifi, ShowWifi);
            AttachMore(bluetooth, ShowBluetooth);
            foreach (var t in tiles) grid.Children.Add(Cell(t));
            mainPage.Children.Add(grid);

            // The sliders sit together on a quiet card, as in Windows.
            var card = new Border { Background = look.Card, CornerRadius = new CornerRadius(look.Corner), Padding = new Thickness(10, 6, 10, 6),
                Margin = new Thickness(0, 6, 0, 0), Child = sliders };
            mainPage.Children.Add(card);
            BuildVolume();
            sliders.Children.Add(brightness);

            var footer = new DockPanel();
            var settings = look.IconButton("", "Windows settings", () => Open("ms-settings:"));
            DockPanel.SetDock(settings, Dock.Right); footer.Children.Add(settings);
            var edit = look.IconButton("", "Edit in Desktop Studio", () => Open(System.IO.Path.Combine(AppDomain.CurrentDomain.BaseDirectory, "Studio.exe")));
            edit.Margin = new Thickness(0, 0, 4, 0);
            DockPanel.SetDock(edit, Dock.Right); footer.Children.Add(edit);
            batteryIcon.Foreground = battery.Foreground = panel.Ink;
            batteryIcon.Margin = new Thickness(4, 0, 8, 0);
            power.Children.Add(batteryIcon); power.Children.Add(battery);
            footer.Children.Add(power);
            mainPage.Children.Add(new Border { BorderBrush = look.Line, BorderThickness = new Thickness(0, 1, 0, 0),
                Padding = new Thickness(0, 10, 0, 0), Margin = new Thickness(0, 12, 0, 0), Child = footer });

            // Pickers (Wi-Fi, Bluetooth, sound output, mixer) slide in as pages over the main view.
            MakePages();

            poll = new DispatcherTimer(DispatcherPriority.Background, panel.Dispatcher) { Interval = TimeSpan.FromSeconds(3) };
            poll.Tick += delegate { RefreshQuiet(); };
            panel.IsVisibleChanged += delegate {
                if (panel.IsVisible) { RefreshOutput(); RefreshQuiet(); ReadBrightness(); poll.Start(); } else poll.Stop();
            };
            panel.Closed += delegate {
                closed = true; poll.Stop();
                CloseMixer();
                if (mic != null) mic.Dispose();
                if (speakers != null) speakers.Dispose();
                if (monitors != null) monitors.Dispose();
            };
            panel.Dispatcher.BeginInvoke((Action)LoadRadios, DispatcherPriority.Loaded);
            ConnectMicrophone();
            RefreshOutput();
            RefreshQuiet();
            // Built before Application.Run there is no synchronization context yet; start the
            // asynchronous display search from the running dispatcher so it resumes on this thread.
            panel.Dispatcher.BeginInvoke((Action)ReadBrightness, DispatcherPriority.Loaded);
        }

        internal static void Build(PanelWindow panel) { new ControlCenter(panel); }

        // ---------------- Tiles ----------------
        Toggle Tile(string glyph, string name, Action click, bool action = false)
        {
            var t = new Toggle { Click = click, Name = name, Action = action };
            t.Icon = ControlLook.Glyph(glyph, 17, null);
            t.Icon.Margin = new Thickness(0, 0, 12, 0);
            t.Label = new TextBlock { Text = name, FontSize = 13, FontWeight = FontWeights.SemiBold, TextTrimming = TextTrimming.CharacterEllipsis };
            t.State = new TextBlock { FontSize = 11.5, Opacity = 0.8, TextTrimming = TextTrimming.CharacterEllipsis, Margin = new Thickness(0, 1, 0, 0) };
            var words = new StackPanel { VerticalAlignment = VerticalAlignment.Center };
            words.Children.Add(t.Label); words.Children.Add(t.State);
            var content = new DockPanel();
            DockPanel.SetDock(t.Icon, Dock.Left); content.Children.Add(t.Icon);
            content.Children.Add(words);
            t.Button = new Button { Content = content, MinHeight = 58, Padding = new Thickness(14, 0, 10, 0), Margin = new Thickness(0),
                HorizontalContentAlignment = HorizontalAlignment.Stretch, VerticalContentAlignment = VerticalAlignment.Center, BorderThickness = new Thickness(1) };
            look.Dress(t.Button, new CornerRadius(look.Corner));
            AutomationProperties.SetName(t.Button, name);
            t.Button.Click += delegate { if (!t.Busy) t.Click(); };
            Paint(t);
            return t;
        }
        void AttachMore(Toggle tile, Action open)
        {
            tile.More = new Button { Content = "", FontFamily = ControlLook.Icons, FontSize = 11, MinHeight = 58, Padding = new Thickness(0), Margin = new Thickness(0),
                BorderThickness = new Thickness(1), HorizontalContentAlignment = HorizontalAlignment.Center, ToolTip = "Show " + tile.Name + " options" };
            AutomationProperties.SetName(tile.More, tile.Name + " options");
            tile.More.Click += delegate { returnFocus = tile.More; open(); };
            Paint(tile);
        }
        FrameworkElement Cell(Toggle t)
        {
            if (t.More == null) { t.Button.Margin = new Thickness(4); return t.Button; }
            double r = look.Corner;
            var split = new Grid { Margin = new Thickness(4) };
            split.ColumnDefinitions.Add(new ColumnDefinition());
            split.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(34) });
            look.Dress(t.Button, new CornerRadius(r, 0, 0, r));
            look.Dress(t.More, new CornerRadius(0, r, r, 0));
            t.Button.Margin = new Thickness(0, 0, 1, 0);
            Grid.SetColumn(t.More, 1);
            split.Children.Add(t.Button); split.Children.Add(t.More);
            return split;
        }

        // An "on" tile is filled with the accent as in Windows; its text takes whichever palette colour
        // reads best on that fill. The fill eases between states while the panel is open.
        void Paint(Toggle t)
        {
            bool on = t.On && !t.Action;
            Brush fill = on ? panel.Accent : look.Fill, line = on ? panel.Accent : look.Line, ink = on ? look.OnInk : panel.Ink;
            bool ease = t.Painted >= 0 && t.Painted != (on ? 1 : 0) && look.Motion && panel.IsVisible;
            foreach (var b in new[] { t.Button, t.More }) {
                if (b == null) continue;
                var from = b.Background as SolidColorBrush; var to = fill as SolidColorBrush;
                if (ease && from != null && to != null) {
                    var tint = new SolidColorBrush(from.Color);
                    var fade = new ColorAnimation(to.Color, TimeSpan.FromMilliseconds(160));
                    var target = fill;
                    fade.Completed += delegate { if (b.Background == tint) b.Background = target; };
                    b.Background = tint;
                    tint.BeginAnimation(SolidColorBrush.ColorProperty, fade);
                } else if (t.Painted != (on ? 1 : 0) || b.Background == null || b.Background.IsFrozen) b.Background = fill;  // a fade in flight finishes itself
                b.BorderBrush = line; b.Foreground = ink;
            }
            t.Painted = on ? 1 : 0;
            string state = t.Busy ? "…" : t.Status ?? (t.Action ? "" : t.On ? "On" : "Off");
            t.State.Text = state;
            t.State.Visibility = state.Length == 0 ? Visibility.Collapsed : Visibility.Visible;
            if (!t.Action) AutomationProperties.SetItemStatus(t.Button, t.On ? "On" : "Off");
            AutomationProperties.SetHelpText(t.Button, state);
            t.Button.ToolTip = state.Length == 0 ? t.Name : t.Name + ": " + state;
        }

        internal static string WifiState(bool on, string network) { return !on ? "Off" : network ?? "Not connected"; }
        internal static string BluetoothState(bool on, IList<string> connected)
        {
            if (!on) return "Off";
            if (connected == null || connected.Count == 0) return "Not connected";
            return connected.Count == 1 ? connected[0] : connected.Count + " devices";
        }
        internal static string DisplayState(int count) { return count <= 0 ? "Settings" : count == 1 ? "1 display" : count + " displays"; }

        // ---------------- Sliders ----------------
        Slider MakeSlider(int value, string name)
        {
            var slider = new Slider { Minimum = 0, Maximum = 100, Value = value, SmallChange = 1, LargeChange = 5, IsMoveToPointEnabled = true,
                Foreground = panel.Accent, BorderBrush = panel.Surface, FocusVisualStyle = null,
                Background = IndicatorPanel.Rail(panel.Muted),
                Template = IndicatorPanel.MeterTemplate(panel.Number("meterThickness", 4, 2, 16)), VerticalAlignment = VerticalAlignment.Center };
            AutomationProperties.SetName(slider, name);
            return slider;
        }
        // The mouse wheel works anywhere on the row: 2 per notch, 5 with Shift. The panel itself does not scroll.
        internal static int WheelStep(double value, int delta, bool shift)
        {
            return (int)Math.Max(0, Math.Min(100, Math.Round(value) + Math.Sign(delta) * (shift ? 5 : 2)));
        }
        static void Wheel(FrameworkElement area, Slider slider)
        {
            area.PreviewMouseWheel += (sender, e) => {
                if (!slider.IsEnabled) return;
                e.Handled = true;
                slider.Value = WheelStep(slider.Value, e.Delta, (System.Windows.Input.Keyboard.Modifiers & System.Windows.Input.ModifierKeys.Shift) != 0);
            };
        }

        // A slider row like Windows': caption and value above; the icon (or mute button), the slider
        // and any extra buttons on one line; a line below it when something goes wrong.
        Level LevelRow(System.Windows.Controls.Panel into, string glyph, string caption, int value, Action<int> changed, Action iconClick, string iconName)
        {
            var level = new Level { View = new StackPanel { Margin = new Thickness(0, 4, 0, 4), Background = Brushes.Transparent } };
            var head = new DockPanel { Margin = new Thickness(4, 0, 4, -4) };
            level.Value = new TextBlock { Text = value.ToString(CultureInfo.CurrentCulture), FontSize = 11.5, Foreground = panel.Muted };
            DockPanel.SetDock(level.Value, Dock.Right); head.Children.Add(level.Value);
            level.Caption = new TextBlock { Text = caption ?? "", FontSize = 11.5, Foreground = panel.Muted, TextTrimming = TextTrimming.CharacterEllipsis };
            head.Children.Add(level.Caption);
            level.View.Children.Add(head);
            level.Line = new DockPanel();
            if (iconClick != null) {
                var button = look.IconButton(glyph, iconName, iconClick, 34, 16);
                level.Icon = button;
            } else {
                var icon = ControlLook.Glyph(glyph, 16, panel.Ink);
                icon.Width = 34; icon.TextAlignment = TextAlignment.Center; icon.ToolTip = iconName;
                level.Icon = icon;
            }
            level.Icon.Margin = new Thickness(0, 0, 6, 0);
            DockPanel.SetDock(level.Icon, Dock.Left); level.Line.Children.Add(level.Icon);
            level.Slider = MakeSlider(value, caption ?? iconName);
            level.Line.Children.Add(level.Slider);
            level.View.Children.Add(level.Line);
            level.Problem = new TextBlock { TextWrapping = TextWrapping.Wrap, FontSize = 11.5, Foreground = panel.Accent, Margin = new Thickness(40, -2, 4, 2),
                Visibility = Visibility.Collapsed };
            level.View.Children.Add(level.Problem);
            level.Slider.ValueChanged += delegate {
                int v = IndicatorPanel.Percent(level.Slider.Value);
                level.Value.Text = v.ToString(CultureInfo.CurrentCulture);
                if (!changing) changed(v);
            };
            Wheel(level.View, level.Slider);
            into.Children.Add(level.View);
            return level;
        }
        // Buttons at the end of a slider line; the first added sits furthest right.
        void AddLineButton(Level level, Button button)
        {
            button.Margin = new Thickness(2, 0, 0, 0);
            DockPanel.SetDock(button, Dock.Right);
            level.Line.Children.Insert(level.Line.Children.Count - 1, button);
        }
        static void SetProblem(Level level, string message)
        {
            level.Problem.Text = message ?? "";
            level.Problem.Visibility = String.IsNullOrEmpty(message) ? Visibility.Collapsed : Visibility.Visible;
        }

        void BuildVolume()
        {
            try {
                speakers = new IndicatorAudio(rebind => {
                    if (!closed && !panel.Dispatcher.HasShutdownStarted) panel.Dispatcher.BeginInvoke((Action)delegate {
                        if (closed) return;
                        if (rebind) { try { speakers.Connect(); } catch (Exception) { } RefreshOutput(); }
                        ReadVolume();
                    });
                });
                speakers.Connect();
            } catch (Exception) { if (speakers != null) speakers.Dispose(); speakers = null; }
            volumeLevel = LevelRow(sliders, "", "Volume", 0, v => {
                try { if (speakers != null) speakers.Set(v); SetProblem(volumeLevel, null); }
                catch (Exception e) { SetProblem(volumeLevel, "Windows did not change the volume. " + e.GetBaseException().Message); }
            }, ToggleMute, "Mute");
            volume = volumeLevel.Slider;
            volumeIcon = (Button)volumeLevel.Icon;
            var outputs = look.IconButton("", "Sound output", delegate { returnFocus = null; ShowOutputs(); }, 30, 11);
            AddLineButton(volumeLevel, outputs);
            var mixerButton = look.IconButton("", "Volume mixer", delegate { returnFocus = null; ShowMixer(); }, 30, 14);
            AddLineButton(volumeLevel, mixerButton);
            ReadVolume();
        }
        void ToggleMute()
        {
            try { if (speakers != null) { speakers.SetMute(!speakersMuted); ReadVolume(); } else Open("ms-settings:sound"); }
            catch (Exception e) { SetProblem(volumeLevel, "Windows did not change mute. " + e.GetBaseException().Message); }
        }
        internal static string VolumeGlyph(int value, bool muted)
        {
            return muted ? "" : value == 0 ? "" : value < 34 ? "" : value < 67 ? "" : "";
        }
        void ReadVolume()
        {
            if (volume == null) return;
            if (speakers == null) { volume.IsEnabled = false; return; }
            try {
                int v = speakers.Read(out speakersMuted);
                if (!volume.IsMouseCaptureWithin) { changing = true; volume.Value = v; changing = false; }
                volume.IsEnabled = true;
                volume.Opacity = speakersMuted ? 0.55 : 1;
                volumeIcon.Content = VolumeGlyph(v, speakersMuted);
                volumeIcon.ToolTip = speakersMuted ? "Unmute" : "Mute";
                AutomationProperties.SetName(volumeIcon, (string)volumeIcon.ToolTip);
            } catch (Exception) { changing = false; volume.IsEnabled = false; }
        }
        // The default output's name captions the volume slider and the Sound output tile.
        void RefreshOutput()
        {
            outputName = AudioOutputs.DefaultName();
            string device, detail;
            AudioOutputs.SplitName(outputName, out device, out detail);
            if (volumeLevel != null) {
                volumeLevel.Caption.Text = outputName == null ? "Volume" : detail == null ? device : device + " · " + detail;
                volumeLevel.Caption.ToolTip = outputName;
            }
            // The tile names the device ("Speakers") with its adapter ("Realtek Audio") as the state line.
            sound.Label.Text = outputName == null ? sound.Name : device;
            sound.Status = outputName == null ? "Choose an output" : detail ?? "Sound output";
            Paint(sound);
            sound.Button.ToolTip = outputName == null ? sound.Name : sound.Name + ": " + outputName;
            AutomationProperties.SetHelpText(sound.Button, outputName ?? "Choose an output");
        }

        // One slider for each display that offers brightness control, read off the UI thread,
        // captioned with the monitor's own name.
        async void ReadBrightness()
        {
            int request = ++brightnessRead;
            MonitorBrightness found;
            try { found = await Task.Run((Func<MonitorBrightness>)MonitorBrightness.Read); }
            catch (Exception) { return; }
            if (closed || request != brightnessRead) { found.Dispose(); return; }
            var previous = monitors;
            monitors = found;
            // Each display has its own write queue: always the latest value, one DDC/CI command at a time,
            // read back and retried with the raw luminance code; a monitor that refuses says so under its slider.
            found.Problem = (target, message) => {
                if (!closed && !panel.Dispatcher.HasShutdownStarted)
                    panel.Dispatcher.BeginInvoke((Action)delegate {
                        if (closed) return;
                        var level = brightnessLevels.FirstOrDefault(l => l.Display == target);
                        if (level != null) SetProblem(level, message); else panel.Note(message);
                    });
            };
            bool same = brightnessLevels.Count == found.Displays.Count &&
                brightnessLevels.Zip(found.Displays, (l, d) => l.Display.Name == d.Name && l.Display.Device == d.Device).All(x => x);
            if (same) {
                // The same displays: keep the rows (no height change), refresh their values.
                for (int i = 0; i < found.Displays.Count; i++) {
                    var level = brightnessLevels[i];
                    level.Display = found.Displays[i];
                    if (!level.Slider.IsMouseCaptureWithin) { changing = true; level.Slider.Value = level.Display.Percent; changing = false; }
                }
            } else {
                brightness.Children.Clear();
                brightnessLevels.Clear();
                var captions = Captions(found.Displays);
                for (int i = 0; i < found.Displays.Count; i++) {
                    var d = found.Displays[i];
                    Level level = null;
                    level = LevelRow(brightness, "", captions[i], d.Percent, v => {
                        SetProblem(level, null);
                        if (monitors != null) monitors.Request(level.Display, v);
                    }, null, d.Name);
                    level.Display = d;
                    level.Caption.ToolTip = d.Name;
                    brightnessLevels.Add(level);
                }
            }
            if (previous != null) previous.Dispose();
            display.Status = DisplayState(found.Displays.Count);
            Paint(display);
        }
        internal static string MonitorName(MonitorBrightness.Display d)
        {
            return !String.IsNullOrEmpty(d.Model) ? d.Model : d.Name;
        }
        // Each slider's caption: the monitor's name, with its resolution or a number when two match.
        internal static List<string> Captions(IList<MonitorBrightness.Display> displays)
        {
            var models = displays.Select(MonitorName).ToList();
            var names = models.Select((m, i) => models.Count(n => n == m) > 1 ? displays[i].Name ?? m : m).ToList();
            var twins = new HashSet<string>(names.Where(m => names.Count(n => n == m) > 1));
            var counts = new Dictionary<string, int>();
            for (int i = 0; i < names.Count; i++) {
                if (!twins.Contains(names[i])) continue;
                int seen; counts.TryGetValue(names[i], out seen); counts[names[i]] = ++seen;
                names[i] = names[i] + " (" + seen + ")";
            }
            return names;
        }

        // ---------------- Radios, microphone, Bluetooth state ----------------
        async void LoadRadios()
        {
            try {
                var access = await NotificationPanel.Complete(Radio.RequestAccessAsync());
                if (closed) return;
                if (access != RadioAccessStatus.Allowed) { RadiosUnavailable(); return; }
                foreach (var radio in await NotificationPanel.Complete(Radio.GetRadiosAsync())) {
                    if (radio.Kind == RadioKind.WiFi && wifiRadio == null) wifiRadio = radio;
                    if (radio.Kind == RadioKind.Bluetooth && bluetoothRadio == null) bluetoothRadio = radio;
                }
                foreach (var radio in new[] { wifiRadio, bluetoothRadio })
                    if (radio != null) radio.StateChanged += delegate { if (!closed) panel.Dispatcher.BeginInvoke((Action)RefreshQuiet); };
                RefreshQuiet();
            } catch (Exception) {
                if (closed) return;
                RadiosUnavailable();
                RefreshQuiet();
            }
        }
        void RadiosUnavailable()
        {
            wifi.Click = () => Open("ms-settings:network-wifi");
            bluetooth.Click = () => Open("ms-settings:bluetooth");
            airplane.Click = () => Open("ms-settings:network-airplanemode");
        }

        async void SetRadio(Radio radio, Toggle tile)
        {
            if (radio == null) { Open(tile == wifi ? "ms-settings:network-wifi" : "ms-settings:bluetooth"); return; }
            tile.Busy = true; Paint(tile);
            try {
                var result = await NotificationPanel.Complete(radio.SetStateAsync(radio.State == RadioState.On ? RadioState.Off : RadioState.On));
                if (result != RadioAccessStatus.Allowed) panel.Note("Windows did not allow changing " + tile.Name + ".");
            } catch (Exception e) { panel.Note("Could not change " + tile.Name + ". " + e.GetBaseException().Message); }
            finally { tile.Busy = false; RefreshQuiet(); }
        }

        // Airplane mode: every radio off; turning it off brings Wi-Fi and Bluetooth back.
        async void ToggleAirplane()
        {
            var radios = new[] { wifiRadio, bluetoothRadio }.Where(r => r != null).ToList();
            if (radios.Count == 0) { Open("ms-settings:network-airplanemode"); return; }
            airplane.Busy = true; Paint(airplane);
            try {
                var next = airplane.On ? RadioState.On : RadioState.Off;
                foreach (var radio in radios) await NotificationPanel.Complete(radio.SetStateAsync(next));
            } catch (Exception e) { panel.Note("Could not change airplane mode. " + e.GetBaseException().Message); }
            finally { airplane.Busy = false; RefreshQuiet(); }
        }

        void ConnectMicrophone()
        {
            try {
                mic = new IndicatorAudio(rebind => {
                    if (!closed && !panel.Dispatcher.HasShutdownStarted) panel.Dispatcher.BeginInvoke((Action)delegate {
                        try { if (rebind) mic.Connect(); } catch (Exception) { }
                        RefreshQuiet();
                    });
                }, 1, 2);
                mic.Connect();
            } catch (Exception) { if (mic != null) mic.Dispose(); mic = null; }
        }

        void ToggleMicrophone()
        {
            if (mic == null) { Open("ms-settings:sound"); return; }
            try { mic.SetMute(!micMuted); } catch (Exception e) { panel.Note("Could not change the microphone. " + e.GetBaseException().Message); }
            RefreshQuiet();
        }

        static string NetworkName()
        {
            try {
                var profile = NetworkInformation.GetInternetConnectionProfile();
                if (profile != null && profile.IsWlanConnectionProfile) return profile.ProfileName;
            } catch (Exception) { }
            return null;
        }

        // The names of connected Bluetooth devices, for the tile's state line.
        async void RefreshBluetoothState()
        {
            if (bluetoothQuery || closed) return;
            if (bluetoothRadio == null || bluetoothRadio.State != RadioState.On) { bluetoothConnected = new List<string>(); return; }
            bluetoothQuery = true;
            var names = new List<string>();
            try {
                foreach (var selector in new[] { BluetoothDevice.GetDeviceSelectorFromConnectionStatus(BluetoothConnectionStatus.Connected),
                                                 BluetoothLEDevice.GetDeviceSelectorFromConnectionStatus(BluetoothConnectionStatus.Connected) })
                    foreach (var info in await NotificationPanel.Complete(DeviceInformation.FindAllAsync(selector)))
                        if (!String.IsNullOrWhiteSpace(info.Name) && !names.Contains(info.Name, StringComparer.CurrentCultureIgnoreCase)) names.Add(info.Name);
            } catch (Exception) { }
            finally { bluetoothQuery = false; }
            if (closed) return;
            bluetoothConnected = names;
            if (bluetoothRadio != null) { bluetooth.Status = BluetoothState(bluetoothRadio.State == RadioState.On, names); Paint(bluetooth); }
        }

        void RefreshQuiet()
        {
            if (closed) return;
            try {
                if (wifiRadio != null) {
                    wifi.On = wifiRadio.State == RadioState.On;
                    wifi.Status = WifiState(wifi.On, wifi.On ? NetworkName() : null);
                } else wifi.Status = NetworkName();
                if (bluetoothRadio != null) {
                    bluetooth.On = bluetoothRadio.State == RadioState.On;
                    bluetooth.Status = BluetoothState(bluetooth.On, bluetoothConnected);
                }
                var radios = new[] { wifiRadio, bluetoothRadio }.Where(r => r != null).ToList();
                airplane.On = radios.Count > 0 && radios.All(r => r.State != RadioState.On);
                if (mic != null) {
                    int level = mic.Read(out micMuted);
                    microphone.On = !micMuted;
                    microphone.Icon.Text = micMuted ? "" : "";
                    microphone.Status = micMuted ? "Muted" : "On · " + level + "%";
                } else { microphone.On = false; microphone.Status = "Not available"; }
            } catch (Exception) { }
            foreach (var t in tiles) Paint(t);
            RefreshBluetoothState();
            ReadVolume();
            var reading = BatteryReading.Read();
            power.Visibility = reading.Present ? Visibility.Visible : Visibility.Collapsed;
            battery.Text = BatteryText(reading);
            batteryIcon.Text = BatteryGlyph(reading.Percent / 100f, reading.State == ChargeState.Charging);
            AutomationProperties.SetName(power, "Battery " + battery.Text.Replace(" · ", ", "));
        }

        // Windows reports "plugged in" and "charging" separately: a laptop holding its charge at a limit
        // (conservation mode) or a full battery is on mains power but not charging.
        internal enum ChargeState { OnBattery, Charging, PluggedIn, Full }
        internal sealed class BatteryReading
        {
            internal bool Present;
            internal int Percent;
            internal ChargeState State;
            internal int SecondsLeft = -1;
            internal static BatteryReading Read()
            {
                var status = Forms.SystemInformation.PowerStatus;
                bool present = !status.BatteryChargeStatus.HasFlag(Forms.BatteryChargeStatus.NoSystemBattery) &&
                               status.BatteryChargeStatus != Forms.BatteryChargeStatus.Unknown && status.BatteryLifePercent <= 1;
                int? rate = null;
                try {
                    // The battery driver's own charge rate (IOCTL_BATTERY_QUERY_STATUS), summed over batteries.
                    var report = Windows.Devices.Power.Battery.AggregateBattery.GetReport();
                    if (report != null) rate = report.ChargeRateInMilliwatts;
                } catch (Exception) { }
                int percent = present ? (int)Math.Round(status.BatteryLifePercent * 100) : 0;
                return new BatteryReading {
                    Present = present, Percent = percent,
                    State = Classify(status.PowerLineStatus == Forms.PowerLineStatus.Online, status.BatteryChargeStatus.HasFlag(Forms.BatteryChargeStatus.Charging), rate, percent),
                    SecondsLeft = status.BatteryLifeRemaining
                };
            }
        }
        // The driver's rate is the most reliable signal; without one, Windows' charging flag decides.
        internal static ChargeState Classify(bool online, bool chargingFlag, int? rateMilliwatts, int percent)
        {
            bool charging = rateMilliwatts.HasValue ? rateMilliwatts.Value > 50 : chargingFlag;
            if (charging) return ChargeState.Charging;
            if (!online && !(rateMilliwatts.HasValue && rateMilliwatts.Value > 0)) return ChargeState.OnBattery;
            return percent >= 100 ? ChargeState.Full : ChargeState.PluggedIn;
        }
        internal static string BatteryText(BatteryReading power)
        {
            if (!power.Present) return "Plugged in";
            string state;
            switch (power.State) {
                case ChargeState.Charging: state = "charging"; break;
                case ChargeState.Full: state = "fully charged"; break;
                case ChargeState.PluggedIn: state = "plugged in, not charging"; break;
                default:
                    if (power.SecondsLeft > 0) {
                        var left = TimeSpan.FromSeconds(power.SecondsLeft);
                        state = (left.TotalHours >= 1 ? (int)left.TotalHours + " h " : "") + left.Minutes + " min left";
                    } else state = "on battery";
                    break;
            }
            return power.Percent + "% · " + state;
        }
        // Windows' battery glyphs: ten steps, with a charging variant.
        internal static string BatteryGlyph(float life, bool charging)
        {
            int step = (int)Math.Max(0, Math.Min(10, Math.Round(life * 10)));
            return ((char)((charging ? 0xEBAB : 0xEBA0) + step)).ToString();
        }

        void Open(string uri)
        {
            try { using (Process.Start(new ProcessStartInfo(uri) { UseShellExecute = true })) { } panel.Close(); }
            catch (Exception e) { panel.Note(e.GetBaseException().Message); }
        }

        internal static void Test(PanelWindow panel)
        {
            var center = new ControlCenter(panel);
            var grid = center.mainPage.Children.OfType<UniformGrid>().FirstOrDefault();
            if (grid == null || grid.Children.Count != 6 || center.wifi.Label.Text.Length == 0 || center.volumeLevel == null || center.sliders.Children.Count < 2)
                throw new Exception("The control center must lay out its tiles and sliders.");
            center.wifi.On = true; center.Paint(center.wifi);
            if (center.wifi.Button.Background != panel.Accent || center.wifi.More.Background != panel.Accent)
                throw new Exception("An on tile and its chevron must use the accent.");
            center.wifi.On = false; center.Paint(center.wifi);
            if (center.wifi.Button.Background != center.look.Fill || center.wifi.State.Text.Length == 0)
                throw new Exception("An off tile goes back to the palette fill and keeps its state line.");
            center.sound.On = true; center.Paint(center.sound);
            if (center.sound.Button.Background == panel.Accent) throw new Exception("Action tiles have no on state.");
            center.airplane.Busy = true; center.Paint(center.airplane);
            if (center.airplane.State.Text != "…") throw new Exception("A busy tile says it is working.");
            center.airplane.Busy = false;
            if (center.volumeLevel.Line.Children.OfType<Button>().Count() != 3 || !(center.volumeLevel.Line.Children[center.volumeLevel.Line.Children.Count - 1] is Slider))
                throw new Exception("The volume row has mute, mixer and output buttons around its slider.");
            if (WifiState(false, "Home") != "Off" || WifiState(true, null) != "Not connected" || WifiState(true, "Home") != "Home" ||
                BluetoothState(true, new List<string>()) != "Not connected" || BluetoothState(true, new List<string> { "Buds" }) != "Buds" ||
                BluetoothState(true, new List<string> { "Buds", "Mouse" }) != "2 devices" || BluetoothState(false, new List<string> { "Buds" }) != "Off" ||
                DisplayState(2) != "2 displays" || DisplayState(0) != "Settings")
                throw new Exception("Tile state lines are worded wrongly.");
            if (BatteryGlyph(0.5f, false) != "" || BatteryGlyph(1f, true) != "" || BatteryGlyph(0f, false) != "" ||
                VolumeGlyph(50, true) != "" || VolumeGlyph(80, false) != "")
                throw new Exception("Battery and volume glyphs are mapped wrongly.");
            if (WheelStep(50, 120, false) != 52 || WheelStep(50, -120, true) != 45 || WheelStep(99, 120, true) != 100 || WheelStep(1, -120, false) != 0)
                throw new Exception("The wheel must move sliders by 2, or 5 with Shift, within 0-100.");
            if (MonitorName(new MonitorBrightness.Display { Name = "Acer XV272U · 2560×1440", Model = "Acer XV272U" }) != "Acer XV272U" ||
                MonitorName(new MonitorBrightness.Display { Name = "Monitor 1" }) != "Monitor 1")
                throw new Exception("Brightness sliders are captioned with the monitor's own name.");
            var twins = Captions(new[] {
                new MonitorBrightness.Display { Name = "Built-in display", Model = "Built-in display" },
                new MonitorBrightness.Display { Name = "Dell P2422H · 1920×1080", Model = "Dell P2422H" },
                new MonitorBrightness.Display { Name = "Dell P2422H · 1920×1080", Model = "Dell P2422H" },
                new MonitorBrightness.Display { Name = "Acer · 2560×1440", Model = "Acer" } });
            if (!twins.SequenceEqual(new[] { "Built-in display", "Dell P2422H · 1920×1080 (1)", "Dell P2422H · 1920×1080 (2)", "Acer" }))
                throw new Exception("Two monitors of the same model must get distinct captions.");
            using (var displays = MonitorBrightness.Read())
                if (displays.Displays.Any(d => d.Percent < 0 || d.Percent > 100 || String.IsNullOrEmpty(d.Name) || String.IsNullOrEmpty(d.Model)))
                    throw new Exception("Display brightness readings are out of range.");
            // Battery: on mains power but held at a charge limit is "plugged in, not charging", not "charging".
            if (Classify(true, false, 0, 96) != ChargeState.PluggedIn || Classify(true, true, 0, 96) != ChargeState.PluggedIn ||
                Classify(true, false, 15000, 60) != ChargeState.Charging || Classify(true, true, null, 60) != ChargeState.Charging ||
                Classify(true, false, null, 100) != ChargeState.Full || Classify(false, false, -9000, 70) != ChargeState.OnBattery ||
                Classify(true, false, null, 80) != ChargeState.PluggedIn)
                throw new Exception("Charging, plugged in and on battery must be told apart.");
            if (BatteryText(new BatteryReading { Present = true, Percent = 96, State = ChargeState.PluggedIn }) != "96% · plugged in, not charging" ||
                BatteryText(new BatteryReading { Present = true, Percent = 50, State = ChargeState.Charging }) != "50% · charging" ||
                BatteryText(new BatteryReading { Present = true, Percent = 40, State = ChargeState.OnBattery, SecondsLeft = 5400 }) != "40% · 1 h 30 min left" ||
                BatteryText(new BatteryReading { Present = true, Percent = 40, State = ChargeState.OnBattery }) != "40% · on battery")
                throw new Exception("The battery line is worded wrongly.");
            var live = BatteryReading.Read();
            if (live.Present && (live.Percent < 0 || live.Percent > 100)) throw new Exception("The battery reading is out of range.");
            // Sound output names: device with the adapter as a second line.
            string device, detail;
            AudioOutputs.SplitName("Speakers (Realtek(R) Audio)", out device, out detail);
            if (device != "Speakers" || detail != "Realtek Audio") throw new Exception("Output names must split into device and adapter.");
            AudioOutputs.SplitName("Headphones (2- WH-1000XM4 Stereo)", out device, out detail);
            if (device != "Headphones" || detail != "WH-1000XM4 Stereo") throw new Exception("Duplicate counters must be dropped from output names.");
            AudioOutputs.SplitName("Digital Output", out device, out detail);
            if (device != "Digital Output" || detail != null) throw new Exception("Plain output names stay whole.");
            AudioOutputs.SplitName("(Intel SST Audio)", out device, out detail);
            if (device != "Intel SST Audio" || detail != null) throw new Exception("A name that is only an adapter stays readable.");
            if (OutputLine("Speakers (Realtek(R) Audio)", true) != "Realtek Audio · current output" || OutputLine("Digital Output", false) != null)
                throw new Exception("Output picker rows are worded wrongly.");
            center.RefreshOutput();
            if (center.outputName != null && (center.sound.Label.Text.IndexOf('(') >= 0 || center.sound.Label.Text.Length == 0))
                throw new Exception("The Sound output tile shows the device's short name.");
            if (center.wifi.Button.MinHeight < 58 || !Double.IsNaN(center.wifi.Button.Height))
                throw new Exception("Tiles must grow with Windows text size.");
            PageHost.Test();
            ControlLook.Test(panel);
            AudioSessions.Test();
            BluetoothAudio.Test();
            TestPickers(center);
            center.closed = true;
            center.CloseMixer();
            if (center.mic != null) center.mic.Dispose();
            if (center.speakers != null) center.speakers.Dispose();
            if (center.monitors != null) center.monitors.Dispose();
        }
    }
}
