using System;
using System.Collections.Generic;
using System.Linq;
using System.Threading.Tasks;
using System.Windows;
using System.Windows.Automation;
using System.Windows.Controls;
using System.Windows.Input;
using System.Windows.Media;
using Windows.Devices.Bluetooth;
using Windows.Devices.Enumeration;
using Windows.Devices.WiFi;
using Windows.Foundation;
using Windows.Networking.Connectivity;
using Windows.Security.Credentials;

namespace DesktopStudio.Panels
{
    // The control center's pickers, as in Windows 11 quick settings: the chevron of the Wi-Fi and
    // Bluetooth tiles and the buttons on the volume row slide in a page listing networks, paired
    // devices, sound outputs or the apps in the volume mixer, with a back arrow. Pages slide and
    // the panel's height eases between them (PageHost). Testing only reads and lists; nothing
    // connects on its own.
    internal sealed partial class ControlCenter
    {
        sealed class Page { internal StackPanel View, Body; internal TextBlock Title; internal Button Back, Refresh; }
        sealed class PageEntry { internal string Name, Title; internal Action Fill; }
        PageHost pages;
        StackPanel mainPage, subBody;
        readonly Page[] subPages = new Page[2];
        readonly List<PageEntry> trail = new List<PageEntry>();
        TextBlock subTitle;
        Button subRefresh;
        Action refreshPage;
        UIElement returnFocus;
        string currentPage = "";

        void MakePages()
        {
            pages = new PageHost { CanAnimate = delegate { return panel.Animate && panel.IsVisible; } };
            pages.Show(mainPage, 0);
            for (int i = 0; i < subPages.Length; i++) {
                var page = new Page { View = new StackPanel { Visibility = Visibility.Collapsed } };
                var head = new DockPanel { Margin = new Thickness(0, 0, 0, 10) };
                page.Back = look.IconButton("", "Back", GoBack, 32, 14);
                page.Back.Margin = new Thickness(0, 0, 8, 0);
                DockPanel.SetDock(page.Back, Dock.Left); head.Children.Add(page.Back);
                page.Refresh = look.IconButton("", "Refresh", delegate { if (refreshPage != null) refreshPage(); }, 32, 14);
                DockPanel.SetDock(page.Refresh, Dock.Right); head.Children.Add(page.Refresh);
                page.Title = new TextBlock { FontSize = 15, FontWeight = FontWeights.SemiBold, Foreground = panel.Ink, VerticalAlignment = VerticalAlignment.Center,
                    TextTrimming = TextTrimming.CharacterEllipsis };
                head.Children.Add(page.Title);
                page.View.Children.Add(head);
                page.Body = new StackPanel();
                page.View.Children.Add(page.Body);
                subPages[i] = page;
                pages.Children.Add(page.View);
            }
            subBody = subPages[0].Body; subTitle = subPages[0].Title; subRefresh = subPages[0].Refresh;
            panel.Body.Children.Add(pages);
            panel.IsVisibleChanged += delegate { if (!panel.IsVisible && currentPage.Length > 0) ShowMain(); };
            // Alt+Left and the mouse's back button go back a page (Esc closes the panel as before).
            panel.PreviewKeyDown += (s, e) => {
                if (currentPage.Length == 0) return;
                if (e.Key == Key.BrowserBack || (e.SystemKey == Key.Left && (Keyboard.Modifiers & ModifierKeys.Alt) != 0)) { GoBack(); e.Handled = true; }
            };
            panel.PreviewMouseUp += (s, e) => { if (e.ChangedButton == MouseButton.XButton1 && currentPage.Length > 0) { GoBack(); e.Handled = true; } };
        }

        void ShowPage(string name, string title, Action fill)
        {
            var entry = new PageEntry { Name = name, Title = title, Fill = fill };
            if (currentPage.Length == 0) trail.Clear();
            trail.Add(entry);
            OpenPage(entry, 1);
        }
        void OpenPage(PageEntry entry, int direction)
        {
            if (currentPage == "mixer" && entry.Name != "mixer") CloseMixer();
            // Two page frames take turns, so one picker can slide over another.
            var next = pages.Current == subPages[0].View ? subPages[1] : subPages[0];
            subBody = next.Body; subTitle = next.Title; subRefresh = next.Refresh;
            currentPage = entry.Name;
            refreshPage = entry.Fill;
            subTitle.Text = entry.Title;
            subRefresh.IsEnabled = true;
            AutomationProperties.SetName(next.View, entry.Title);
            subBody.Children.Clear();
            entry.Fill();
            pages.Show(next.View, direction);
            if (panel.IsKeyboardFocusWithin) next.Back.Focus();
        }
        void GoBack()
        {
            if (trail.Count > 1) {
                trail.RemoveAt(trail.Count - 1);
                OpenPage(trail[trail.Count - 1], -1);
            } else ShowMain();
        }
        void ShowMain()
        {
            if (currentPage.Length == 0) return;
            CloseMixer();
            trail.Clear();
            currentPage = "";
            refreshPage = null;
            pages.Show(mainPage, -1);
            var focus = returnFocus; returnFocus = null;
            if (focus != null && panel.IsVisible && panel.IsKeyboardFocusWithin) focus.Focus();
        }

