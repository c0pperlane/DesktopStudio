using System;
using System.Collections.Generic;
using System.IO;
using System.Runtime.InteropServices;
using System.Text;
using System.Web.Script.Serialization;
using Microsoft.Win32;
using Json = System.Collections.Generic.Dictionary<string, object>;

namespace DesktopStudio
{
    internal sealed class GpuInventory
    {
        internal string IntegratedName = "";
        internal string DiscreteName = "";
        internal bool HasDiscrete;
    }

    // Shared GPU compute preference ("igpu" = iGPU Only, "dgpu" = Use dGPU when available).
    // Stored in layout.json ("gpuMode") and mirrored to gpu-mode.json beside layout.json so
    // Runtime.exe, QmlHost.exe / QmlHostCore.exe, and LidFold.exe all follow it live and
    // transfer back to the iGPU automatically if the dGPU is disconnected on battery.
    internal static class GpuSettings
    {
        internal const string Key = "gpuMode";
        internal const string Igpu = "igpu";
        internal const string Dgpu = "dgpu";
        internal const string SidecarName = "gpu-mode.json";

        internal static readonly string[] Modes = { Igpu, Dgpu };
        internal static readonly string[] Labels = { "iGPU Only", "Use dGPU when available" };

        internal const string ControlName = "Compute GPU";
        internal const string Explanation =
            "Runs Desktop Studio and QML compute on your discrete GPU independently while the Windows desktop stays on the iGPU. " +
            "When unplugging the charger or switching Smart iGPU Mode, Desktop Studio releases the dGPU and transfers to the iGPU automatically without closing or breaking processes.";

        internal static string Mode(Json layout)
        {
            string v = layout == null ? "" : Format.S(layout, Key, Igpu);
            return v == Dgpu ? Dgpu : Igpu;
        }

        internal static int ModeIndex(Json layout)
        {
            return Mode(layout) == Dgpu ? 1 : 0;
        }

        internal static void Set(Json layout, string mode)
        {
            if (layout == null) return;
            if (mode == Dgpu) layout[Key] = Dgpu;
            else if (mode == Igpu) layout[Key] = Igpu;
            else throw new FormatException("gpuMode must be igpu or dgpu.");
        }

        internal static void Validate(Json layout)
        {
            if (layout == null || !layout.ContainsKey(Key)) return;
            object raw = layout[Key];
            string s = raw as string;
            if (s == null || (s != Igpu && s != Dgpu))
                throw new FormatException("gpuMode must be igpu or dgpu.");
        }

