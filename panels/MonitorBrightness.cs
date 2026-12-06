using System;
using System.Collections.Generic;
using System.Linq;
using System.Runtime.InteropServices;
using System.Threading;
using System.Threading.Tasks;

namespace DesktopStudio.Panels
{
    // The DDC/CI calls, behind an interface so the write logic can be tested without touching a monitor.
    internal interface IDdc
    {
        bool GetBrightness(IntPtr monitor, out uint minimum, out uint current, out uint maximum);
        bool SetBrightness(IntPtr monitor, uint value);
        bool GetVcp(IntPtr monitor, byte code, out uint current, out uint maximum);
        bool SetVcp(IntPtr monitor, byte code, uint value);
        void Pause(int milliseconds);
    }

    internal sealed class Dxva2Ddc : IDdc
    {
        [DllImport("dxva2.dll")] static extern bool GetMonitorBrightness(IntPtr monitor, out uint minimum, out uint current, out uint maximum);
        [DllImport("dxva2.dll")] static extern bool SetMonitorBrightness(IntPtr monitor, uint value);
        [DllImport("dxva2.dll")] static extern bool GetVCPFeatureAndVCPFeatureReply(IntPtr monitor, byte code, IntPtr type, out uint current, out uint maximum);
        [DllImport("dxva2.dll")] static extern bool SetVCPFeature(IntPtr monitor, byte code, uint value);
        public bool GetBrightness(IntPtr m, out uint a, out uint b, out uint c) { return GetMonitorBrightness(m, out a, out b, out c); }
        public bool SetBrightness(IntPtr m, uint v) { return SetMonitorBrightness(m, v); }
        public bool GetVcp(IntPtr m, byte code, out uint current, out uint maximum) { return GetVCPFeatureAndVCPFeatureReply(m, code, IntPtr.Zero, out current, out maximum); }
        public bool SetVcp(IntPtr m, byte code, uint v) { return SetVCPFeature(m, code, v); }
        public void Pause(int ms) { Thread.Sleep(ms); }
    }

    // Brightness for every connected display: built-in panels through Windows' WMI brightness
    // interface, external monitors through DDC/CI (the VESA monitor control channel most desktop
    // monitors support over HDMI, DisplayPort and USB-C).
    //
    // DDC/CI is slow and monitors differ. Writes for one monitor go out one at a time with a pause
    // between commands, always the latest requested value. Each write is read back. Monitors that
    // ignore the high-level brightness call (several Acer models, for example) get the raw MCCS
    // luminance code (VCP 0x10), and a stale handle after sleep or an input switch is re-acquired.
    internal sealed class MonitorBrightness : IDisposable
    {
        internal const byte Luminance = 0x10;
        internal sealed class Display
        {
            internal string Name, Device;
            internal string Model;                   // the monitor's own name ("Acer XV272U"), for captions
            internal int Percent;
            internal BrightnessDisplay Wmi;          // built-in panel
            internal IntPtr Physical;                // DDC/CI monitor handle
            internal uint Minimum, Maximum;
            internal Rect Bounds;
            internal bool Primary;
            // The write queue: the latest wanted value and whether a writer is running.
            internal readonly object Gate = new object();
            internal int Wanted = -1;
            internal bool Writing;
        }
        internal struct Rect { public int Left, Top, Right, Bottom; }

        [StructLayout(LayoutKind.Sequential, CharSet = CharSet.Unicode)]
        struct PhysicalMonitor
        {
            public IntPtr Handle;
            [MarshalAs(UnmanagedType.ByValTStr, SizeConst = 128)] public string Description;
        }
        [StructLayout(LayoutKind.Sequential, CharSet = CharSet.Unicode)]
        struct MonitorInfo
        {
            public int Size; public Rect Monitor, Work; public uint Flags;
            [MarshalAs(UnmanagedType.ByValTStr, SizeConst = 32)] public string Device;
        }
        delegate bool MonitorProc(IntPtr monitor, IntPtr dc, ref Rect area, IntPtr data);
        [DllImport("user32.dll")] static extern bool EnumDisplayMonitors(IntPtr dc, IntPtr clip, MonitorProc proc, IntPtr data);
        [DllImport("user32.dll", CharSet = CharSet.Unicode)] static extern bool GetMonitorInfo(IntPtr monitor, ref MonitorInfo info);
        [DllImport("dxva2.dll")] static extern bool GetNumberOfPhysicalMonitorsFromHMONITOR(IntPtr monitor, out uint count);
        [DllImport("dxva2.dll")] static extern bool GetPhysicalMonitorsFromHMONITOR(IntPtr monitor, uint count, [Out] PhysicalMonitor[] monitors);
        [DllImport("dxva2.dll")] static extern bool DestroyPhysicalMonitor(IntPtr monitor);