        // A list row: an icon, a title with a detail line, an optional trailing icon (a lock), a fill
        // when selected or expanded, and room below for actions and messages.
        sealed class PickerRow
        {
            internal Border Frame;
            internal StackPanel Extra;
            internal Button Head;
            internal TextBlock Message;
            internal bool Selected;
        }
        PickerRow Row(string glyph, string title, string detail, bool selected, Action click, string trailing = null)
        {
            var row = new PickerRow { Selected = selected };
            var line = new DockPanel();
            var ink = selected ? panel.Accent : panel.Ink;
            FrameworkElement icon;
            if (glyph.Length == 2) {
                // Two glyphs: a faded full shape behind the real one, as Windows draws Wi-Fi signal bars.
                var both = new Grid();
                var back = ControlLook.Glyph(glyph.Substring(0, 1), 16, ink); back.Opacity = 0.3;
                both.Children.Add(back); both.Children.Add(ControlLook.Glyph(glyph.Substring(1, 1), 16, ink));
                icon = both;
            } else icon = ControlLook.Glyph(glyph, 16, ink);
            icon.Width = 28; icon.HorizontalAlignment = HorizontalAlignment.Left;
            DockPanel.SetDock(icon, Dock.Left); line.Children.Add(icon);
            if (trailing != null) {
                var tail = ControlLook.Glyph(trailing, 12, panel.Muted);
                tail.Margin = new Thickness(8, 0, 2, 0);
                DockPanel.SetDock(tail, Dock.Right); line.Children.Add(tail);
            }
            var words = new StackPanel { VerticalAlignment = VerticalAlignment.Center };
            words.Children.Add(new TextBlock { Text = title, FontSize = 13.5, Foreground = panel.Ink, TextTrimming = TextTrimming.CharacterEllipsis,
                FontWeight = selected ? FontWeights.SemiBold : FontWeights.Normal });
            if (!String.IsNullOrEmpty(detail))
                words.Children.Add(new TextBlock { Text = detail, FontSize = 11.5, Foreground = panel.Muted, TextTrimming = TextTrimming.CharacterEllipsis });
            line.Children.Add(words);
            row.Head = new Button { Content = line, HorizontalContentAlignment = HorizontalAlignment.Stretch, Padding = new Thickness(10, 8, 10, 8),
                Margin = new Thickness(0), Background = Brushes.Transparent, BorderThickness = new Thickness(0), Foreground = panel.Ink };
            look.Dress(row.Head, new CornerRadius(look.Corner));
            AutomationProperties.SetName(row.Head, title + (String.IsNullOrEmpty(detail) ? "" : ", " + detail));
            if (click != null) row.Head.Click += delegate { click(); };
            row.Message = new TextBlock { TextWrapping = TextWrapping.Wrap, FontSize = 12, Margin = new Thickness(0, 2, 0, 6), Visibility = Visibility.Collapsed };
            row.Extra = new StackPanel { Margin = new Thickness(38, 0, 10, 10), Visibility = Visibility.Collapsed };
            var stack = new StackPanel();
            stack.Children.Add(row.Head); stack.Children.Add(row.Extra);
            row.Frame = new Border { Child = stack, CornerRadius = new CornerRadius(look.Corner), Margin = new Thickness(0, 0, 0, 4),
                Background = selected ? look.Fill : Brushes.Transparent };
            subBody.Children.Add(row.Frame);
            return row;
        }
        void Expand(PickerRow row, bool open)
        {
            row.Extra.Visibility = open ? Visibility.Visible : Visibility.Collapsed;
            row.Frame.Background = open || row.Selected ? look.Fill : Brushes.Transparent;
            AutomationProperties.SetItemStatus(row.Head, open ? "Expanded" : "Collapsed");
        }
        // A message inside a row: progress in the muted ink, problems in the accent.
        void Say(PickerRow row, string text, bool problem)
        {
            if (row.Message.Parent == null) row.Extra.Children.Add(row.Message);
            row.Message.Text = text ?? "";
            row.Message.Foreground = problem ? panel.Accent : panel.Muted;
            row.Message.Visibility = String.IsNullOrEmpty(text) ? Visibility.Collapsed : Visibility.Visible;
            if (!String.IsNullOrEmpty(text)) Expand(row, true);
        }
        void PageNote(string text, string linkLabel, string uri)
        {
            subBody.Children.Add(new TextBlock { Text = text, TextWrapping = TextWrapping.Wrap, Foreground = panel.Muted, FontSize = 12.5, Margin = new Thickness(4, 2, 4, 10) });
            if (linkLabel != null) {
                var link = look.TextButton(linkLabel, delegate { Open(uri); });
                link.HorizontalAlignment = HorizontalAlignment.Left; link.Margin = new Thickness(4, 0, 0, 10);
                subBody.Children.Add(link);
            }
        }
        void PageFooter(string label, string uri)
        {
            var link = new Button { Content = label, Foreground = panel.Accent, Background = Brushes.Transparent, BorderThickness = new Thickness(0),
                Padding = new Thickness(8, 6, 8, 6), Margin = new Thickness(0, 6, 0, 0), HorizontalAlignment = HorizontalAlignment.Left, FontSize = 13 };
            look.Dress(link, new CornerRadius(Math.Min(look.Corner, 8)));
            link.Click += delegate { Open(uri); };
            subBody.Children.Add(new Border { BorderBrush = look.Line, BorderThickness = new Thickness(0, 1, 0, 0), Margin = new Thickness(0, 6, 0, 0), Child = link });
        }

