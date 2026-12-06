using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.IO;
using System.Linq;
using System.Runtime.InteropServices;
using System.Text;
using System.Threading;
using System.Threading.Tasks;
using System.Windows;
using System.Windows.Automation;
using System.Windows.Controls;
using System.Windows.Media;
using Windows.Foundation;
using Windows.UI.Notifications;
using Windows.UI.Notifications.Management;

namespace DesktopStudio.Panels
{
    internal sealed class NotificationPanel
    {
        internal sealed class Row
        {
            internal uint Id;
            internal long Order;
            internal DateTimeOffset Created;
            internal string App, Title, Body;

            internal bool Same(Row other)
            {
                return Id == other.Id && Created == other.Created && App == other.App &&
                    Title == other.Title && Body == other.Body;
            }
        }

        readonly PanelWindow panel;
        readonly StackPanel cards = new StackPanel();
        readonly TextBlock message = new TextBlock { TextWrapping = TextWrapping.Wrap };
        readonly WrapPanel actions = new WrapPanel { Margin = new Thickness(0, 8, 0, 0) };
        UserNotificationListener listener;
        Row[] shown;
        bool closed, subscribed, subscriptionTried, reading, pending, busy;
        int queued;
        string state;

        NotificationPanel(PanelWindow panel)
        {
            this.panel = panel;
            message.Foreground = panel.Muted;
            panel.Body.Children.Add(message);
            panel.Body.Children.Add(cards);
            panel.Body.Children.Add(actions);
        }

        internal static void Build(PanelWindow panel)
        {
            var page = new NotificationPanel(panel);
            panel.Loaded += delegate { page.Refresh(); };
            panel.Closed += delegate {
                page.closed = true; page.Unsubscribe();
                if (page.historyWatch != null) { page.historyWatch.Dispose(); page.historyWatch = null; }
            };
        }

        internal static Task<T> Complete<T>(IAsyncOperation<T> operation)
        {
            var completion = new TaskCompletionSource<T>();
            operation.Completed = (op, status) => {
                try { completion.TrySetResult(op.GetResults()); }
                catch (Exception ex) { completion.TrySetException(ex); }
            };
            return completion.Task;
        }

        [DllImport("kernel32.dll", CharSet = CharSet.Unicode)]
        static extern int GetCurrentPackageFullName(ref int length, StringBuilder name);

        internal static bool HasIdentity()
        {
            int length = 0;
            int result = GetCurrentPackageFullName(ref length, null);
            if (result == 15700) return false; // APPMODEL_ERROR_NO_PACKAGE
            if (result != 122 && result != 0) throw new System.ComponentModel.Win32Exception(result);
            return true;
        }

        void ShowState(string next, string detail)
        {
            message.Text = detail;
            message.Visibility = detail.Length == 0 ? Visibility.Collapsed : Visibility.Visible;
            if (state == next) return;
            state = next;
            panel.Note("");
            actions.Children.Clear();
            if (next != "allowed") {
                Unsubscribe();
                shown = null;
                cards.Children.Clear();
            }
            if (next == "identity") {
                string script = RegistrationScript();
                if (File.Exists(script) && CanRegister()) AddAction("Register notification access…", Register);
            }
            if (next == "history") { AddAction("Clear all", ClearHistory); AddAction("Refresh", Refresh); }
            if (next == "registered") AddAction("Reopen panel", Reopen);
            if (next == "ask") AddAction("Allow notifications…", RequestAccess);
            if (next == "denied") AddAction("Notification privacy settings", OpenPrivacy);
            if (next == "allowed" || next == "error" || next == "denied") AddAction("Refresh", Refresh);
            AddAction("Open Windows center", OpenWindowsCenter);
        }

        void AddAction(string label, Action click)
        {
            var button = panel.ActionButton(label, click);
            button.Margin = new Thickness(0, 2, 4, 0);
            actions.Children.Add(button);
        }

        bool AccessAllowed()
        {
            var status = listener.GetAccessStatus();
            if (status == UserNotificationListenerAccessStatus.Allowed) return true;
            if (status == UserNotificationListenerAccessStatus.Denied)
                ShowState("denied", "Notification access is off. You can enable it for Desktop Studio Panels in Windows privacy settings.");
            else ShowState("ask", "Allow Desktop Studio to read and dismiss the notifications in your Windows center.");
            return false;
        }