        // Display configuration: the monitor's own model name ("Acer XV272U") for each GDI device.
        [StructLayout(LayoutKind.Sequential)] struct Luid { public uint Low; public int High; }
        [StructLayout(LayoutKind.Sequential)] struct PathSource { public Luid Adapter; public uint Id, ModeIndex, Status; }
        [StructLayout(LayoutKind.Sequential)] struct PathTarget
        {
            public Luid Adapter; public uint Id, ModeIndex; public int Technology, Rotation, Scaling;
            public uint RefreshNumerator, RefreshDenominator; public int ScanLine, Available; public uint Status;
        }
        [StructLayout(LayoutKind.Sequential)] struct PathInfo { public PathSource Source; public PathTarget Target; public uint Flags; }
        [StructLayout(LayoutKind.Sequential, Size = 64)] struct ModeInfo { public uint Type, Id; public Luid Adapter; }
        [StructLayout(LayoutKind.Sequential)] struct InfoHeader { public int Type; public int Size; public Luid Adapter; public uint Id; }
        [StructLayout(LayoutKind.Sequential, CharSet = CharSet.Unicode)] struct SourceName
        {
            public InfoHeader Header;
            [MarshalAs(UnmanagedType.ByValTStr, SizeConst = 32)] public string GdiName;
        }
        [StructLayout(LayoutKind.Sequential, CharSet = CharSet.Unicode)] struct TargetName
        {
            public InfoHeader Header; public uint Flags; public int Technology; public ushort Manufacturer, Product; public uint Connector;
            [MarshalAs(UnmanagedType.ByValTStr, SizeConst = 64)] public string FriendlyName;
            [MarshalAs(UnmanagedType.ByValTStr, SizeConst = 128)] public string DevicePath;
        }
        [DllImport("user32.dll")] static extern int GetDisplayConfigBufferSizes(uint flags, out uint paths, out uint modes);
        [DllImport("user32.dll")] static extern int QueryDisplayConfig(uint flags, ref uint pathCount, [Out] PathInfo[] paths, ref uint modeCount, [Out] ModeInfo[] modes, IntPtr topology);
        [DllImport("user32.dll")] static extern int DisplayConfigGetDeviceInfo(ref SourceName request);
        [DllImport("user32.dll")] static extern int DisplayConfigGetDeviceInfo(ref TargetName request);

        internal static Dictionary<string, string> FriendlyNames()
        {
            var names = new Dictionary<string, string>(StringComparer.OrdinalIgnoreCase);
            try {
                uint pathCount, modeCount;
                if (GetDisplayConfigBufferSizes(2, out pathCount, out modeCount) != 0) return names;
                var paths = new PathInfo[pathCount]; var modes = new ModeInfo[modeCount];
                if (QueryDisplayConfig(2, ref pathCount, paths, ref modeCount, modes, IntPtr.Zero) != 0) return names;
                for (int i = 0; i < pathCount; i++) {
                    var source = new SourceName { Header = new InfoHeader { Type = 1, Size = Marshal.SizeOf(typeof(SourceName)), Adapter = paths[i].Source.Adapter, Id = paths[i].Source.Id } };
                    var target = new TargetName { Header = new InfoHeader { Type = 2, Size = Marshal.SizeOf(typeof(TargetName)), Adapter = paths[i].Target.Adapter, Id = paths[i].Target.Id } };
                    if (DisplayConfigGetDeviceInfo(ref source) == 0 && DisplayConfigGetDeviceInfo(ref target) == 0 &&
                        !String.IsNullOrWhiteSpace(target.FriendlyName))
                        names[source.GdiName] = target.FriendlyName.Trim();
                }
            } catch (Exception) { }
            return names;
        }

        readonly List<IntPtr> owned = new List<IntPtr>();
        internal readonly List<Display> Displays = new List<Display>();
        internal IDdc Ddc = new Dxva2Ddc();
        internal Action<Display, string> Problem;   // a write that failed or was ignored
        volatile bool disposed;