        static Task CompleteAction(IAsyncAction action)
        {
            var done = new TaskCompletionSource<bool>();
            action.Completed = (a, s) => {
                try { a.GetResults(); done.TrySetResult(true); }
                catch (Exception ex) { done.TrySetException(ex); }
            };
            return done.Task;
        }

        // ---------------- Wi-Fi ----------------
        internal sealed class NetworkItem
        {
            internal string Ssid, Profile, Authentication;
            internal int Bars;
            internal bool Secured, Saved, Connected;
            internal WiFiAvailableNetwork Native;
        }
        WiFiAdapter wifiAdapter;
        string expandedNetwork;
        int wifiRequest;
        readonly List<PickerRow> wifiRows = new List<PickerRow>();

        void ShowWifi() { ShowPage("wifi", "Wi-Fi", delegate { LoadWifi(true); }); }

        internal static string ProfileAuthentication(NetworkAuthenticationType kind)
        {
            if (kind == NetworkAuthenticationType.Open80211 || kind == NetworkAuthenticationType.None) return "open";
            if (kind == NetworkAuthenticationType.RsnaPsk) return "WPA2PSK";
            if (kind == NetworkAuthenticationType.WpaPsk) return "WPAPSK";
            if (kind == NetworkAuthenticationType.Wpa3Sae) return "WPA3SAE";
            return null;
        }
        // Connected first, then saved networks, then by signal and name; nameless entries drop out.
        internal static List<NetworkItem> Order(IEnumerable<NetworkItem> networks)
        {
            return networks.Where(n => !String.IsNullOrEmpty(n.Ssid))
                .GroupBy(n => n.Ssid, StringComparer.Ordinal).Select(g => g.OrderByDescending(n => n.Connected).ThenByDescending(n => n.Bars).First())
                .OrderByDescending(n => n.Connected).ThenByDescending(n => n.Saved).ThenByDescending(n => n.Bars)
                .ThenBy(n => n.Ssid, StringComparer.CurrentCultureIgnoreCase).ToList();
        }
        internal static NetworkItem FromWlan(WlanNetworks.Network n)
        {
            return new NetworkItem { Ssid = n.Ssid, Profile = n.Profile, Authentication = n.Authentication, Bars = n.Bars, Secured = n.Secured,
                Saved = n.Saved, Connected = n.Connected };
        }

        async void LoadWifi(bool scan)
        {
            int request = ++wifiRequest;
            Func<bool> stale = () => closed || currentPage != "wifi" || request != wifiRequest;
            if (subBody.Children.Count == 0) PageNote("Searching for networks…", null, null);
            subRefresh.IsEnabled = false;
            List<NetworkItem> items = null;
            bool denied = false, scanned = false;
            string problem = null;
            try {
                var access = await NotificationPanel.Complete(WiFiAdapter.RequestAccessAsync());
                if (stale()) return;
                if (access == WiFiAccessStatus.Allowed) {
                    if (wifiAdapter == null) {
                        var adapters = await NotificationPanel.Complete(WiFiAdapter.FindAllAdaptersAsync());
                        wifiAdapter = adapters.FirstOrDefault();
                    }
                    if (wifiAdapter != null) {
                        if (scan) { try { await CompleteAction(wifiAdapter.ScanAsync()); scanned = true; } catch (Exception) { } }
                        if (stale()) return;
                        string connected = null;
                        try {
                            var profile = await NotificationPanel.Complete(wifiAdapter.NetworkAdapter.GetConnectedProfileAsync());
                            if (profile != null && profile.IsWlanConnectionProfile) connected = profile.WlanConnectionProfileDetails.GetConnectedSsid();
                        } catch (Exception) { }
                        var saved = new HashSet<string>(NetworkInformation.GetConnectionProfiles().Where(p => p.IsWlanConnectionProfile).Select(p => p.ProfileName),
                            StringComparer.Ordinal);
                        items = wifiAdapter.NetworkReport.AvailableNetworks.Select(n => new NetworkItem {
                            Ssid = n.Ssid, Bars = n.SignalBars, Native = n, Connected = n.Ssid == connected && connected != null,
                            Saved = n.Ssid != null && saved.Contains(n.Ssid), Profile = n.Ssid != null && saved.Contains(n.Ssid) ? n.Ssid : null,
                            Authentication = ProfileAuthentication(n.SecuritySettings.NetworkAuthenticationType),
                            Secured = ProfileAuthentication(n.SecuritySettings.NetworkAuthenticationType) != "open" }).ToList();
                    } else problem = "No Wi-Fi adapter was found.";
                } else denied = true;
            } catch (Exception e) { problem = "Windows could not list Wi-Fi networks. " + e.GetBaseException().Message; }
            if (stale()) return;
            bool hidden = items != null && items.Count > 0 && items.All(n => String.IsNullOrEmpty(n.Ssid));
            if (items == null || items.Count == 0 || hidden) {
                // The WLAN service's own list, when the Wi-Fi API is denied or shows nothing.
                WlanNetworks.Result fallback = null;
                bool rescan = scan && !scanned;
                try { fallback = await Task.Run(() => WlanNetworks.List(rescan)); }
                catch (Exception e) { if (problem == null) problem = e.GetBaseException().Message; }
                if (stale()) return;
                if (fallback != null && fallback.Networks.Count > 0) {
                    items = fallback.Networks.Select(FromWlan).ToList();
                    denied = hidden = false; problem = null;
                } else if (fallback != null) {
                    if (fallback.Denied) denied = true;
                    else if (problem == null && items == null && !denied) problem = fallback.Problem;
                }
            }
            subRefresh.IsEnabled = true;
            subBody.Children.Clear();
            wifiRows.Clear();
            if (denied || hidden)
                PageNote("Windows shares nearby network names with desktop apps only when location access is allowed.", "Location settings", "ms-settings:privacy-location");
            else if (problem != null) PageNote(problem, null, null);
            var named = items == null ? new List<NetworkItem>() : Order(items);
            foreach (var network in named) WifiRow(network);
            if (named.Count == 0 && !denied && !hidden && problem == null) PageNote("No networks found.", null, null);
            PageFooter("More Wi-Fi settings", "ms-settings:network-wifi");
        }