        async void RequestAccess()
        {
            if (busy || closed) return;
            busy = true;
            panel.KeepOpen = true;
            actions.IsEnabled = false;
            try {
                // Windows requires this call on the foreground UI thread, after a user gesture.
                await Complete(listener.RequestAccessAsync());
                IslandHost.RefreshAccess(panel.Profile);
            } catch (Exception ex) {
                if (!closed) ShowState("error", "Windows could not request notification access. " + ex.GetBaseException().Message);
                return;
            } finally {
                busy = false;
                panel.KeepOpen = false;
                if (!closed) actions.IsEnabled = true;
            }
            if (!closed) Refresh();
        }

        async void Refresh()
        {
            if (closed || busy) return;
            if (reading) { pending = true; return; }
            reading = true;
            try {
                do {
                    pending = false;
                    if (!HasIdentity()) {
                        if (NotificationHistory.Available) { ReadHistory(); continue; }
                        ShowState("identity", File.Exists(RegistrationScript()) && CanRegister()
                            ? "Register Desktop Studio Panels for this Windows account, then choose whether to allow notification access."
                            : "Windows' notification history is not available here. You can still open the Windows center.");
                        return;
                    }
                    if (listener == null) listener = UserNotificationListener.Current;
                    if (!AccessAllowed()) return;
                    Subscribe();
                    var snapshot = await Complete(listener.GetNotificationsAsync(NotificationKinds.Toast));
                    if (closed || !AccessAllowed()) return;
                    var rows = new List<Row>();
                    int skipped = 0;
                    foreach (var item in snapshot) {
                        try { rows.Add(Read(item)); }
                        catch { skipped++; }
                    }
                    ShowState("allowed", rows.Count == 0 && skipped == 0 ? "You're all caught up." : "");
                    Render(rows, Dismiss);
                    string notice = subscribed ? "" : "Use Refresh to check for new notifications.";
                    if (skipped != 0) notice = (skipped == 1 ? "One notification could not be displayed. " :
                        skipped + " notifications could not be displayed. ") + notice;
                    panel.Note(notice.Trim());
                } while (pending && !closed);
            } catch (Exception ex) {
                if (!closed) ShowState("error", "Windows could not read the notification center. " + ex.GetBaseException().Message);
            } finally { reading = false; }
        }

        // Without package identity the panel reads Windows' notification history directly.
        FileSystemWatcher historyWatch;
        void ReadHistory()
        {
            var hidden = NotificationHistory.Hidden();
            var toasts = NotificationHistory.Read().Where(t => !hidden.Contains(t.Order)).ToList();
            foreach (var toast in toasts) toast.Row.Order = toast.Order;
            ShowState("history", toasts.Count == 0 ? "You're all caught up." : "");
            Render(toasts.Select(t => t.Row), HideFromHistory);
            if (historyWatch == null) {
                try {
                    historyWatch = NotificationHistory.Watch(delegate {
                        if (Interlocked.Exchange(ref queued, 1) != 0 || panel.Dispatcher.HasShutdownStarted) return;
                        panel.Dispatcher.BeginInvoke((Action)delegate { Interlocked.Exchange(ref queued, 0); Refresh(); });
                    });
                } catch (Exception) { }
            }
            panel.Note("");
        }

        void HideFromHistory(Row row)
        {
            NotificationHistory.Hide(new[] { row.Order });
            Refresh();
        }

        void ClearHistory()
        {
            if (shown != null) NotificationHistory.Hide(shown.Select(r => r.Order));
            Refresh();
        }

        // Loose registration only works when Windows allows development apps (Developer Mode).
        internal static bool CanRegister()
        {
            try {
                object dev = Microsoft.Win32.Registry.GetValue(@"HKEY_LOCAL_MACHINE\SOFTWARE\Microsoft\Windows\CurrentVersion\AppModelUnlock",
                    "AllowDevelopmentWithoutDevLicense", 0);
                return dev is int && (int)dev != 0 ||
                    File.Exists(Path.Combine(AppDomain.CurrentDomain.BaseDirectory, "PanelIdentity", "DesktopStudio.Panels.msix"));
            } catch (Exception) { return false; }
        }