        // Reads every display. Built-in panels first, then external monitors from left to right.
        internal static MonitorBrightness Read()
        {
            var result = new MonitorBrightness();
            List<BrightnessDisplay> wmi;
            try { wmi = IndicatorBrightness.Read(); } catch (Exception) { wmi = new List<BrightnessDisplay>(); }
            foreach (var display in wmi) {
                string builtIn = wmi.Count == 1 ? "Built-in display" : "Built-in display " + (result.Displays.Count + 1);
                result.Displays.Add(new Display { Name = builtIn, Model = builtIn, Percent = display.Value, Wmi = display, Primary = true });
            }
            var monitors = new List<KeyValuePair<IntPtr, MonitorInfo>>();
            EnumDisplayMonitors(IntPtr.Zero, IntPtr.Zero, (IntPtr monitor, IntPtr dc, ref Rect area, IntPtr data) => {
                var info = new MonitorInfo { Size = Marshal.SizeOf(typeof(MonitorInfo)) };
                if (GetMonitorInfo(monitor, ref info)) monitors.Add(new KeyValuePair<IntPtr, MonitorInfo>(monitor, info));
                return true;
            }, IntPtr.Zero);
            var friendly = FriendlyNames();
            int external = 0;
            foreach (var entry in monitors.OrderBy(m => m.Value.Monitor.Left).ThenBy(m => m.Value.Monitor.Top))
            {
                uint count;
                if (!GetNumberOfPhysicalMonitorsFromHMONITOR(entry.Key, out count) || count == 0 || count > 8) continue;
                var physical = new PhysicalMonitor[count];
                if (!GetPhysicalMonitorsFromHMONITOR(entry.Key, count, physical)) continue;
                foreach (var p in physical)
                {
                    uint minimum, current, maximum;
                    // Panels without DDC/CI (built-in screens, monitors with it switched off) fail here.
                    if (!result.Ddc.GetBrightness(p.Handle, out minimum, out current, out maximum) || maximum <= minimum)
                    {
                        DestroyPhysicalMonitor(p.Handle);
                        continue;
                    }
                    result.owned.Add(p.Handle);
                    var bounds = entry.Value.Monitor;
                    external++;
                    string model;
                    if (!friendly.TryGetValue(entry.Value.Device ?? "", out model)) {
                        string description = (p.Description ?? "").Trim();
                        bool generic = description.Length == 0 || description.IndexOf("Generic", StringComparison.OrdinalIgnoreCase) >= 0 ||
                                       description.IndexOf("PnP", StringComparison.OrdinalIgnoreCase) >= 0;
                        model = generic ? "Monitor " + external : description;
                    }
                    result.Displays.Add(new Display {
                        Name = model + " · " + (bounds.Right - bounds.Left) + "×" + (bounds.Bottom - bounds.Top), Model = model,
                        Device = entry.Value.Device,
                        Percent = (int)Math.Round(100.0 * (current - minimum) / (maximum - minimum)),
                        Physical = p.Handle, Minimum = minimum, Maximum = maximum, Bounds = bounds,
                        Primary = (entry.Value.Flags & 1) != 0 });
                }
            }
            return result;
        }

        internal static uint Raw(Display d, int percent)
        {
            return d.Minimum + (uint)Math.Round((d.Maximum - d.Minimum) * Math.Max(0, Math.Min(100, percent)) / 100.0);
        }

        // Asks for a brightness; returns at once. The display's writer sends the latest value.
        internal void Request(Display display, int percent)
        {
            percent = Math.Max(0, Math.Min(100, percent));
            lock (display.Gate)
            {
                display.Wanted = percent;
                if (display.Writing) return;
                display.Writing = true;
            }
            Task.Run(() => Drain(display));
        }

        internal void Drain(Display display)
        {
            while (!disposed)
            {
                int value;
                lock (display.Gate)
                {
                    if (display.Wanted < 0) { display.Writing = false; return; }
                    value = display.Wanted; display.Wanted = -1;
                }
                string problem = null;
                try { problem = Write(display, value); }
                catch (Exception e) { problem = e.GetBaseException().Message; }
                if (problem != null && Problem != null) Problem(display, problem);
                // Many monitors drop a DDC command that follows another too closely.
                if (display.Wmi == null) Ddc.Pause(60);
            }
            lock (display.Gate) display.Writing = false;
        }

        // Sends one value and checks it took. Returns null on success, else what to tell the user.
        internal string Write(Display display, int percent)
        {
            if (display.Wmi != null) { IndicatorBrightness.Set(display.Wmi, percent); display.Wmi.Value = percent; display.Percent = percent; return null; }
            if (display.Physical == IntPtr.Zero) return null;
            uint raw = Raw(display, percent);
            Func<bool> landed = () => {
                Ddc.Pause(110);
                uint current, maximum;
                return Ddc.GetVcp(display.Physical, Luminance, out current, out maximum) && Math.Abs((long)current - raw) <= 1;
            };
            bool sent = Ddc.SetBrightness(display.Physical, raw);
            if (sent && landed()) { display.Percent = percent; return null; }
            // The raw MCCS luminance code, which some monitors accept when the high-level call is ignored.
            for (int attempt = 0; attempt < 2; attempt++)
            {
                if (attempt > 0) Ddc.Pause(140);
                if (Ddc.SetVcp(display.Physical, Luminance, raw)) { sent = true; if (landed()) { display.Percent = percent; return null; } }
            }
            if (!sent && Reacquire(display) && Ddc.SetVcp(display.Physical, Luminance, raw) && landed()) { display.Percent = percent; return null; }
            return sent ? display.Name + " ignored the change. Its own menu may lock brightness (eco, HDR or dynamic contrast modes)."
                        : display.Name + " stopped answering. Reopen the panel after switching inputs or waking it.";
        }