        internal static string SignalGlyph(int bars) { return bars >= 4 ? "" : bars == 3 ? "" : bars == 2 ? "" : ""; }

        void WifiRow(NetworkItem network)
        {
            bool connected = network.Connected, secured = network.Secured;
            string detail = connected ? "Connected" + (secured ? ", secured" : "") : (secured ? "Secured" : "Open") + (network.Saved ? " · saved" : "");
            PickerRow row = null;
            row = Row(network.Bars >= 4 ? SignalGlyph(4) : SignalGlyph(4) + SignalGlyph(network.Bars), network.Ssid, detail, connected, delegate {
                bool open = row.Extra.Visibility != Visibility.Visible;
                foreach (var other in wifiRows) Expand(other, false);
                expandedNetwork = open ? network.Ssid : null;
                Expand(row, open);
            }, secured ? "" : null);
            wifiRows.Add(row);
            var buttons = new StackPanel { Orientation = Orientation.Horizontal, HorizontalAlignment = HorizontalAlignment.Right };
            if (connected) {
                Button disconnect = null;
                disconnect = look.TextButton("Disconnect", async delegate {
                    disconnect.IsEnabled = false;
                    Say(row, "Disconnecting…", false);
                    string message = null;
                    bool ok = false;
                    if (network.Native != null && wifiAdapter != null) {
                        try { wifiAdapter.Disconnect(); ok = true; } catch (Exception) { }
                    }
                    if (!ok) ok = await Task.Run(() => WlanProfiles.Disconnect(out message));
                    if (currentPage != "wifi") return;
                    if (!ok) { disconnect.IsEnabled = true; Say(row, message ?? "Windows couldn't disconnect.", true); return; }
                    await Task.Delay(600);
                    LoadWifi(false);
                });
                buttons.Children.Add(disconnect);
            } else if (secured && !network.Saved && network.Authentication == null) {
                Say(row, "This network needs sign-in details. Connect to it in Wi-Fi settings.", false);
                Expand(row, false);
                buttons.Children.Add(look.TextButton("Wi-Fi settings", delegate { Open("ms-settings:network-wifi"); }));
            } else {
                var auto = new CheckBox { Content = "Connect automatically", IsChecked = true, Foreground = panel.Ink, Margin = new Thickness(0, 2, 0, 8) };
                row.Extra.Children.Add(auto);
                PasswordField key = null;
                if (secured && !network.Saved) {
                    key = new PasswordField(panel);
                    row.Extra.Children.Add(key.View);
                }
                Action go = null;
                Button connect = look.TextButton("Connect", delegate { if (go != null) go(); }, true);
                go = async delegate {
                    if (!connect.IsEnabled) return;
                    string secret = key == null ? null : key.Password;
                    if (key != null) {
                        string invalid = WlanProfiles.KeyProblem(secret);
                        if (invalid != null) { Say(row, invalid, true); return; }
                    }
                    connect.IsEnabled = false;
                    Say(row, "Connecting…", false);
                    bool automatic = auto.IsChecked == true, done = false, viaService = network.Native == null || wifiAdapter == null;
                    string failure = null;
                    if (!viaService) {
                        try {
                            var kind = automatic ? WiFiReconnectionKind.Automatic : WiFiReconnectionKind.Manual;
                            WiFiConnectionResult result;
                            if (key != null) result = await NotificationPanel.Complete(wifiAdapter.ConnectAsync(network.Native, kind, new PasswordCredential { Password = secret }));
                            else result = await NotificationPanel.Complete(wifiAdapter.ConnectAsync(network.Native, kind));
                            done = result.ConnectionStatus == WiFiConnectionStatus.Success;
                            if (!done) failure = ConnectionProblem(result.ConnectionStatus);
                        } catch (Exception) { viaService = true; }
                    }
                    if (viaService) {
                        // Without the Wi-Fi API, connect through the WLAN service with a saved or new personal profile.
                        string message = null;
                        string profile = network.Saved ? network.Profile : null, authentication = network.Authentication ?? "WPA2PSK";
                        bool sent = await Task.Run(() => WlanProfiles.TryConnect(network.Ssid, secret, authentication, automatic, profile, out message));
                        if (!sent) failure = message;
                        else {
                            // The service connects in the background; wait to see whether it worked.
                            bool? joined = await Task.Run(() => WaitForNetwork(network.Ssid));
                            if (joined == false) {
                                failure = key != null ? "Windows couldn't connect. Check the network security key." : "Windows couldn't connect to this network.";
                                if (profile == null && key != null) await Task.Run(() => WlanProfiles.Forget(network.Ssid));
                            } else done = true;
                        }
                    }
                    if (currentPage != "wifi") return;
                    if (done) { LoadWifi(false); return; }
                    connect.IsEnabled = true;
                    Say(row, failure ?? "Windows couldn't connect to this network.", true);
                };
                if (key != null) key.Submitted = go;
                buttons.Children.Add(connect);
            }
            row.Extra.Children.Add(buttons);
            if (expandedNetwork == network.Ssid) Expand(row, true);
        }
        internal static string ConnectionProblem(WiFiConnectionStatus status)
        {
            return status == WiFiConnectionStatus.InvalidCredential ? "The network security key isn't correct." :
                status == WiFiConnectionStatus.NetworkNotAvailable ? "The network is out of range." :
                status == WiFiConnectionStatus.Timeout ? "The network didn't answer in time." :
                status == WiFiConnectionStatus.AccessRevoked ? "Windows didn't allow connecting to this network." :
                "Windows couldn't connect to this network.";
        }
        // true when the network is joined, false when it is not after a while, null when Windows won't say.
        static bool? WaitForNetwork(string ssid)
        {
            for (int i = 0; i < 8; i++) {
                System.Threading.Thread.Sleep(1000);
                var now = WlanNetworks.List(false);
                if (now.Denied || now.Problem != null) return null;
                if (now.Networks.Any(n => n.Ssid == ssid && n.Connected)) return true;
            }
            return false;
        }