        void Subscribe()
        {
            if (subscriptionTried) return;
            subscriptionTried = true;
            try { listener.NotificationChanged += Changed; subscribed = true; }
            catch (Exception) { } // Some builds expose only snapshots.
        }

        void Unsubscribe()
        {
            if (subscribed) {
                try { listener.NotificationChanged -= Changed; } catch (Exception) { }
            }
            subscribed = false;
            subscriptionTried = false;
        }

        void Changed(UserNotificationListener sender, UserNotificationChangedEventArgs args)
        {
            if (Interlocked.Exchange(ref queued, 1) != 0 || panel.Dispatcher.HasShutdownStarted) return;
            panel.Dispatcher.BeginInvoke((Action)delegate { Interlocked.Exchange(ref queued, 0); Refresh(); });
        }

        static Row FromText(uint id, DateTimeOffset created, string app, IEnumerable<string> text)
        {
            var lines = text.Where(line => !String.IsNullOrWhiteSpace(line)).Select(line => line.Trim()).ToArray();
            return new Row { Id = id, Created = created, App = String.IsNullOrWhiteSpace(app) ? "Windows" : app,
                Title = lines.Length == 0 ? "Notification" : lines[0], Body = String.Join(Environment.NewLine, lines.Skip(1)) };
        }

        internal static Row Read(UserNotification item)
        {
            string app = null;
            try { app = item.AppInfo.DisplayInfo.DisplayName; } catch (Exception) { }
            var visual = item.Notification.Visual;
            var binding = visual.GetBinding(KnownNotificationBindings.ToastGeneric) ?? visual.Bindings.FirstOrDefault();
            return FromText(item.Id, item.CreationTime, app, binding == null ? Enumerable.Empty<string>() :
                binding.GetTextElements().Select(element => element.Text));
        }

        void Render(IEnumerable<Row> notifications, Action<Row> dismiss)
        {
            var order = notifications.OrderByDescending(row => row.Created).ThenByDescending(row => row.Id).ToArray();
            if (shown != null && shown.Length == order.Length && shown.Zip(order, (a, b) => a.Same(b)).All(equal => equal)) return;
            cards.Children.Clear();
            shown = order;
            foreach (var row in order) cards.Children.Add(Card(row, dismiss));
        }

        Border Card(Row row, Action<Row> dismiss)
        {
            var card = new Border { BorderBrush = (Brush)panel.FindResource("PanelLine"), BorderThickness = new Thickness(1),
                CornerRadius = new CornerRadius(Math.Min(14, panel.Radius)), Padding = new Thickness(12, 9, 10, 11),
                Margin = new Thickness(0, 0, 0, 6), SnapsToDevicePixels = true };
            var content = new StackPanel();
            card.Child = content;
            var header = new DockPanel();
            var remove = panel.ActionButton("", delegate { dismiss(row); });
            remove.FontFamily = PanelWindow.IconFont; remove.FontSize = 10; remove.HorizontalContentAlignment = HorizontalAlignment.Center;
            remove.Width = 28; remove.Height = 26; remove.Padding = new Thickness(0);
            remove.ToolTip = state == "history" ? "Hide from this list (Windows keeps it in its own center)" : "Dismiss from Windows notification center";
            AutomationProperties.SetName(remove, "Dismiss " + row.Title);
            DockPanel.SetDock(remove, Dock.Right); header.Children.Add(remove);
            if (panel.Flag("showTime", true)) {
                var date = row.Created.ToLocalTime();
                var time = new TextBlock { Text = date.ToString(date.Date == DateTime.Today ? "t" : "g"),
                    Foreground = panel.Muted, FontSize = 11, VerticalAlignment = VerticalAlignment.Center,
                    Margin = new Thickness(6, 0, 4, 0), ToolTip = date.ToString("f") };
                DockPanel.SetDock(time, Dock.Right); header.Children.Add(time);
            }
            header.Children.Add(new TextBlock { Text = row.App, Foreground = panel.Muted, FontSize = 12,
                TextTrimming = TextTrimming.CharacterEllipsis, VerticalAlignment = VerticalAlignment.Center });
            content.Children.Add(header);
            content.Children.Add(new TextBlock { Text = row.Title, TextWrapping = TextWrapping.Wrap,
                FontWeight = FontWeights.SemiBold, FontSize = 15, Foreground = panel.Ink });
            if (row.Body.Length != 0 && panel.Flag("showBody", true)) content.Children.Add(new TextBlock {
                Text = row.Body, TextWrapping = TextWrapping.Wrap, FontSize = 13, Foreground = panel.Muted,
                Margin = new Thickness(0, 4, 0, 0) });
            return card;
        }