        internal static string SidecarPathFor(string profilePath)
        {
            if (String.IsNullOrWhiteSpace(profilePath))
                return Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData), "DesktopStudio", SidecarName);
            string dir = Path.GetDirectoryName(Path.GetFullPath(profilePath));
            return Path.Combine(String.IsNullOrEmpty(dir) ? "." : dir, SidecarName);
        }

        internal static string ReadSidecarMode(string profilePath)
        {
            try
            {
                string file = SidecarPathFor(profilePath);
                if (!File.Exists(file)) return Igpu;
                var obj = new JavaScriptSerializer().DeserializeObject(Format.ReadShared(file)) as Json;
                string m = obj == null ? "" : Format.S(obj, Key, Igpu);
                return m == Dgpu ? Dgpu : Igpu;
            }
            catch (Exception)
            {
                return Igpu;
            }
        }

        internal static void SyncSidecar(string profilePath, Json layout, bool testMode)
        {
            string mode = Mode(layout);
            string sidecar = SidecarPathFor(profilePath);
            bool managedPref = false;
            try
            {
                if (File.Exists(sidecar))
                {
                    var prev = new JavaScriptSerializer().DeserializeObject(Format.ReadShared(sidecar)) as Json;
                    if (prev != null) managedPref = Format.B(prev, "managedGpuPref", false);
                }
            }
            catch (Exception) { }

            if (!testMode)
                managedPref = ApplyWindowsGpuPreferences(mode == Dgpu, managedPref);

            try
            {
                string dir = Path.GetDirectoryName(Path.GetFullPath(sidecar));
                if (!String.IsNullOrEmpty(dir)) Directory.CreateDirectory(dir);
                var doc = new Json
                {
                    { Key, mode },
                    { "managedGpuPref", managedPref },
                    { "updatedUtc", DateTime.UtcNow.ToString("o") }
                };
                string json = new JavaScriptSerializer().Serialize(doc) + "\n";
                string tmp = Path.Combine(dir, ".gpu-mode-" + Guid.NewGuid().ToString("N") + ".tmp");
                try
                {
                    File.WriteAllText(tmp, json, new UTF8Encoding(false));
                    if (File.Exists(sidecar)) File.Replace(tmp, sidecar, null);
                    else File.Move(tmp, sidecar);
                }
                finally
                {
                    if (File.Exists(tmp)) File.Delete(tmp);
                }
            }
            catch (Exception) { }
        }

        // Updates HKCU\Software\Microsoft\DirectX\UserGpuPreferences for QmlHostCore.exe and Panels.exe
        // when managed by Desktop Studio, while keeping Studio.exe on power-saving iGPU so OEM GPU
        // mode switchers never close the Studio editor window.
        static bool ApplyWindowsGpuPreferences(bool preferDgpu, bool alreadyManaged)
        {
            try
            {
                string baseDir = AppDomain.CurrentDomain.BaseDirectory;
                string[] computeBins =
                {
                    Path.Combine(baseDir, "qt", "QmlHostCore.exe"),
                    Path.Combine(baseDir, "QmlHostCore.exe"),
                    Path.Combine(baseDir, "Panels.exe")
                };
                string studioBin = Path.Combine(baseDir, "Studio.exe");
                using (var key = Registry.CurrentUser.CreateSubKey(@"Software\Microsoft\DirectX\UserGpuPreferences"))
                {
                    if (key == null) return alreadyManaged;
                    bool wroteAny = alreadyManaged;
                    string desired = preferDgpu ? "GpuPreference=2;" : "GpuPreference=1;";
                    foreach (string exe in computeBins)
                    {
                        if (!File.Exists(exe)) continue;
                        string existing = key.GetValue(exe) as string;
                        // Respect a manual Windows Settings entry unless Desktop Studio wrote it or it matches stock GpuPreference=1;/2;.
                        if (existing == null || alreadyManaged || existing == "GpuPreference=1;" || existing == "GpuPreference=2;")
                        {
                            key.SetValue(exe, desired, RegistryValueKind.String);
                            wroteAny = true;
                        }
                    }
                    if (File.Exists(studioBin) && key.GetValue(studioBin) == null)
                        key.SetValue(studioBin, "GpuPreference=1;", RegistryValueKind.String);
                    return wroteAny;
                }
            }
            catch (Exception)
            {
                return alreadyManaged;
            }
        }

        // ---- Lightweight DXGI 1.6 Hardware Adapter Probe ---------------------------------------

        [StructLayout(LayoutKind.Sequential)]
        struct Luid
        {
            public uint LowPart;
            public int HighPart;
            public bool Same(Luid other) { return LowPart == other.LowPart && HighPart == other.HighPart; }
        }

        [StructLayout(LayoutKind.Sequential, CharSet = CharSet.Unicode)]
        struct DxgiAdapterDesc1
        {
            [MarshalAs(UnmanagedType.ByValTStr, SizeConst = 128)]
            public string Description;
            public uint VendorId;
            public uint DeviceId;
            public uint SubSysId;
            public uint Revision;
            public IntPtr DedicatedVideoMemory;
            public IntPtr DedicatedSystemMemory;
            public IntPtr SharedSystemMemory;
            public Luid AdapterLuid;
            public uint Flags;
        }

        [DllImport("dxgi.dll", ExactSpelling = true)]
        static extern int CreateDXGIFactory1(ref Guid riid, out IntPtr factory);

        [UnmanagedFunctionPointer(CallingConvention.StdCall)]
        delegate int EnumAdapters1Delegate(IntPtr self, uint index, out IntPtr adapter);

        [UnmanagedFunctionPointer(CallingConvention.StdCall)]
        delegate int EnumAdapterByGpuPreferenceDelegate(IntPtr self, uint index, int preference, ref Guid riid, out IntPtr adapter);

        [UnmanagedFunctionPointer(CallingConvention.StdCall)]
        delegate int GetDesc1Delegate(IntPtr self, out DxgiAdapterDesc1 desc);

        const uint DxgiAdapterFlagSoftware = 2;
        const int DxgiGpuPreferenceMinimumPower = 1;
        const int DxgiGpuPreferenceHighPerformance = 2;

        static GpuInventory cachedInventory;
        static DateTime cachedInventoryAt = DateTime.MinValue;

        internal static GpuInventory ProbeAdapters(bool forceRefresh = false)
        {
            if (!forceRefresh && cachedInventory != null && (DateTime.UtcNow - cachedInventoryAt).TotalSeconds < 2.5)
                return cachedInventory;

            var result = new GpuInventory();
            IntPtr factory = IntPtr.Zero;
            try
            {
                Guid iidFactory6 = new Guid("c1b6694f-ff09-44a9-b03c-77900a0a1d17");
                Guid iidFactory1 = new Guid("770aae78-f26f-4dba-a829-253c83d1b387");
                Guid iidAdapter1 = new Guid("29038f61-3839-4626-91fd-086879011a05");
                bool hasF6 = CreateDXGIFactory1(ref iidFactory6, out factory) >= 0 && factory != IntPtr.Zero;
                if (!hasF6 && (CreateDXGIFactory1(ref iidFactory1, out factory) < 0 || factory == IntPtr.Zero))
                    return result;

                IntPtr vtbl = Marshal.ReadIntPtr(factory);
                Luid minLuid = new Luid();
                bool haveMin = false;

                if (hasF6)
                {
                    // IDXGIFactory6::EnumAdapterByGpuPreference is slot 29:
                    // IUnknown(3) + IDXGIObject(4) + IDXGIFactory(5) + IDXGIFactory1(2) + IDXGIFactory2(11) +
                    // IDXGIFactory3(1) + IDXGIFactory4(2) + IDXGIFactory5(1) = 29.
                    var enumByPref = (EnumAdapterByGpuPreferenceDelegate)Marshal.GetDelegateForFunctionPointer(
                        Marshal.ReadIntPtr(vtbl, 29 * IntPtr.Size), typeof(EnumAdapterByGpuPreferenceDelegate));

                    DxgiAdapterDesc1 minDesc;
                    if (TryReadPreferred(factory, enumByPref, ref iidAdapter1, DxgiGpuPreferenceMinimumPower, out minDesc))
                    {
                        result.IntegratedName = (minDesc.Description ?? "").Trim();
                        minLuid = minDesc.AdapterLuid;
                        haveMin = true;
                    }

                    DxgiAdapterDesc1 highDesc;
                    if (TryReadPreferred(factory, enumByPref, ref iidAdapter1, DxgiGpuPreferenceHighPerformance, out highDesc))
                    {
                        if (!haveMin || !highDesc.AdapterLuid.Same(minLuid))
                        {
                            result.DiscreteName = (highDesc.Description ?? "").Trim();
                            result.HasDiscrete = result.DiscreteName.Length > 0;
                        }
                    }
                }

                // Also scan EnumAdapters1 (slot 12 on IDXGIFactory1) in case a second hardware GPU is present
                // or IDXGIFactory6 wasn't available.
                var enumAdapters1 = (EnumAdapters1Delegate)Marshal.GetDelegateForFunctionPointer(
                    Marshal.ReadIntPtr(vtbl, 12 * IntPtr.Size), typeof(EnumAdapters1Delegate));
                for (uint i = 0; i < 16; i++)
                {
                    IntPtr adapter;
                    if (enumAdapters1(factory, i, out adapter) < 0 || adapter == IntPtr.Zero) break;
                    try
                    {
                        DxgiAdapterDesc1 d;
                        if (TryGetDesc1(adapter, out d) && (d.Flags & DxgiAdapterFlagSoftware) == 0)
                        {
                            string name = (d.Description ?? "").Trim();
                            if (!haveMin)
                            {
                                result.IntegratedName = name;
                                minLuid = d.AdapterLuid;
                                haveMin = true;
                            }
                            else if (!result.HasDiscrete && !d.AdapterLuid.Same(minLuid))
                            {
                                result.DiscreteName = name;
                                result.HasDiscrete = name.Length > 0;
                            }
                        }
                    }
                    finally
                    {
                        Marshal.Release(adapter);
                    }
                }
            }
            catch (Exception) { }
            finally
            {
                if (factory != IntPtr.Zero) Marshal.Release(factory);
            }

            cachedInventory = result;
            cachedInventoryAt = DateTime.UtcNow;
            return result;
        }

        static bool TryReadPreferred(IntPtr factory, EnumAdapterByGpuPreferenceDelegate fn, ref Guid iidAdapter1, int pref, out DxgiAdapterDesc1 desc)
        {
            desc = new DxgiAdapterDesc1();
            IntPtr adapter;
            if (fn(factory, 0, pref, ref iidAdapter1, out adapter) < 0 || adapter == IntPtr.Zero) return false;
            try
            {
                return TryGetDesc1(adapter, out desc) && (desc.Flags & DxgiAdapterFlagSoftware) == 0;
            }
            finally
            {
                Marshal.Release(adapter);
            }
        }

        static bool TryGetDesc1(IntPtr adapter, out DxgiAdapterDesc1 desc)
        {
            // IDXGIAdapter1::GetDesc1 is slot 10: IUnknown(3) + IDXGIObject(4) + IDXGIAdapter(3) = 10.
            IntPtr vtbl = Marshal.ReadIntPtr(adapter);
            var getDesc1 = (GetDesc1Delegate)Marshal.GetDelegateForFunctionPointer(
                Marshal.ReadIntPtr(vtbl, 10 * IntPtr.Size), typeof(GetDesc1Delegate));
            return getDesc1(adapter, out desc) >= 0;
        }

        internal static string StatusSummary(Json layout, Json perfSnapshot)
        {
            string mode = Mode(layout);
            var inv = ProbeAdapters();
            var parts = new List<string>();
            if (inv.IntegratedName.Length > 0)
                parts.Add("iGPU: " + inv.IntegratedName);
            if (inv.HasDiscrete)
                parts.Add("dGPU: " + inv.DiscreteName + " (connected)");
            else if (inv.IntegratedName.Length > 0)
                parts.Add(mode == Dgpu ? "dGPU: not connected — running on iGPU until available" : "dGPU: none / powered off");

            if (perfSnapshot != null && Format.B(perfSnapshot, "running", false))
            {
                string active = Format.S(perfSnapshot, "gpuAdapter");
                if (active.Length > 0)
                {
                    int resets = Format.N(perfSnapshot, "gpuResets", 0);
                    parts.Add("Active runtime GPU: " + active + (resets > 0 ? " (" + resets + (resets == 1 ? " handoff)" : " handoffs)") : ""));
                }
            }
            return parts.Count > 0 ? String.Join(" · ", parts) : "Selects whether Desktop Studio renders on the integrated GPU or discrete GPU.";
        }
    }
}