        // A password box with an eye button that shows the key, like Windows'. Enter submits.
        internal sealed class PasswordField
        {
            internal readonly Grid View = new Grid { Margin = new Thickness(0, 0, 0, 8) };
            internal readonly PasswordBox Hidden = new PasswordBox { Padding = new Thickness(8, 6, 32, 6) };
            internal readonly TextBox Shown = new TextBox { Padding = new Thickness(8, 6, 32, 6), Visibility = Visibility.Collapsed };
            internal readonly Button Eye;
            internal Action Submitted;
            internal bool Revealed { get { return Shown.Visibility == Visibility.Visible; } }
            internal string Password { get { return Revealed ? Shown.Text : Hidden.Password; } }
            internal PasswordField(PanelWindow panel)
            {
                AutomationProperties.SetName(Hidden, "Network security key");
                AutomationProperties.SetName(Shown, "Network security key");
                var fill = ControlLook.Alpha(panel.Ink, 0x14);
                var line = (Brush)panel.FindResource("PanelLine");
                foreach (Control box in new Control[] { Hidden, Shown }) {
                    box.Background = fill; box.Foreground = panel.Ink; box.BorderBrush = line; box.BorderThickness = new Thickness(1);
                    box.FontSize = 13;
                }
                Hidden.CaretBrush = Shown.CaretBrush = panel.Ink;
                Hidden.SelectionBrush = Shown.SelectionBrush = panel.Accent;
                Eye = new Button { Content = "", FontFamily = ControlLook.Icons, Width = 30, Padding = new Thickness(0), Margin = new Thickness(0, 1, 1, 1),
                    HorizontalAlignment = HorizontalAlignment.Right, Background = Brushes.Transparent, BorderThickness = new Thickness(0),
                    Foreground = panel.Muted, ToolTip = "Show characters" };
                AutomationProperties.SetName(Eye, "Show characters");
                Eye.Click += delegate { Toggle(); };
                View.Children.Add(Hidden); View.Children.Add(Shown); View.Children.Add(Eye);
                KeyEventHandler enter = (s, e) => { if (Pressed(e.Key)) e.Handled = true; };
                Hidden.KeyDown += enter; Shown.KeyDown += enter;
                // Expanding the network puts the cursor in the key field.
                DependencyPropertyChangedEventHandler shown = (s, e) => { var box = (UIElement)s; if (box.IsVisible) box.Focus(); };
                Hidden.IsVisibleChanged += shown; Shown.IsVisibleChanged += shown;
            }
            // Enter submits the key.
            internal bool Pressed(Key key)
            {
                if (key != Key.Return || Submitted == null) return false;
                Submitted();
                return true;
            }
            internal void Toggle()
            {
                if (Revealed) { Hidden.Password = Shown.Text; Shown.Text = ""; Shown.Visibility = Visibility.Collapsed; Hidden.Visibility = Visibility.Visible; }
                else { Shown.Text = Hidden.Password; Hidden.Password = ""; Hidden.Visibility = Visibility.Collapsed; Shown.Visibility = Visibility.Visible; }
                Eye.ToolTip = Revealed ? "Hide characters" : "Show characters";
                Eye.Content = Revealed ? "" : "";
                AutomationProperties.SetName(Eye, (string)Eye.ToolTip);
            }
        }