        void Dismiss(Row row)
        {
            try {
                if (!AccessAllowed()) return;
                var current = listener.GetNotification(row.Id);
                if (current != null && current.CreationTime == row.Created) listener.RemoveNotification(row.Id);
                Refresh();
            } catch (Exception ex) { panel.Note("Could not dismiss the notification. " + ex.GetBaseException().Message); }
        }

        static string RegistrationScript()
        {
            return Path.Combine(AppDomain.CurrentDomain.BaseDirectory, "PanelIdentity", "Register.ps1");
        }

        async void Register()
        {
            if (busy || closed) return;
            busy = true;
            actions.IsEnabled = false;
            panel.Note("Registering Desktop Studio Panels…");
            try {
                var start = new ProcessStartInfo(Path.Combine(Environment.SystemDirectory, @"WindowsPowerShell\v1.0\powershell.exe"),
                    "-NoProfile -NonInteractive -ExecutionPolicy RemoteSigned -File \"" + RegistrationScript() + "\"") {
                    UseShellExecute = false, CreateNoWindow = true, RedirectStandardOutput = true, RedirectStandardError = true };
                using (var process = Process.Start(start)) {
                    var output = process.StandardOutput.ReadToEndAsync();
                    var error = process.StandardError.ReadToEndAsync();
                    await Task.WhenAll(output, error);
                    await Task.Run((Action)process.WaitForExit);
                    if (process.ExitCode != 0) throw new InvalidOperationException(
                        String.Join(Environment.NewLine, new[] { error.Result, output.Result }.Where(s => !String.IsNullOrWhiteSpace(s))).Trim());
                }
                IslandHost.RefreshAccess(panel.Profile);
                if (!closed) ShowState("registered", "Registration finished. Reopen the panel to request Windows notification permission.");
            } catch (Exception ex) {
                if (!closed) panel.Note("Registration failed. " + ShortError(ex.GetBaseException().Message));
            } finally { busy = false; if (!closed) actions.IsEnabled = true; }
        }

        // PowerShell appends its script position and error record; keep the readable sentence.
        internal static string ShortError(string text)
        {
            var lines = (text ?? "").Replace("\r", "").Split('\n')
                .TakeWhile(line => !line.StartsWith("At ", StringComparison.Ordinal) && !line.TrimStart().StartsWith("+", StringComparison.Ordinal))
                .Select(line => line.Trim()).Where(line => line.Length > 0);
            string joined = String.Join(" ", lines);
            return joined.Length > 260 ? joined.Substring(0, 257) + "…" : joined;
        }

        static string Quote(string argument)
        {
            // CommandLineToArgvW doubles trailing backslashes inside quoted arguments.
            var result = new StringBuilder("\""); int slashes = 0;
            foreach (char c in argument) {
                if (c == '\\') { slashes++; continue; }
                result.Append('\\', c == '"' ? 2 * slashes + 1 : slashes);
                result.Append(c); slashes = 0;
            }
            return result.Append('\\', slashes * 2).Append('"').ToString();
        }

        void Reopen()
        {
            try {
                var arguments = new List<string>();
                string[] original = Environment.GetCommandLineArgs();
                for (int i = 1; i < original.Length; i++) {
                    if (original[i] == "--after-panel-pid") { i++; continue; }
                    arguments.Add(original[i]);
                }
                using (var current = Process.GetCurrentProcess()) {
                    arguments.Add("--after-panel-pid"); arguments.Add(current.Id.ToString());
                    using (Process.Start(new ProcessStartInfo(current.MainModule.FileName,
                        String.Join(" ", arguments.Select(Quote))) { UseShellExecute = false })) { }
                }
                panel.Close();
            } catch (Exception ex) { panel.Note(ex.GetBaseException().Message); }
        }

        void OpenPrivacy()
        {
            try { using (Process.Start(new ProcessStartInfo("ms-settings:privacy-notifications") { UseShellExecute = true })) { } }
            catch (Exception ex) { panel.Note(ex.GetBaseException().Message); }
        }

