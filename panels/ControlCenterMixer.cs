using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.Globalization;
using System.IO;
using System.Linq;
using System.Runtime.InteropServices;
using System.Text;
using System.Windows;
using System.Windows.Automation;
using System.Windows.Controls;
using System.Windows.Media;
using System.Windows.Media.Imaging;
using System.Windows.Threading;

namespace DesktopStudio.Panels
{
    // The per-app volume mixer: the audio sessions on the default output (Core Audio's
    // IAudioSessionManager2), one row per app with its icon, name, its own slider and mute.
    internal sealed class AudioSessions : IDisposable
    {
        // One session as Windows reports it.
        internal sealed class Entry
        {
            internal string Instance, DisplayName;
            internal int Pid, State;          // AudioSessionState: 0 inactive, 1 active, 2 expired
            internal bool System, Muted;
            internal float Volume;
            internal object Control;
        }
        // One row in the mixer: an app's sessions together.
        internal sealed class App
        {
            internal string Key, Name, Path;
            internal int Pid, Volume;
            internal bool System, Active, Muted;
            internal readonly List<object> Controls = new List<object>();
        }

        [ComImport, Guid("A95664D2-9614-4F35-A746-DE8DB63617E6"), InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
        interface IDeviceEnumerator
        {
            [PreserveSig] int EnumAudioEndpoints(int flow, uint state, out IntPtr devices);
            [PreserveSig] int GetDefaultAudioEndpoint(int flow, int role, out IDevice device);
        }
        [ComImport, Guid("D666063F-1587-4E43-81F1-B948E807363F"), InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
        interface IDevice
        {
            [PreserveSig] int Activate(ref Guid id, int context, IntPtr parameters, [MarshalAs(UnmanagedType.IUnknown)] out object endpoint);
        }
        [ComImport, Guid("77AA99A0-1BD6-484F-8BC7-2C654C9A9B6F"), InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
        interface ISessionManager2
        {
            [PreserveSig] int GetAudioSessionControl(IntPtr group, uint flags, out IntPtr control);
            [PreserveSig] int GetSimpleAudioVolume(IntPtr group, uint flags, out IntPtr volume);
            [PreserveSig] int GetSessionEnumerator(out ISessionEnumerator sessions);
        }
        [ComImport, Guid("E2F5BB11-0570-40CA-ACDD-3AA01277DEE8"), InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
        interface ISessionEnumerator
        {
            [PreserveSig] int GetCount(out int count);
            [PreserveSig] int GetSession(int index, [MarshalAs(UnmanagedType.IUnknown)] out object session);
        }
        [ComImport, Guid("BFB7FF88-7239-4FC9-8FA2-07C950BE9C6D"), InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
        interface ISessionControl2
        {
            [PreserveSig] int GetState(out int state);
            [PreserveSig] int GetDisplayName([MarshalAs(UnmanagedType.LPWStr)] out string name);
            [PreserveSig] int SetDisplayName([MarshalAs(UnmanagedType.LPWStr)] string name, ref Guid context);
            [PreserveSig] int GetIconPath([MarshalAs(UnmanagedType.LPWStr)] out string path);
            [PreserveSig] int SetIconPath([MarshalAs(UnmanagedType.LPWStr)] string path, ref Guid context);
            [PreserveSig] int GetGroupingParam(out Guid group);
            [PreserveSig] int SetGroupingParam(ref Guid group, ref Guid context);
            [PreserveSig] int RegisterAudioSessionNotification(IntPtr sink);
            [PreserveSig] int UnregisterAudioSessionNotification(IntPtr sink);
            [PreserveSig] int GetSessionIdentifier([MarshalAs(UnmanagedType.LPWStr)] out string id);
            [PreserveSig] int GetSessionInstanceIdentifier([MarshalAs(UnmanagedType.LPWStr)] out string id);
            [PreserveSig] int GetProcessId(out uint pid);
            [PreserveSig] int IsSystemSoundsSession();
        }
        [ComImport, Guid("87CE5498-68D6-44E5-9215-6DA47EF883D8"), InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
        interface ISimpleVolume
        {
            [PreserveSig] int SetMasterVolume(float level, ref Guid context);
            [PreserveSig] int GetMasterVolume(out float level);
            [PreserveSig] int SetMute([MarshalAs(UnmanagedType.Bool)] bool mute, ref Guid context);
            [PreserveSig] int GetMute([MarshalAs(UnmanagedType.Bool)] out bool mute);
        }
        [DllImport("shlwapi.dll", CharSet = CharSet.Unicode)] static extern int SHLoadIndirectString(string source, StringBuilder output, int size, IntPtr reserved);
        [DllImport("kernel32.dll")] static extern IntPtr OpenProcess(uint access, bool inherit, int pid);
        [DllImport("kernel32.dll")] static extern bool CloseHandle(IntPtr handle);
        [DllImport("kernel32.dll", CharSet = CharSet.Unicode)] static extern bool QueryFullProcessImageName(IntPtr process, int flags, StringBuilder name, ref int size);

        internal readonly List<App> Apps = new List<App>();
        readonly List<object> owned = new List<object>();
        Guid context = Guid.NewGuid();

        // Reads the sessions on the default playback device.
        internal static AudioSessions Read()
        {
            var result = new AudioSessions();
            var entries = new List<Entry>();
            var enumerator = (IDeviceEnumerator)Activator.CreateInstance(Type.GetTypeFromCLSID(new Guid("BCDE0395-E52F-467C-8E3D-C4579291692E")));
            IDevice device = null; object managerObject = null; ISessionEnumerator sessions = null;
            try {
                if (enumerator.GetDefaultAudioEndpoint(0, 1, out device) != 0 || device == null) return result;
                Guid id = typeof(ISessionManager2).GUID;
                if (device.Activate(ref id, 23, IntPtr.Zero, out managerObject) != 0 || managerObject == null) return result;
                if (((ISessionManager2)managerObject).GetSessionEnumerator(out sessions) != 0 || sessions == null) return result;
                int count;
                if (sessions.GetCount(out count) != 0) return result;
                for (int i = 0; i < count; i++) {
                    object raw;
                    if (sessions.GetSession(i, out raw) != 0 || raw == null) continue;
                    var control = raw as ISessionControl2; var volume = raw as ISimpleVolume;
                    if (control == null || volume == null) { Marshal.ReleaseComObject(raw); continue; }
                    var entry = new Entry { Control = raw };
                    int state; control.GetState(out state); entry.State = state;
                    string name; if (control.GetDisplayName(out name) == 0) entry.DisplayName = name;
                    string instance; if (control.GetSessionInstanceIdentifier(out instance) == 0) entry.Instance = instance;
                    uint pid; if (control.GetProcessId(out pid) >= 0) entry.Pid = (int)pid;
                    entry.System = control.IsSystemSoundsSession() == 0;
                    float level; if (volume.GetMasterVolume(out level) == 0) entry.Volume = level;
                    bool muted; if (volume.GetMute(out muted) == 0) entry.Muted = muted;
                    result.owned.Add(raw);
                    entries.Add(entry);
                }
            } finally {
                if (sessions != null) Marshal.ReleaseComObject(sessions);
                if (managerObject != null) Marshal.ReleaseComObject(managerObject);
                if (device != null) Marshal.ReleaseComObject(device);
                Marshal.ReleaseComObject(enumerator);
            }
            foreach (var entry in entries)
                if (!String.IsNullOrEmpty(entry.DisplayName) && entry.DisplayName.StartsWith("@", StringComparison.Ordinal)) entry.DisplayName = Indirect(entry.DisplayName);
            result.Apps.AddRange(Arrange(entries, Describe));
            return result;
        }

        static string Indirect(string source)
        {
            try {
                var text = new StringBuilder(512);
                return SHLoadIndirectString(source, text, text.Capacity, IntPtr.Zero) == 0 ? text.ToString() : null;
            } catch (Exception) { return null; }
        }

        // An app's name (its file description) and executable path from its process id.
        internal static KeyValuePair<string, string> Describe(int pid)
        {
            if (pid <= 0) return new KeyValuePair<string, string>(null, null);
            string path = null;
            IntPtr process = OpenProcess(0x1000, false, pid);  // PROCESS_QUERY_LIMITED_INFORMATION
            if (process != IntPtr.Zero) {
                try {
                    var name = new StringBuilder(1024); int size = name.Capacity;
                    if (QueryFullProcessImageName(process, 0, name, ref size)) path = name.ToString();
                } finally { CloseHandle(process); }
            }
            string description = null;
            if (path != null) {
                try { description = FileVersionInfo.GetVersionInfo(path).FileDescription; } catch (Exception) { }
                if (String.IsNullOrWhiteSpace(description)) description = System.IO.Path.GetFileNameWithoutExtension(path);
            } else {
                try { using (var p = Process.GetProcessById(pid)) description = p.ProcessName; } catch (Exception) { }
            }
            return new KeyValuePair<string, string>(description == null ? null : description.Trim(), path);
        }

        // What the mixer calls a session: the name the app gave it, else its program's description.
        internal static string Name(string display, string description)
        {
            if (!String.IsNullOrWhiteSpace(display) && !display.StartsWith("@", StringComparison.Ordinal)) return display.Trim();
            if (!String.IsNullOrWhiteSpace(description)) return description.Trim();
            return "App";
        }

        // Expired sessions go; an app's sessions become one row (muted only when all are); system
        // sounds come first, then apps by name, so rows don't jump as apps start and stop playing.
        internal static List<App> Arrange(IEnumerable<Entry> entries, Func<int, KeyValuePair<string, string>> describe)
        {
            var byKey = new Dictionary<string, App>(StringComparer.OrdinalIgnoreCase);
            var apps = new List<App>();
            foreach (var e in entries) {
                if (e.State == 2) continue;
                string key = e.System ? "system" : e.Pid > 0 ? "pid:" + e.Pid.ToString(CultureInfo.InvariantCulture) : "session:" + (e.Instance ?? "");
                App app;
                if (!byKey.TryGetValue(key, out app)) {
                    var about = e.System ? new KeyValuePair<string, string>(null, null) : describe(e.Pid);
                    app = new App { Key = key, Pid = e.Pid, System = e.System, Path = about.Value, Muted = e.Muted,
                        Name = e.System ? "System sounds" : Name(e.DisplayName, about.Key), Volume = IndicatorPanel.Percent(e.Volume * 100) };
                    byKey[key] = app; apps.Add(app);
                } else {
                    app.Muted &= e.Muted;
                    if (e.State == 1 && !app.Active) app.Volume = IndicatorPanel.Percent(e.Volume * 100);
                    if (app.Name == "App" && !String.IsNullOrWhiteSpace(e.DisplayName)) app.Name = Name(e.DisplayName, null);
                }
                app.Active |= e.State == 1;
                if (e.Control != null) app.Controls.Add(e.Control);
            }
            return apps.OrderByDescending(a => a.System).ThenBy(a => a.Name, StringComparer.CurrentCultureIgnoreCase).ThenBy(a => a.Key, StringComparer.Ordinal).ToList();
        }

        internal static bool SameApps(IList<App> a, IList<App> b)
        {
            if (a == null || b == null || a.Count != b.Count) return false;
            for (int i = 0; i < a.Count; i++) if (a[i].Key != b[i].Key || a[i].Name != b[i].Name) return false;
            return true;
        }

        internal bool Set(App app, int percent)
        {
            bool ok = app.Controls.Count > 0;
            float level = IndicatorPanel.Percent(percent) / 100f;
            foreach (var control in app.Controls) {
                var volume = control as ISimpleVolume;
                try { ok &= volume != null && volume.SetMasterVolume(level, ref context) == 0; } catch (Exception) { ok = false; }
            }
            if (ok) app.Volume = IndicatorPanel.Percent(percent);
            return ok;
        }
        internal bool SetMute(App app, bool mute)
        {
            bool ok = app.Controls.Count > 0;
            foreach (var control in app.Controls) {
                var volume = control as ISimpleVolume;
                try { ok &= volume != null && volume.SetMute(mute, ref context) == 0; } catch (Exception) { ok = false; }
            }
            if (ok) app.Muted = mute;
            return ok;
        }

        public void Dispose()
        {
            foreach (var o in owned) { try { Marshal.ReleaseComObject(o); } catch (Exception) { } }
            owned.Clear();
            foreach (var app in Apps) app.Controls.Clear();
        }

        internal static void Test()
        {
            Func<int, KeyValuePair<string, string>> describe = pid =>
                pid == 10 ? new KeyValuePair<string, string>("Spotify", @"C:\Apps\Spotify.exe") :
                pid == 20 ? new KeyValuePair<string, string>("Firefox", @"C:\Apps\firefox.exe") : new KeyValuePair<string, string>(null, null);
            var entries = new List<Entry> {
                new Entry { Pid = 20, State = 0, Volume = 0.5f, Muted = true, Instance = "a" },
                new Entry { Pid = 20, State = 1, Volume = 0.25f, Muted = false, Instance = "b" },
                new Entry { Pid = 10, State = 1, Volume = 1f, Muted = true, Instance = "c" },
                new Entry { Pid = 0, State = 0, System = true, Volume = 0.8f, DisplayName = "@%SystemRoot%\\System32\\AudioSrv.Dll,-202", Instance = "d" },
                new Entry { Pid = 30, State = 2, Volume = 1f, Instance = "e" },
                new Entry { Pid = 40, State = 1, Volume = 0.333f, DisplayName = "Discord voice", Instance = "f" },
            };
            var apps = Arrange(entries, describe);
            if (apps.Count != 4 || !apps[0].System || apps[0].Name != "System sounds" || apps[0].Volume != 80)
                throw new Exception("System sounds come first in the mixer.");
            if (apps[1].Name != "Discord voice" || apps[1].Volume != 33 || apps[2].Name != "Firefox" || apps[3].Name != "Spotify")
                throw new Exception("Mixer apps must use their session or program name and sort by it.");
            var firefox = apps[2];
            if (firefox.Muted || firefox.Volume != 25 || !firefox.Active || firefox.Path != @"C:\Apps\firefox.exe")
                throw new Exception("An app's sessions must merge: unmuted if any is, the active session's volume.");
            if (!apps[3].Muted || apps.Any(a => a.Pid == 30)) throw new Exception("Expired sessions leave the mixer.");
            if (Name("@res,-1", null) != "App" || Name("  ", "Teams ") != "Teams" || Name("Game", "x") != "Game")
                throw new Exception("Mixer names fall back to the program description.");
            if (!SameApps(apps, Arrange(entries, describe)) || SameApps(apps, apps.Take(2).ToList()))
                throw new Exception("The mixer must notice when its app list changes.");
            // The real sessions, read only.
            using (var live = Read())
                if (live.Apps.Any(a => String.IsNullOrEmpty(a.Name) || a.Volume < 0 || a.Volume > 100))
                    throw new Exception("Audio sessions must read with names and volumes in range.");
        }
    }

    internal sealed partial class ControlCenter
    {
        sealed class MixerRow { internal AudioSessions.App App; internal Slider Slider; internal Button Mute; internal TextBlock Value; }
        AudioSessions mixer;
        readonly List<MixerRow> mixerRows = new List<MixerRow>();
        DispatcherTimer mixerTimer;
        static readonly Dictionary<string, ImageSource> appIcons = new Dictionary<string, ImageSource>(StringComparer.OrdinalIgnoreCase);

        void ShowMixer()
        {
            ShowPage("mixer", "Volume mixer", LoadMixer);
            if (mixerTimer == null) {
                mixerTimer = new DispatcherTimer(DispatcherPriority.Background, panel.Dispatcher) { Interval = TimeSpan.FromMilliseconds(1200) };
                mixerTimer.Tick += delegate { if (currentPage == "mixer" && panel.IsVisible) SyncMixer(); else { mixerTimer.Stop(); CloseMixer(); } };
            }
            mixerTimer.Start();
        }
        void CloseMixer()
        {
            if (mixerTimer != null) mixerTimer.Stop();
            if (mixer != null) { mixer.Dispose(); mixer = null; }
            mixerRows.Clear();
        }

        void LoadMixer()
        {
            subBody.Children.Clear();
            mixerRows.Clear();
            if (mixer != null) { mixer.Dispose(); mixer = null; }
            try { mixer = AudioSessions.Read(); }
            catch (Exception e) { PageNote("Windows could not list the apps playing sound. " + e.GetBaseException().Message, null, null); PageFooter("More volume settings", "ms-settings:apps-volume"); return; }
            string output = AudioOutputs.DefaultName();
            if (output != null) PageNote("Apps playing on " + output, null, null);
            foreach (var app in mixer.Apps) MixerLine(app);
            if (mixer.Apps.Count == 0) PageNote("No apps are playing sound right now.", null, null);
            PageFooter("More volume settings", "ms-settings:apps-volume");
        }

        // Picks up apps that start or stop playing and changes made elsewhere, without disturbing a drag.
        void SyncMixer()
        {
            AudioSessions fresh;
            try { fresh = AudioSessions.Read(); } catch (Exception) { return; }
            if (mixer == null || !AudioSessions.SameApps(mixer.Apps, fresh.Apps)) {
                fresh.Dispose();
                if (mixerRows.Any(r => r.Slider.IsMouseCaptureWithin)) return;
                LoadMixer();
                return;
            }
            mixer.Dispose();
            mixer = fresh;
            for (int i = 0; i < mixerRows.Count && i < fresh.Apps.Count; i++) {
                var row = mixerRows[i];
                row.App = fresh.Apps[i];
                if (!row.Slider.IsMouseCaptureWithin) { changing = true; row.Slider.Value = row.App.Volume; changing = false; }
                PaintMute(row);
            }
        }

        static ImageSource AppIcon(string path)
        {
            if (String.IsNullOrEmpty(path)) return null;
            ImageSource icon;
            if (appIcons.TryGetValue(path, out icon)) return icon;
            try {
                using (var extracted = System.Drawing.Icon.ExtractAssociatedIcon(path)) {
                    var bitmap = System.Windows.Interop.Imaging.CreateBitmapSourceFromHIcon(extracted.Handle, Int32Rect.Empty, BitmapSizeOptions.FromEmptyOptions());
                    bitmap.Freeze();
                    icon = bitmap;
                }
            } catch (Exception) { icon = null; }
            appIcons[path] = icon;
            return icon;
        }

        void PaintMute(MixerRow row)
        {
            row.Mute.Content = row.App.Muted ? "\uE74F" : "\uE767";
            row.Mute.ToolTip = (row.App.Muted ? "Unmute " : "Mute ") + row.App.Name;
            AutomationProperties.SetName(row.Mute, (string)row.Mute.ToolTip);
            row.Slider.Opacity = row.App.Muted ? 0.55 : 1;
        }

        void MixerLine(AudioSessions.App app)
        {
            var row = new MixerRow { App = app };
            var line = new DockPanel { Margin = new Thickness(0, 2, 0, 6), Background = Brushes.Transparent };
            FrameworkElement icon;
            var image = app.System ? null : AppIcon(app.Path);
            if (image != null) icon = new Image { Source = image, Width = 24, Height = 24, VerticalAlignment = VerticalAlignment.Center };
            else icon = ControlLook.Glyph(app.System ? "\uE7F5" : "\uE768", 18, panel.Ink);
            icon.Width = 24; icon.Margin = new Thickness(4, 0, 10, 0);
            DockPanel.SetDock(icon, Dock.Left); line.Children.Add(icon);
            row.Mute = look.IconButton("\uE767", "Mute", null, 32, 14);
            row.Mute.Margin = new Thickness(6, 0, 0, 0);
            DockPanel.SetDock(row.Mute, Dock.Right); line.Children.Add(row.Mute);
            var words = new StackPanel { VerticalAlignment = VerticalAlignment.Center };
            var head = new DockPanel();
            row.Value = new TextBlock { Text = app.Volume.ToString(CultureInfo.CurrentCulture), FontSize = 11.5, Foreground = panel.Muted };
            DockPanel.SetDock(row.Value, Dock.Right); head.Children.Add(row.Value);
            head.Children.Add(new TextBlock { Text = app.Name, FontSize = 12.5, Foreground = panel.Ink, TextTrimming = TextTrimming.CharacterEllipsis });
            words.Children.Add(head);
            row.Slider = MakeSlider(app.Volume, app.Name + " volume");
            row.Slider.Height = 24;
            words.Children.Add(row.Slider);
            line.Children.Add(words);
            row.Slider.ValueChanged += delegate {
                int v = IndicatorPanel.Percent(row.Slider.Value);
                row.Value.Text = v.ToString(CultureInfo.CurrentCulture);
                if (changing || mixer == null) return;
                if (!mixer.Set(row.App, v)) panel.Note("Windows did not change " + row.App.Name + "'s volume.");
            };
            row.Mute.Click += delegate {
                if (mixer == null) return;
                if (!mixer.SetMute(row.App, !row.App.Muted)) panel.Note("Windows did not change " + row.App.Name + ".");
                PaintMute(row);
            };
            Wheel(line, row.Slider);
            PaintMute(row);
            mixerRows.Add(row);
            subBody.Children.Add(line);
        }
    }
}