        // ---------------- Bluetooth ----------------
        internal sealed class PairedDevice
        {
            internal string Name, Glyph;
            internal bool Connected, Classic;
            internal int Battery = -1;
            internal ulong Address;
            internal uint Class;
            // Headphones, headsets and speakers connect from the list; other devices open Settings.
            internal bool Audio { get { return Classic && (((Class >> 8) & 0x1F) == 4 || (Class == 0 && Glyph == Headphones)); } }
        }
        const string Headphones = "";
        void ShowBluetooth() { ShowPage("bluetooth", "Bluetooth", LoadBluetooth); }

        const string BatteryKey = "{104EA319-6EE2-4701-BD47-8DDBF425BBE5} 2";
        int bluetoothRequest;
        async void LoadBluetooth()
        {
            int request = ++bluetoothRequest;
            Func<bool> stale = () => closed || currentPage != "bluetooth" || request != bluetoothRequest;
            if (subBody.Children.Count == 0) PageNote("Looking for paired devices…", null, null);
            subRefresh.IsEnabled = false;
            var rows = new List<PairedDevice>();
            string problem = null;
            try {
                var classic = await NotificationPanel.Complete(DeviceInformation.FindAllAsync(BluetoothDevice.GetDeviceSelectorFromPairingState(true), new[] { BatteryKey }));
                var low = await NotificationPanel.Complete(DeviceInformation.FindAllAsync(BluetoothLEDevice.GetDeviceSelectorFromPairingState(true), new[] { BatteryKey }));
                if (stale()) return;
                var seen = new HashSet<string>(StringComparer.OrdinalIgnoreCase);
                foreach (var info in classic) {
                    try {
                        var device = await NotificationPanel.Complete(BluetoothDevice.FromIdAsync(info.Id));
                        if (device == null) continue;
                        seen.Add(device.Name);
                        rows.Add(new PairedDevice { Name = device.Name, Glyph = DeviceGlyph(device.ClassOfDevice.RawValue, -1, -1, device.Name),
                            Connected = device.ConnectionStatus == BluetoothConnectionStatus.Connected, Battery = Battery(info),
                            Address = device.BluetoothAddress, Class = device.ClassOfDevice.RawValue, Classic = true });
                    } catch (Exception) { }
                }
                foreach (var info in low) {
                    try {
                        var device = await NotificationPanel.Complete(BluetoothLEDevice.FromIdAsync(info.Id));
                        if (device == null || seen.Contains(device.Name)) continue;
                        rows.Add(new PairedDevice { Name = device.Name, Glyph = DeviceGlyph(0, device.Appearance.Category, device.Appearance.SubCategory, device.Name),
                            Connected = device.ConnectionStatus == BluetoothConnectionStatus.Connected, Battery = Battery(info), Address = device.BluetoothAddress });
                    } catch (Exception) { }
                }
            } catch (Exception e) { problem = "Windows could not list Bluetooth devices. " + e.GetBaseException().Message; }
            if (stale()) return;
            subRefresh.IsEnabled = true;
            subBody.Children.Clear();
            if (problem != null) PageNote(problem, null, null);
            else if (bluetoothRadio != null && bluetoothRadio.State != Windows.Devices.Radios.RadioState.On)
                PageNote("Bluetooth is off. Turn it on from its tile to connect devices.", null, null);
            foreach (var d in rows.OrderByDescending(r => r.Connected).ThenBy(r => r.Name, StringComparer.CurrentCultureIgnoreCase)) BluetoothRow(d);
            if (rows.Count == 0 && problem == null) PageNote("No paired devices.", null, null);
            var add = look.TextButton("Add device", delegate { Open("ms-settings:connecteddevices"); });
            add.HorizontalAlignment = HorizontalAlignment.Left; add.Margin = new Thickness(4, 6, 0, 0);
            subBody.Children.Add(add);
            PageFooter("More Bluetooth settings", "ms-settings:bluetooth");
            // The tile's state line follows what the list found.
            bluetoothConnected = rows.Where(r => r.Connected).Select(r => r.Name).ToList();
            if (bluetoothRadio != null) { bluetooth.Status = BluetoothState(bluetoothRadio.State == Windows.Devices.Radios.RadioState.On, bluetoothConnected); Paint(bluetooth); }
        }
        static int Battery(DeviceInformation info)
        {
            object value;
            if (info.Properties != null && info.Properties.TryGetValue(BatteryKey, out value) && value != null) {
                try { int level = Convert.ToInt32(value); return level >= 0 && level <= 100 ? level : -1; } catch (Exception) { }
            }
            return -1;
        }