        // After sleep or an input switch the old handle stops answering; find the same monitor again.
        bool Reacquire(Display display)
        {
            if (!(Ddc is Dxva2Ddc) || String.IsNullOrEmpty(display.Device)) return false;
            try {
                using (var fresh = Read())
                {
                    var match = fresh.Displays.FirstOrDefault(d => d.Physical != IntPtr.Zero && String.Equals(d.Device, display.Device, StringComparison.OrdinalIgnoreCase));
                    if (match == null) return false;
                    lock (owned) { owned.Remove(display.Physical); DestroyPhysicalMonitor(display.Physical); }
                    display.Physical = match.Physical; display.Minimum = match.Minimum; display.Maximum = match.Maximum;
                    lock (fresh.owned) fresh.owned.Remove(match.Physical);
                    lock (owned) owned.Add(match.Physical);
                    return true;
                }
            } catch (Exception) { return false; }
        }

        internal static void Set(Display display, int percent)
        {
            using (var single = new MonitorBrightness())
            {
                var problem = single.Write(display, percent);
                if (problem != null) throw new InvalidOperationException(problem);
            }
        }

        public void Dispose()
        {
            disposed = true;
            lock (owned) { foreach (var handle in owned) DestroyPhysicalMonitor(handle); owned.Clear(); }
        }

        // A monitor that ignores SetMonitorBrightness but follows VCP 0x10, and one that answers nothing.
        sealed class FakeDdc : IDdc
        {
            internal uint Value = 40; internal bool HighLevelWorks, Answers = true; internal int Commands, Pauses;
            internal readonly List<uint> Sent = new List<uint>();
            public bool GetBrightness(IntPtr m, out uint a, out uint b, out uint c) { a = 0; b = Value; c = 100; return Answers; }
            public bool SetBrightness(IntPtr m, uint v) { Commands++; if (!Answers) return false; if (HighLevelWorks) Value = v; return true; }
            public bool GetVcp(IntPtr m, byte code, out uint current, out uint maximum) { current = Value; maximum = 100; return Answers && code == Luminance; }
            public bool SetVcp(IntPtr m, byte code, uint v) { Commands++; if (!Answers) return false; Sent.Add(v); Value = v; return true; }
            public void Pause(int ms) { Pauses++; }
        }
        internal static void Test()
        {
            var fake = new FakeDdc();
            var brightness = new MonitorBrightness { Ddc = fake };
            var acer = new Display { Name = "Acer", Physical = new IntPtr(1), Minimum = 0, Maximum = 100 };
            if (brightness.Write(acer, 75) != null || fake.Value != 75 || acer.Percent != 75)
                throw new Exception("A monitor that ignores the high-level call must get the raw luminance code.");
            fake.HighLevelWorks = true; fake.Sent.Clear();
            if (brightness.Write(acer, 30) != null || fake.Value != 30 || fake.Sent.Count != 0)
                throw new Exception("A monitor that follows the high-level call needs no fallback.");
            var scaled = new Display { Name = "Scaled", Physical = new IntPtr(2), Minimum = 10, Maximum = 60 };
            if (Raw(scaled, 0) != 10 || Raw(scaled, 100) != 60 || Raw(scaled, 50) != 35) throw new Exception("Raw brightness scaling failed.");
            fake.Answers = false;
            var silent = brightness.Write(acer, 80);
            if (silent == null || silent.IndexOf("stopped answering", StringComparison.Ordinal) < 0)
                throw new Exception("A monitor that stops answering must be reported.");
            // Coalescing: many requests while a write is running send only the latest value.
            fake.Answers = true; fake.HighLevelWorks = false; fake.Sent.Clear();
            lock (acer.Gate) { acer.Writing = true; acer.Wanted = -1; }
            for (int v = 1; v <= 9; v++) brightness.Request(acer, v * 10);
            brightness.Drain(acer);
            if (fake.Sent.Count == 0 || fake.Sent.Last() != 90 || fake.Sent.Distinct().Count() != 1 || acer.Writing)
                throw new Exception("Queued brightness requests must coalesce to the latest value.");
        }
    }
}