        // Panels.exe is an x64 binary. INPUT is 40 bytes and its keyboard union begins at byte 8.
        [StructLayout(LayoutKind.Explicit, Size = 40)]
        struct NativeInput
        {
            [FieldOffset(0)] internal uint Type;
            [FieldOffset(8)] internal ushort Key;
            [FieldOffset(12)] internal uint Flags;
        }
        [DllImport("user32.dll")] static extern short GetAsyncKeyState(int key);
        [DllImport("user32.dll", SetLastError = true)] static extern uint SendInput(uint count, NativeInput[] input, int size);
        static NativeInput Key(ushort key, bool release) { return new NativeInput { Type = 1, Key = key, Flags = release ? 2u : 0u }; }

        static ushort CenterKey()
        {
            // Framework apps without OS compatibility declarations can report Windows 8 here.
            int build;
            string number = Microsoft.Win32.Registry.GetValue(
                @"HKEY_LOCAL_MACHINE\SOFTWARE\Microsoft\Windows NT\CurrentVersion", "CurrentBuildNumber", "") as string;
            return (ushort)(Int32.TryParse(number, out build) && build < 22000 ? 'A' : 'N');
        }

        void OpenWindowsCenter()
        {
            bool held = ((GetAsyncKeyState(0x5B) | GetAsyncKeyState(0x5C)) & 0x8000) != 0;
            ushort key = CenterKey();
            var keys = new List<NativeInput>();
            if (!held) keys.Add(Key(0x5B, false));
            keys.Add(Key(key, false)); keys.Add(Key(key, true));
            if (!held) keys.Add(Key(0x5B, true));
            if (SendInput((uint)keys.Count, keys.ToArray(), Marshal.SizeOf(typeof(NativeInput))) == keys.Count)
                panel.Close();
            else panel.Note("Windows could not open its notification center.");
        }

        internal static void Test(PanelWindow panel)
        {
            var page = new NotificationPanel(panel);
            var older = FromText(1, DateTimeOffset.Now.AddHours(-1), "", new string[0]);
            var recent = FromText(2, DateTimeOffset.Now, "Calendar", new[] { "  ", "Meeting", "Room A", "Level 2" });
            if (older.Title != "Notification" || older.App != "Windows" || recent.Body != "Room A" + Environment.NewLine + "Level 2")
                throw new Exception("Notification text fixture failed.");
            uint dismissed = 0;
            page.Render(new[] { older, recent }, r => dismissed = r.Id);
            if (page.cards.Children.Count != 2 || page.shown[0].Id != 2) throw new Exception("Notification ordering failed.");
            var item = (StackPanel)((Border)page.cards.Children[0]).Child;
            var head = (DockPanel)item.Children[0];
            if (item.Children.Count != (panel.Flag("showBody", true) ? 3 : 2) ||
                head.Children.Count != (panel.Flag("showTime", true) ? 3 : 2)) throw new Exception("Notification display options failed.");
            ((Button)head.Children[0]).RaiseEvent(new RoutedEventArgs(Button.ClickEvent));
            if (dismissed != 2) throw new Exception("Wrong notification dismissal target.");
            object previousTime, previousBody;
            bool hadTime = panel.Options.TryGetValue("showTime", out previousTime);
            bool hadBody = panel.Options.TryGetValue("showBody", out previousBody);
            try {
                panel.Options["showTime"] = false; panel.Options["showBody"] = false;
                var compact = (StackPanel)page.Card(recent, r => { }).Child;
                if (compact.Children.Count != 2 || ((DockPanel)compact.Children[0]).Children.Count != 2)
                    throw new Exception("Notification time and body should be hidden.");
            } finally {
                if (hadTime) panel.Options["showTime"] = previousTime; else panel.Options.Remove("showTime");
                if (hadBody) panel.Options["showBody"] = previousBody; else panel.Options.Remove("showBody");
            }
            page.Render(new[] { older }, r => { });
            if (page.shown.Length != 1 || page.shown[0].Id != 1) throw new Exception("Notification removal failed.");
            page.ShowState("denied", "Access is off");
            if (page.cards.Children.Count != 0 || page.shown != null ||
                !page.actions.Children.OfType<Button>().Any(b => (string)b.Content == "Open Windows center"))
                throw new Exception("Notification privacy fallback failed.");
        }
    }
}