        // Icon for a paired device from its Bluetooth class (classic) or appearance (LE), then its name.
        internal static string DeviceGlyph(uint classOfDevice, int leCategory, int leSubcategory, string name)
        {
            const string headphones = Headphones, mouse = "", keyboard = "", phone = "", computer = "", generic = "";
            if (classOfDevice != 0) {
                uint major = (classOfDevice >> 8) & 0x1F, minor = (classOfDevice >> 2) & 0x3F;
                if (major == 4) return headphones;
                if (major == 5) return (minor & 0x30) == 0x20 ? mouse : (minor & 0x30) != 0 ? keyboard : generic;
                if (major == 2) return phone;
                if (major == 1) return computer;
            }
            if (leCategory == 15) return leSubcategory == 2 ? mouse : leSubcategory == 1 ? keyboard : generic;
            if (leCategory == 1) return phone;
            if (leCategory == 2) return computer;
            if (leCategory == 0x21 || leCategory == 0x24 || leCategory == 0x25) return headphones;
            var text = (name ?? "").ToLowerInvariant();
            if (new[] { "buds", "headphone", "headset", "airpods", "wh-", "wf-", "earphone", "speaker" }.Any(text.Contains)) return headphones;
            if (text.Contains("mouse") || text.Contains("mx master")) return mouse;
            if (text.Contains("keyboard") || text.Contains("keys")) return keyboard;
            if (new[] { "phone", "iphone", "galaxy", "pixel" }.Any(text.Contains)) return phone;
            return generic;
        }
        internal static string DeviceDetail(PairedDevice d)
        {
            return (d.Connected ? "Connected" : "Not connected") + (d.Battery >= 0 ? " · battery " + d.Battery + "%" : "");
        }

        void BluetoothRow(PairedDevice device)
        {
            PickerRow row = null;
            row = Row(device.Glyph, device.Name, DeviceDetail(device), device.Connected, delegate { Expand(row, row.Extra.Visibility != Visibility.Visible); });
            var buttons = new StackPanel { Orientation = Orientation.Horizontal, HorizontalAlignment = HorizontalAlignment.Right };
            if (!device.Audio) {
                buttons.Children.Add(look.TextButton("Open in Settings", delegate { Open("ms-settings:bluetooth"); }));
                row.Extra.Children.Add(buttons);
                return;
            }
            Button action = null;
            action = look.TextButton(device.Connected ? "Disconnect" : "Connect", async delegate {
                bool enable = !device.Connected;
                action.IsEnabled = false;
                Say(row, enable ? "Connecting…" : "Disconnecting…", false);
                string message = null;
                ulong address = device.Address;
                bool sent = false;
                try { sent = await Task.Run(() => BluetoothAudio.SetConnected(address, enable, out message)); }
                catch (Exception e) { message = e.GetBaseException().Message; }
                if (currentPage != "bluetooth") return;
                if (!sent) { action.IsEnabled = true; Say(row, message ?? "Windows did not change the connection.", true); return; }
                // Windows answers at once; the device takes a moment. Watch for the change before reloading.
                bool changed = false;
                for (int i = 0; i < 16 && !changed; i++) {
                    await Task.Delay(500);
                    if (closed || currentPage != "bluetooth") return;
                    try {
                        var now = await NotificationPanel.Complete(BluetoothDevice.FromBluetoothAddressAsync(address));
                        changed = now != null && (now.ConnectionStatus == BluetoothConnectionStatus.Connected) == enable;
                    } catch (Exception) { }
                }
                if (changed) { LoadBluetooth(); return; }
                action.IsEnabled = true;
                Say(row, enable ? device.Name + " didn't connect. Make sure it's turned on, in range and not connected to another device."
                                : device.Name + " is still connected. Try again, or disconnect it in Bluetooth settings.", true);
            }, !device.Connected);
            buttons.Children.Add(action);
            row.Extra.Children.Add(buttons);
        }

        // ---------------- Sound output ----------------
        void ShowOutputs() { ShowPage("outputs", "Sound output", LoadOutputs); }
        internal static string OutputDevice(string name) { string device, detail; AudioOutputs.SplitName(name, out device, out detail); return device; }
        internal static string OutputLine(string name, bool current)
        {
            string device, detail; AudioOutputs.SplitName(name, out device, out detail);
            if (!current) return detail;
            return detail == null ? "Current output" : detail + " · current output";
        }

        void LoadOutputs()
        {
            subBody.Children.Clear();
            List<AudioOutputs.Output> outputs;
            try { outputs = AudioOutputs.List(); }
            catch (Exception e) { PageNote("Windows could not list sound outputs. " + e.GetBaseException().Message, "Sound settings", "ms-settings:sound"); return; }
            foreach (var output in outputs) {
                var chosen = output;
                PickerRow row = null;
                row = Row(output.Name.IndexOf("head", StringComparison.OrdinalIgnoreCase) >= 0 ? Headphones : "", OutputDevice(output.Name),
                    OutputLine(output.Name, output.Default), output.Default, delegate {
                        if (chosen.Default) return;
                        if (!AudioOutputs.SetDefault(chosen.Id)) { Say(row, "Windows didn't switch to this output. Choose it in Sound settings.", true); return; }
                        try { if (speakers != null) speakers.Connect(); } catch (Exception) { }
                        RefreshOutput();
                        ReadVolume();
                        LoadOutputs();
                    });
            }
            if (outputs.Count == 0) PageNote("No sound outputs are active.", null, null);
            var mixerRow = Row("", "Volume mixer", "Set the volume for each app", false, ShowMixer, "");
            mixerRow.Frame.Margin = new Thickness(0, 6, 0, 4);
            PageFooter("More volume settings", "ms-settings:sound");
        }

        internal static void TestPickers(ControlCenter center)
        {
            center.ShowPage("test", "Test page", delegate { center.PageNote("Listing", null, null); });
            var first = center.subPages[0];
            if (center.mainPage.Visibility != Visibility.Collapsed || first.View.Visibility != Visibility.Visible || center.pages.Current != first.View ||
                center.subTitle.Text != "Test page" || first.Body.Children.Count != 1)
                throw new Exception("Opening a picker must replace the main page.");
            center.ShowPage("second", "Second page", delegate { center.PageNote("More", null, null); center.PageNote("Even more", null, null); });
            var second = center.subPages[1];
            if (center.pages.Current != second.View || first.View.Visibility != Visibility.Collapsed || second.Body.Children.Count != 2 || center.subTitle.Text != "Second page")
                throw new Exception("A picker opened from a picker must slide in its own frame.");
            center.GoBack();
            if (center.pages.Current != first.View || center.currentPage != "test" || first.Body.Children.Count != 1 || center.subTitle.Text != "Test page")
                throw new Exception("Back must return to the previous picker and refill it.");
            center.GoBack();
            if (center.mainPage.Visibility != Visibility.Visible || first.View.Visibility != Visibility.Collapsed || center.currentPage.Length != 0 || center.trail.Count != 0)
                throw new Exception("Back must return to the main page.");
            if (center.wifi.More == null || center.bluetooth.More == null || center.sound.More != null)
                throw new Exception("Only Wi-Fi and Bluetooth tiles get a picker chevron.");
            var key = new PasswordField(center.panel);
            key.Hidden.Password = "s3cr<t&\"key";
            key.Toggle();
            if (!key.Revealed || key.Shown.Text != "s3cr<t&\"key" || key.Hidden.Password.Length != 0 || key.Password != "s3cr<t&\"key")
                throw new Exception("Showing the key must move it into the visible field.");
            key.Toggle();
            if (key.Revealed || key.Hidden.Password != "s3cr<t&\"key" || key.Shown.Text.Length != 0)
                throw new Exception("Hiding the key must move it back and clear the visible field.");
            bool submitted = false; key.Submitted = delegate { submitted = true; };
            if (!key.Pressed(Key.Return) || !submitted || key.Pressed(Key.Tab)) throw new Exception("Enter in the key field must connect.");
            if (DeviceGlyph(0x240404, -1, -1, "") != Headphones || DeviceGlyph(0x002580, -1, -1, "") != "" ||
                DeviceGlyph(0x002540, -1, -1, "") != "" || DeviceGlyph(0x5A020C, -1, -1, "") != "" ||
                DeviceGlyph(0, 15, 2, "") != "" || DeviceGlyph(0, -1, -1, "WH-1000XM6") != Headphones || DeviceGlyph(0, -1, -1, "Thing") != "")
                throw new Exception("Bluetooth device icons are mapped wrongly.");
            var buds = new PairedDevice { Name = "Buds", Glyph = Headphones, Classic = true, Class = 0x240404, Battery = 80 };
            var mouse = new PairedDevice { Name = "Mouse", Glyph = "", Classic = true, Class = 0x002580 };
            var le = new PairedDevice { Name = "Band", Glyph = Headphones, Classic = false };
            if (!buds.Audio || mouse.Audio || le.Audio || DeviceDetail(buds) != "Not connected · battery 80%")
                throw new Exception("Only classic audio devices connect from the Bluetooth list.");
            WlanProfiles.Test();
            var ordered = Order(new[] {
                new NetworkItem { Ssid = "Cafe", Bars = 4 }, new NetworkItem { Ssid = "Home", Bars = 2, Saved = true },
                new NetworkItem { Ssid = "Office", Bars = 1, Connected = true }, new NetworkItem { Ssid = "", Bars = 4 },
                new NetworkItem { Ssid = "Cafe", Bars = 1 }, new NetworkItem { Ssid = "Attic", Bars = 4 } });
            if (!ordered.Select(n => n.Ssid).SequenceEqual(new[] { "Office", "Home", "Attic", "Cafe" }) || ordered[3].Bars != 4)
                throw new Exception("Wi-Fi networks sort connected, saved, then by signal and name, once each.");
            var fromService = FromWlan(new WlanNetworks.Network { Ssid = "Home", Profile = "Home", Quality = 90, Saved = true, Secured = true, Authentication = "WPA2PSK" });
            if (fromService.Bars != 4 || !fromService.Saved || fromService.Native != null || fromService.Profile != "Home")
                throw new Exception("WLAN service networks must carry their profile and signal into the list.");
            if (ProfileAuthentication(NetworkAuthenticationType.RsnaPsk) != "WPA2PSK" || ProfileAuthentication(NetworkAuthenticationType.Rsna) != null ||
                ProfileAuthentication(NetworkAuthenticationType.Open80211) != "open")
                throw new Exception("Wi-Fi security types map to WLAN profiles wrongly.");
            if (ConnectionProblem(WiFiConnectionStatus.InvalidCredential).IndexOf("key", StringComparison.Ordinal) < 0)
                throw new Exception("A wrong key must be reported as such.");
            // Reading the outputs (never switching them): names resolve and at most one is the default.
            var outputs = AudioOutputs.List();
            if (outputs.Count(o => o.Default) > 1 || outputs.Any(o => String.IsNullOrEmpty(o.Name) || String.IsNullOrEmpty(o.Id)))
                throw new Exception("Sound outputs must list with names and one default.");
            if (SignalGlyph(4) != "" || SignalGlyph(1) != "") throw new Exception("Signal bars are mapped wrongly.");
        }
    }
}
