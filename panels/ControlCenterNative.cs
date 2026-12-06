using System;
using System.Collections.Generic;
using System.Linq;
using System.Runtime.InteropServices;
using System.Security;
using System.Text;
using System.Threading;

namespace DesktopStudio.Panels
{
    // The WLAN service (wlanapi): personal (WPA2/WPA3) profiles for connecting when the Wi-Fi API
    // refuses, and the network list when the Wi-Fi API lists nothing. A key lives only in the
    // Windows profile it creates; nothing is logged or stored elsewhere.
    internal static class WlanProfiles
    {
        static string Escape(string value)
        {
            return SecurityElement.Escape(value ?? "");
        }
        internal static string Hex(string ssid)
        {
            var bytes = Encoding.UTF8.GetBytes(ssid ?? "");
            var hex = new StringBuilder(bytes.Length * 2);
            foreach (var b in bytes) hex.Append(b.ToString("X2"));
            return hex.ToString();
        }
        internal static string Xml(string ssid, string key, string authentication, bool automatic)
        {
            bool open = String.IsNullOrEmpty(key);
            var xml = new StringBuilder();
            xml.Append("<?xml version=\"1.0\"?>\r\n<WLANProfile xmlns=\"http://www.microsoft.com/networking/WLAN/profile/v1\">");
            xml.Append("<name>").Append(Escape(ssid)).Append("</name>");
            // The SSID's exact bytes go in hex, so names with non-ASCII characters match the network.
            xml.Append("<SSIDConfig><SSID><hex>").Append(Hex(ssid)).Append("</hex><name>").Append(Escape(ssid)).Append("</name></SSID></SSIDConfig>");
            xml.Append("<connectionType>ESS</connectionType><connectionMode>").Append(automatic ? "auto" : "manual").Append("</connectionMode>");
            xml.Append("<MSM><security><authEncryption><authentication>").Append(open ? "open" : authentication)
               .Append("</authentication><encryption>").Append(open ? "none" : "AES").Append("</encryption><useOneX>false</useOneX></authEncryption>");
            if (!open)
                xml.Append("<sharedKey><keyType>passPhrase</keyType><protected>false</protected><keyMaterial>").Append(Escape(key)).Append("</keyMaterial></sharedKey>");
            xml.Append("</security></MSM></WLANProfile>");
            return xml.ToString();
        }
        // A WPA passphrase is 8 to 63 characters (or 64 hex digits); say so before Windows rejects it.
        internal static string KeyProblem(string key)
        {
            if (String.IsNullOrEmpty(key)) return "Enter the network security key.";
            bool hex = key.Length == 64 && key.All(Uri.IsHexDigit);
            if (!hex && (key.Length < 8 || key.Length > 63)) return "The security key must be 8 to 63 characters.";
            return null;
        }

        [DllImport("wlanapi.dll")] internal static extern int WlanOpenHandle(uint version, IntPtr reserved, out uint negotiated, out IntPtr handle);
        [DllImport("wlanapi.dll")] internal static extern int WlanCloseHandle(IntPtr handle, IntPtr reserved);
        [DllImport("wlanapi.dll")] static extern int WlanEnumInterfaces(IntPtr handle, IntPtr reserved, out IntPtr list);
        [DllImport("wlanapi.dll")] internal static extern void WlanFreeMemory(IntPtr memory);
        [DllImport("wlanapi.dll", CharSet = CharSet.Unicode)]
        static extern int WlanSetProfile(IntPtr handle, ref Guid iface, uint flags, string xml, string security, bool overwrite, IntPtr reserved, out uint reason);
        [StructLayout(LayoutKind.Sequential, CharSet = CharSet.Unicode)]
        struct ConnectionParameters { public int Mode; public string Profile; public IntPtr Ssid, Bssids; public int BssType; public uint Flags; }
        [DllImport("wlanapi.dll")] static extern int WlanConnect(IntPtr handle, ref Guid iface, ref ConnectionParameters parameters, IntPtr reserved);
        [DllImport("wlanapi.dll")] static extern int WlanDisconnect(IntPtr handle, ref Guid iface, IntPtr reserved);

        // The first wireless interface. Returns false (with what to tell the user) when there is none.
        internal static bool FirstInterface(IntPtr handle, out Guid iface, out string message)
        {
            iface = Guid.Empty; message = "Windows couldn't reach the WLAN service.";
            IntPtr list;
            if (WlanEnumInterfaces(handle, IntPtr.Zero, out list) != 0) return false;
            try {
                if (Marshal.ReadInt32(list) == 0) { message = "No Wi-Fi adapter was found."; return false; }
                var bytes = new byte[16];
                Marshal.Copy(IntPtr.Add(list, 8), bytes, 0, 16);
                iface = new Guid(bytes);
                message = null;
                return true;
            } finally { WlanFreeMemory(list); }
        }

        // Connects with a saved profile, or creates a personal profile for the network first.
        internal static bool TryConnect(string ssid, string key, string authentication, bool automatic, string savedProfile, out string message)
        {
            message = "Windows couldn't connect to this network.";
            IntPtr handle; uint version;
            if (WlanOpenHandle(2, IntPtr.Zero, out version, out handle) != 0) { message = "Windows couldn't reach the WLAN service."; return false; }
            try {
                Guid iface;
                if (!FirstInterface(handle, out iface, out message)) return false;
                string profile = savedProfile;
                if (String.IsNullOrEmpty(profile)) {
                    if (authentication == null) { message = "This network needs sign-in details. Connect to it in Wi-Fi settings."; return false; }
                    uint reason;
                    if (WlanSetProfile(handle, ref iface, 0, Xml(ssid, key, authentication, automatic), null, true, IntPtr.Zero, out reason) != 0) {
                        message = "Windows didn't accept the network settings."; return false;
                    }
                    profile = ssid;
                }
                var parameters = new ConnectionParameters { Mode = 0, Profile = profile, BssType = 1 };
                int result = WlanConnect(handle, ref iface, ref parameters, IntPtr.Zero);
                if (result != 0) { message = result == 5 ? "Windows didn't allow connecting to this network." : "Windows couldn't connect to this network."; return false; }
                message = null;
                return true;
            } finally { WlanCloseHandle(handle, IntPtr.Zero); }
        }
        [DllImport("wlanapi.dll", CharSet = CharSet.Unicode)] static extern int WlanDeleteProfile(IntPtr handle, ref Guid iface, string name, IntPtr reserved);
        // Removes a profile this panel just created when its key turned out to be wrong.
        internal static void Forget(string profile)
        {
            IntPtr handle; uint version;
            if (WlanOpenHandle(2, IntPtr.Zero, out version, out handle) != 0) return;
            try {
                Guid iface; string message;
                if (FirstInterface(handle, out iface, out message)) WlanDeleteProfile(handle, ref iface, profile, IntPtr.Zero);
            } finally { WlanCloseHandle(handle, IntPtr.Zero); }
        }
        internal static bool Disconnect(out string message)
        {
            message = "Windows couldn't disconnect.";
            IntPtr handle; uint version;
            if (WlanOpenHandle(2, IntPtr.Zero, out version, out handle) != 0) return false;
            try {
                Guid iface;
                if (!FirstInterface(handle, out iface, out message)) return false;
                if (WlanDisconnect(handle, ref iface, IntPtr.Zero) != 0) { message = "Windows couldn't disconnect."; return false; }
                message = null;
                return true;
            } finally { WlanCloseHandle(handle, IntPtr.Zero); }
        }

        internal static void Test()
        {
            var xml = Xml("Café & <Home> \"5G\" 'x'", "p&ss<w>rd\"'", "WPA2PSK", true);
            var doc = new System.Xml.XmlDocument();
            doc.LoadXml(xml);
            var ns = new System.Xml.XmlNamespaceManager(doc.NameTable);
            ns.AddNamespace("w", "http://www.microsoft.com/networking/WLAN/profile/v1");
            if (doc.SelectSingleNode("//w:SSIDConfig/w:SSID/w:name", ns).InnerText != "Café & <Home> \"5G\" 'x'" ||
                doc.SelectSingleNode("//w:keyMaterial", ns).InnerText != "p&ss<w>rd\"'" ||
                doc.SelectSingleNode("//w:SSID/w:hex", ns).InnerText != Hex("Café & <Home> \"5G\" 'x'") ||
                !doc.SelectSingleNode("//w:SSID/w:hex", ns).InnerText.StartsWith("436166C3A9", StringComparison.Ordinal) ||
                doc.SelectSingleNode("//w:connectionMode", ns).InnerText != "auto" ||
                doc.SelectSingleNode("//w:authentication", ns).InnerText != "WPA2PSK")
                throw new Exception("The WLAN profile must escape the name and key and hex-encode the SSID.");
            var open = new System.Xml.XmlDocument();
            open.LoadXml(Xml("Cafe", null, "WPA2PSK", false));
            var openNs = new System.Xml.XmlNamespaceManager(open.NameTable);
            openNs.AddNamespace("w", "http://www.microsoft.com/networking/WLAN/profile/v1");
            if (open.SelectSingleNode("//w:sharedKey", openNs) != null || open.SelectSingleNode("//w:authentication", openNs).InnerText != "open" ||
                open.SelectSingleNode("//w:connectionMode", openNs).InnerText != "manual")
                throw new Exception("An open network profile has no key.");
            if (KeyProblem("") == null || KeyProblem("short") == null || KeyProblem(new string('k', 64)) == null || KeyProblem("long enough") != null ||
                KeyProblem("0123456789abcdef0123456789abcdef0123456789abcdef0123456789ABCDEF") != null)
                throw new Exception("WPA keys must be 8 to 63 characters or 64 hex digits.");
            WlanNetworks.Test();
        }
    }

    // The WLAN service's own list of nearby networks (WlanGetAvailableNetworkList). The control
    // center uses it when the Wi-Fi API is denied or lists nothing.
    internal static class WlanNetworks
    {
        internal const int HeaderSize = 8, ItemSize = 628;
        internal sealed class Network
        {
            internal string Ssid, Profile, Authentication;
            internal int Quality, Algorithm;
            internal bool Secured, Connected, Saved, Connectable;
            internal int Bars { get { return WlanNetworks.Bars(Quality); } }
        }
        internal sealed class Result
        {
            internal readonly List<Network> Networks = new List<Network>();
            internal string Problem;
            internal bool Denied;
        }

        [DllImport("wlanapi.dll")] static extern int WlanGetAvailableNetworkList(IntPtr handle, ref Guid iface, uint flags, IntPtr reserved, out IntPtr list);
        [DllImport("wlanapi.dll")] static extern int WlanScan(IntPtr handle, ref Guid iface, IntPtr ssid, IntPtr ie, IntPtr reserved);

        // Signal quality (0-100, linear in dBm) to Windows' four bars.
        internal static int Bars(int quality)
        {
            return quality >= 75 ? 4 : quality >= 50 ? 3 : quality >= 25 ? 2 : 1;
        }
        // The profile authentication for a network's default algorithm; null when the network needs
        // more than a key (enterprise sign-in), which only Settings can set up.
        internal static string ProfileAuthentication(int algorithm, bool secured)
        {
            if (!secured || algorithm == 1) return "open";
            if (algorithm == 4) return "WPAPSK";
            if (algorithm == 7) return "WPA2PSK";
            if (algorithm == 9) return "WPA3SAE";
            return null;
        }
        // SSIDs are bytes; nearly all are UTF-8, older routers may use a legacy code page.
        internal static string Decode(byte[] bytes, int offset, int length)
        {
            if (length <= 0) return "";
            try { return new UTF8Encoding(false, true).GetString(bytes, offset, length); }
            catch (ArgumentException) { return Encoding.GetEncoding(1252).GetString(bytes, offset, length); }
        }

        // Parses a WLAN_AVAILABLE_NETWORK_LIST. Windows lists a network once per saved profile and
        // once without; those merge into one entry with the strongest signal.
        internal static List<Network> Parse(byte[] buffer)
        {
            var merged = new List<Network>();
            if (buffer == null || buffer.Length < HeaderSize) return merged;
            int count = BitConverter.ToInt32(buffer, 0);
            var byName = new Dictionary<string, Network>(StringComparer.Ordinal);
            for (int i = 0; i < count; i++) {
                int at = HeaderSize + i * ItemSize;
                if (at + ItemSize > buffer.Length) break;
                string profile = Encoding.Unicode.GetString(buffer, at, 512);
                int end = profile.IndexOf('\0');
                if (end >= 0) profile = profile.Substring(0, end);
                int length = Math.Max(0, Math.Min(32, BitConverter.ToInt32(buffer, at + 512)));
                string ssid = Decode(buffer, at + 516, length);
                if (ssid.Length == 0) continue;     // hidden networks have no name to show
                bool connectable = BitConverter.ToInt32(buffer, at + 556) != 0;
                int quality = Math.Max(0, Math.Min(100, BitConverter.ToInt32(buffer, at + 604)));
                bool secured = BitConverter.ToInt32(buffer, at + 608) != 0;
                int algorithm = BitConverter.ToInt32(buffer, at + 612);
                int flags = BitConverter.ToInt32(buffer, at + 620);
                Network network;
                if (!byName.TryGetValue(ssid, out network)) {
                    network = new Network { Ssid = ssid, Algorithm = algorithm };
                    byName[ssid] = network; merged.Add(network);
                }
                network.Quality = Math.Max(network.Quality, quality);
                network.Secured |= secured;
                network.Connectable |= connectable;
                network.Connected |= (flags & 1) != 0;
                if ((flags & 2) != 0 && profile.Length > 0) {
                    network.Saved = true;
                    if (String.IsNullOrEmpty(network.Profile) || (flags & 1) != 0) network.Profile = profile;
                }
                network.Authentication = ProfileAuthentication(network.Algorithm, network.Secured);
            }
            return merged;
        }

        internal static Result List(bool scan)
        {
            var result = new Result();
            IntPtr handle; uint version;
            try {
                if (WlanProfiles.WlanOpenHandle(2, IntPtr.Zero, out version, out handle) != 0) { result.Problem = "Windows couldn't reach the WLAN service."; return result; }
            } catch (DllNotFoundException) { result.Problem = "This PC has no WLAN service."; return result; }
            try {
                Guid iface; string message;
                if (!WlanProfiles.FirstInterface(handle, out iface, out message)) { result.Problem = message; return result; }
                if (scan && WlanScan(handle, ref iface, IntPtr.Zero, IntPtr.Zero, IntPtr.Zero) == 0) Thread.Sleep(1800);
                IntPtr list;
                int code = WlanGetAvailableNetworkList(handle, ref iface, 0, IntPtr.Zero, out list);
                if (code == 5) { result.Denied = true; result.Problem = "Windows shares nearby network names with desktop apps only when location access is allowed."; return result; }
                if (code != 0) { result.Problem = "Windows couldn't list Wi-Fi networks (error " + code + ")."; return result; }
                try {
                    int count = Marshal.ReadInt32(list);
                    var buffer = new byte[HeaderSize + Math.Max(0, count) * ItemSize];
                    Marshal.Copy(list, buffer, 0, buffer.Length);
                    result.Networks.AddRange(Parse(buffer));
                } finally { WlanProfiles.WlanFreeMemory(list); }
            } finally { WlanProfiles.WlanCloseHandle(handle, IntPtr.Zero); }
            return result;
        }

        // Builds one WLAN_AVAILABLE_NETWORK entry the way wlanapi lays it out.
        static void Put(byte[] buffer, int index, string profile, byte[] ssid, int quality, bool secured, int algorithm, int flags)
        {
            int at = HeaderSize + index * ItemSize;
            var name = Encoding.Unicode.GetBytes(profile ?? "");
            Array.Copy(name, 0, buffer, at, Math.Min(510, name.Length));
            BitConverter.GetBytes(ssid.Length).CopyTo(buffer, at + 512);
            Array.Copy(ssid, 0, buffer, at + 516, ssid.Length);
            BitConverter.GetBytes(1).CopyTo(buffer, at + 548);
            BitConverter.GetBytes(1).CopyTo(buffer, at + 556);
            BitConverter.GetBytes(quality).CopyTo(buffer, at + 604);
            BitConverter.GetBytes(secured ? 1 : 0).CopyTo(buffer, at + 608);
            BitConverter.GetBytes(algorithm).CopyTo(buffer, at + 612);
            BitConverter.GetBytes(flags).CopyTo(buffer, at + 620);
        }
        internal static void Test()
        {
            var buffer = new byte[HeaderSize + 5 * ItemSize];
            BitConverter.GetBytes(5).CopyTo(buffer, 0);
            Put(buffer, 0, "", Encoding.UTF8.GetBytes("Home 5G"), 40, true, 7, 0);
            Put(buffer, 1, "Home 5G", Encoding.UTF8.GetBytes("Home 5G"), 82, true, 7, 3);
            Put(buffer, 2, "", new byte[0], 90, true, 7, 0);
            Put(buffer, 3, "", Encoding.UTF8.GetBytes("Café"), 20, false, 1, 0);
            Put(buffer, 4, "", new byte[] { 0x42, 0x61, 0x72, 0xE9 }, 55, true, 9, 0);
            var networks = Parse(buffer);
            if (networks.Count != 3) throw new Exception("WLAN networks must merge per name and skip hidden ones.");
            var home = networks[0];
            if (home.Ssid != "Home 5G" || !home.Connected || !home.Saved || home.Profile != "Home 5G" || home.Quality != 82 || home.Bars != 4 || home.Authentication != "WPA2PSK")
                throw new Exception("A saved, connected network must keep its profile and strongest signal.");
            if (networks[1].Ssid != "Café" || networks[1].Secured || networks[1].Authentication != "open" || networks[1].Bars != 1 || networks[1].Saved)
                throw new Exception("An open network must parse its UTF-8 name.");
            if (networks[2].Ssid != "Baré" || networks[2].Authentication != "WPA3SAE" || networks[2].Bars != 3)
                throw new Exception("A legacy-encoded SSID must still decode.");
            if (ProfileAuthentication(6, true) != null || ProfileAuthentication(4, true) != "WPAPSK" || Bars(0) != 1 || Bars(100) != 4)
                throw new Exception("WLAN security and signal mapping failed.");
            var truncated = new byte[HeaderSize + ItemSize];
            BitConverter.GetBytes(9).CopyTo(truncated, 0);
            if (Parse(truncated).Count != 0 || Parse(null).Count != 0) throw new Exception("A short WLAN list must parse safely.");
        }
    }

    // Connects or disconnects a paired Bluetooth audio device. First the way Windows' own Connect
    // does it: the Bluetooth audio driver's one-shot reconnect/disconnect request on the device's
    // audio endpoints. A device without endpoints falls back to switching its audio services.
    internal static class BluetoothAudio
    {
        static readonly Guid Sink = new Guid("0000110B-0000-1000-8000-00805F9B34FB"), Handsfree = new Guid("0000111E-0000-1000-8000-00805F9B34FB");
        static readonly Guid BtAudioProperties = new Guid("7FA06C40-B8F6-4C7E-8556-E8C33A12E54D");
        [StructLayout(LayoutKind.Sequential, CharSet = CharSet.Unicode)]
        struct DeviceInfo
        {
            public int Size; public ulong Address; public uint ClassOfDevice;
            public int Connected, Remembered, Authenticated;
            [MarshalAs(UnmanagedType.ByValArray, SizeConst = 8)] public ushort[] LastSeen;
            [MarshalAs(UnmanagedType.ByValArray, SizeConst = 8)] public ushort[] LastUsed;
            [MarshalAs(UnmanagedType.ByValTStr, SizeConst = 248)] public string Name;
        }
        [StructLayout(LayoutKind.Sequential)] struct RadioParams { public int Size; }
        [DllImport("bthprops.cpl")] static extern IntPtr BluetoothFindFirstRadio(ref RadioParams p, out IntPtr radio);
        [DllImport("bthprops.cpl")] static extern bool BluetoothFindRadioClose(IntPtr find);
        [DllImport("bthprops.cpl")] static extern int BluetoothGetDeviceInfo(IntPtr radio, ref DeviceInfo info);
        [DllImport("bthprops.cpl")] static extern int BluetoothSetServiceState(IntPtr radio, ref DeviceInfo info, ref Guid service, int flags);
        [DllImport("kernel32.dll")] static extern bool CloseHandle(IntPtr handle);

        [ComImport, Guid("A95664D2-9614-4F35-A746-DE8DB63617E6"), InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
        interface IDeviceEnumerator
        {
            [PreserveSig] int EnumAudioEndpoints(int flow, uint state, out IDeviceCollection devices);
            [PreserveSig] int GetDefaultAudioEndpoint(int flow, int role, out IDevice device);
            [PreserveSig] int GetDevice([MarshalAs(UnmanagedType.LPWStr)] string id, out IDevice device);
        }
        [ComImport, Guid("0BD7A1BE-7A1A-44DB-8397-CC5392387B5E"), InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
        interface IDeviceCollection
        {
            [PreserveSig] int GetCount(out uint count);
            [PreserveSig] int Item(uint index, out IDevice device);
        }
        [ComImport, Guid("D666063F-1587-4E43-81F1-B948E807363F"), InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
        interface IDevice
        {
            [PreserveSig] int Activate(ref Guid id, int context, IntPtr parameters, [MarshalAs(UnmanagedType.IUnknown)] out object endpoint);
        }
        [ComImport, Guid("2A07407E-6497-4A18-9787-32F79BD0D98F"), InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
        interface IDeviceTopology
        {
            [PreserveSig] int GetConnectorCount(out uint count);
            [PreserveSig] int GetConnector(uint index, out IConnector connector);
        }
        [ComImport, Guid("9C2C4058-23F5-41DE-877A-DF3AF236A09E"), InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
        interface IConnector
        {
            [PreserveSig] int GetConnectorType(out int type);
            [PreserveSig] int GetDataFlow(out int flow);
            [PreserveSig] int ConnectTo(IntPtr other);
            [PreserveSig] int Disconnect();
            [PreserveSig] int IsConnected([MarshalAs(UnmanagedType.Bool)] out bool connected);
            [PreserveSig] int GetConnectedTo(out IntPtr other);
            [PreserveSig] int GetConnectorIdConnectedTo([MarshalAs(UnmanagedType.LPWStr)] out string id);
            [PreserveSig] int GetDeviceIdConnectedTo([MarshalAs(UnmanagedType.LPWStr)] out string id);
        }
        [StructLayout(LayoutKind.Sequential)] struct KsProperty { public Guid Set; public uint Id, Flags; }
        [ComImport, Guid("28F54685-06FD-11D2-B27A-00A0C9223196"), InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
        interface IKsControl
        {
            [PreserveSig] int KsProperty(ref KsProperty property, int length, IntPtr data, int dataLength, out int returned);
        }

        // Is this kernel-streaming filter (from the endpoint's topology) one of this device's
        // Bluetooth audio filters? Their device ids carry the address as 12 hex digits.
        internal static bool Matches(string filterId, ulong address)
        {
            if (String.IsNullOrEmpty(filterId)) return false;
            string id = filterId.ToLowerInvariant();
            return (id.Contains("bthenum") || id.Contains("bthhfenum") || id.Contains("bthledevice")) && id.Contains(address.ToString("x12"));
        }

        static void Release(object o) { if (o != null && Marshal.IsComObject(o)) Marshal.ReleaseComObject(o); }

        // Sends the one-shot request to the device's Bluetooth audio filters (stereo and hands-free).
        // With act false it only counts the filters that would receive it (a read-only probe).
        internal static int OneShot(ulong address, bool connect, bool act, out bool found)
        {
            found = false;
            int successes = 0;
            var seen = new HashSet<string>(StringComparer.OrdinalIgnoreCase);
            var enumerator = (IDeviceEnumerator)Activator.CreateInstance(Type.GetTypeFromCLSID(new Guid("BCDE0395-E52F-467C-8E3D-C4579291692E")));
            try {
                IDeviceCollection devices;
                // Every endpoint direction, active or unplugged (a disconnected headset's endpoints are unplugged).
                if (enumerator.EnumAudioEndpoints(2, 1 | 4 | 8, out devices) != 0 || devices == null) return 0;
                try {
                    uint count; devices.GetCount(out count);
                    for (uint i = 0; i < count; i++) {
                        IDevice endpoint;
                        if (devices.Item(i, out endpoint) != 0 || endpoint == null) continue;
                        object topologyObject = null; IConnector connector = null;
                        try {
                            Guid topologyId = typeof(IDeviceTopology).GUID;
                            if (endpoint.Activate(ref topologyId, 23, IntPtr.Zero, out topologyObject) != 0 || topologyObject == null) continue;
                            var topology = (IDeviceTopology)topologyObject;
                            if (topology.GetConnector(0, out connector) != 0 || connector == null) continue;
                            string filter;
                            if (connector.GetDeviceIdConnectedTo(out filter) != 0 || !Matches(filter, address) || !seen.Add(filter)) continue;
                            found = true;
                            IDevice filterDevice;
                            if (enumerator.GetDevice(filter, out filterDevice) != 0 || filterDevice == null) continue;
                            object control = null;
                            try {
                                Guid controlId = typeof(IKsControl).GUID;
                                if (filterDevice.Activate(ref controlId, 23, IntPtr.Zero, out control) != 0 || control == null) continue;
                                // KSPROPERTY_ONESHOT_RECONNECT (0) or _DISCONNECT (1), KSPROPERTY_TYPE_GET.
                                var property = new KsProperty { Set = BtAudioProperties, Id = connect ? 0u : 1u, Flags = 1 };
                                int returned;
                                if (!act) { if (control is IKsControl) successes++; continue; }
                                if (((IKsControl)control).KsProperty(ref property, Marshal.SizeOf(typeof(KsProperty)), IntPtr.Zero, 0, out returned) >= 0) successes++;
                            } finally { Release(control); Release(filterDevice); }
                        } catch (Exception) {
                        } finally { Release(connector); Release(topologyObject); Release(endpoint); }
                    }
                } finally { Release(devices); }
            } finally { Release(enumerator); }
            return successes;
        }

        internal static bool SetConnected(ulong address, bool connect, out string message)
        {
            message = null;
            bool found = false;
            try { if (OneShot(address, connect, true, out found) > 0) return true; }
            catch (Exception) { }
            var p = new RadioParams { Size = Marshal.SizeOf(typeof(RadioParams)) };
            IntPtr radio;
            IntPtr find = BluetoothFindFirstRadio(ref p, out radio);
            if (find == IntPtr.Zero) { message = "Bluetooth is off or no Bluetooth radio was found."; return false; }
            try {
                var info = new DeviceInfo { Size = Marshal.SizeOf(typeof(DeviceInfo)), Address = address, LastSeen = new ushort[8], LastUsed = new ushort[8], Name = "" };
                if (BluetoothGetDeviceInfo(radio, ref info) != 0) { message = "Windows could not find this device. Pair it again in Bluetooth settings."; return false; }
                bool any = false;
                int error = 0;
                foreach (var service in new[] { Sink, Handsfree }) {
                    var id = service;
                    int result = BluetoothSetServiceState(radio, ref info, ref id, connect ? 1 : 0);
                    if (result == 0) any = true; else if (error == 0) error = result;
                }
                if (!any) message = (found ? "The Bluetooth audio driver refused the request" : "Windows did not change the device's connection") +
                                    (error == 5 ? " (access denied)" : error != 0 ? " (error " + error + ")" : "") + ". Try it in Bluetooth settings.";
                return any;
            } finally { CloseHandle(radio); BluetoothFindRadioClose(find); }
        }

        internal static void Test()
        {
            const ulong address = 0x8418EC5E2C7C;
            if (!Matches(@"{2}.\\?\bthenum#{0000110b-0000-1000-8000-00805f9b34fb}_vid&0001009e_pid&400f_ver&0106#7&2f1aa0c1&0&8418EC5E2C7C_c00000000#{6994ad04-93ef-11d0-a3cc-00a0c9223196}\whsinkwave", address) ||
                !Matches(@"{2}.\\?\bthhfenum#bthhfpaudio#8&1c3e5f2&0&97#{6994ad04-93ef-11d0-a3cc-00a0c9223196}\8418ec5e2c7c", address) ||
                Matches(@"{2}.\\?\hdaudio#func_01&ven_10ec#8418ec5e2c7c", address) || Matches(@"{2}.\\?\bthenum#000000000001", address) || Matches(null, address))
                throw new Exception("Bluetooth audio filters must match their device by address.");
        }
    }

    // Sound outputs (active render endpoints) and switching the default one. Windows has no public
    // API to set the default output; the long-standing IPolicyConfig interface does it.
    internal static class AudioOutputs
    {
        internal sealed class Output { internal string Id, Name; internal bool Default; }

        static object Create(string clsid) { return Activator.CreateInstance(Type.GetTypeFromCLSID(new Guid(clsid))); }
        [ComImport, Guid("A95664D2-9614-4F35-A746-DE8DB63617E6"), InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
        interface IDeviceEnumerator
        {
            [PreserveSig] int EnumAudioEndpoints(int flow, uint state, out IDeviceCollection devices);
            [PreserveSig] int GetDefaultAudioEndpoint(int flow, int role, out IDevice device);
        }
        [ComImport, Guid("0BD7A1BE-7A1A-44DB-8397-CC5392387B5E"), InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
        interface IDeviceCollection
        {
            [PreserveSig] int GetCount(out uint count);
            [PreserveSig] int Item(uint index, out IDevice device);
        }
        [ComImport, Guid("D666063F-1587-4E43-81F1-B948E807363F"), InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
        interface IDevice
        {
            [PreserveSig] int Activate(ref Guid id, int context, IntPtr parameters, [MarshalAs(UnmanagedType.IUnknown)] out object endpoint);
            [PreserveSig] int OpenPropertyStore(int access, out IPropertyStore store);
            [PreserveSig] int GetId([MarshalAs(UnmanagedType.LPWStr)] out string id);
        }
        [StructLayout(LayoutKind.Sequential)] struct PropertyKey { public Guid Format; public int Id; }
        [StructLayout(LayoutKind.Sequential)] struct PropVariant { public ushort Type; public ushort R1, R2, R3; public IntPtr Value; public IntPtr Extra; }
        [ComImport, Guid("886D8EEB-8CF2-4446-8D02-CDBA1DBDCF99"), InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
        interface IPropertyStore
        {
            [PreserveSig] int GetCount(out uint count);
            [PreserveSig] int GetAt(uint index, out PropertyKey key);
            [PreserveSig] int GetValue(ref PropertyKey key, out PropVariant value);
        }
        [DllImport("ole32.dll")] static extern int PropVariantClear(ref PropVariant value);

        [ComImport, Guid("F8679F50-850A-41CF-9C72-430F290290C8"), InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
        interface IPolicyConfig
        {
            [PreserveSig] int GetMixFormat(IntPtr a, IntPtr b);
            [PreserveSig] int GetDeviceFormat(IntPtr a, int b, IntPtr c);
            [PreserveSig] int ResetDeviceFormat(IntPtr a);
            [PreserveSig] int SetDeviceFormat(IntPtr a, IntPtr b, IntPtr c);
            [PreserveSig] int GetProcessingPeriod(IntPtr a, int b, IntPtr c, IntPtr d);
            [PreserveSig] int SetProcessingPeriod(IntPtr a, IntPtr b);
            [PreserveSig] int GetShareMode(IntPtr a, IntPtr b);
            [PreserveSig] int SetShareMode(IntPtr a, IntPtr b);
            [PreserveSig] int GetPropertyValue(IntPtr a, int b, IntPtr c, IntPtr d);
            [PreserveSig] int SetPropertyValue(IntPtr a, int b, IntPtr c, IntPtr d);
            [PreserveSig] int SetDefaultEndpoint([MarshalAs(UnmanagedType.LPWStr)] string id, int role);
        }

        internal static List<Output> List()
        {
            var result = new List<Output>();
            var enumerator = (IDeviceEnumerator)Create("BCDE0395-E52F-467C-8E3D-C4579291692E");
            try {
                string current = null;
                IDevice fallback;
                if (enumerator.GetDefaultAudioEndpoint(0, 1, out fallback) == 0 && fallback != null) {
                    fallback.GetId(out current); Marshal.ReleaseComObject(fallback);
                }
                IDeviceCollection devices;
                if (enumerator.EnumAudioEndpoints(0, 1, out devices) != 0 || devices == null) return result;
                uint count; devices.GetCount(out count);
                var friendly = new PropertyKey { Format = new Guid("A45C254E-DF1C-4EFD-8020-67D146A850E0"), Id = 14 };
                for (uint i = 0; i < count; i++) {
                    IDevice device;
                    if (devices.Item(i, out device) != 0 || device == null) continue;
                    string id; device.GetId(out id);
                    string name = id;
                    IPropertyStore store;
                    if (device.OpenPropertyStore(0, out store) == 0 && store != null) {
                        PropVariant value;
                        if (store.GetValue(ref friendly, out value) == 0) {
                            if (value.Type == 31 && value.Value != IntPtr.Zero) name = Marshal.PtrToStringUni(value.Value);
                            PropVariantClear(ref value);
                        }
                        Marshal.ReleaseComObject(store);
                    }
                    result.Add(new Output { Id = id, Name = name, Default = id == current });
                    Marshal.ReleaseComObject(device);
                }
                Marshal.ReleaseComObject(devices);
            } finally { Marshal.ReleaseComObject(enumerator); }
            return result;
        }
        // Windows names an endpoint "Speakers (Realtek(R) Audio)": the endpoint, then its adapter in
        // parentheses. Split it so a narrow tile shows "Speakers" with "Realtek Audio" below.
        internal static void SplitName(string name, out string device, out string detail)
        {
            device = (name ?? "").Trim(); detail = null;
            if (device.EndsWith(")")) {
                int depth = 0, open = -1;
                for (int i = device.Length - 1; i >= 0; i--) {
                    if (device[i] == ')') depth++;
                    else if (device[i] == '(' && --depth == 0) { open = i; break; }
                }
                if (open >= 0) {
                    detail = Tidy(device.Substring(open + 1, device.Length - open - 2));
                    device = device.Substring(0, open).Trim();
                }
            }
            device = Tidy(device);
            if (device.Length == 0) { device = detail ?? ""; detail = null; }
            if (detail != null && detail.Length == 0) detail = null;
        }
        static string Tidy(string text)
        {
            foreach (var mark in new[] { "(R)", "(r)", "(TM)", "(tm)", "®", "™" }) text = text.Replace(mark, "");
            // "2- WH-1000XM4": Windows' duplicate-endpoint counter.
            text = System.Text.RegularExpressions.Regex.Replace(text, @"^\d+-\s*", "");
            return System.Text.RegularExpressions.Regex.Replace(text, @"\s+", " ").Trim();
        }
        internal static string DefaultName()
        {
            try {
                var current = List().FirstOrDefault(o => o.Default);
                return current == null ? null : current.Name;
            } catch (Exception) { return null; }
        }

        internal static bool SetDefault(string id)
        {
            try {
                var policy = (IPolicyConfig)Create("870AF99C-171D-4F9E-AF0D-E63DF40C2BC9");
                try {
                    bool ok = true;
                    for (int role = 0; role < 3; role++) ok &= policy.SetDefaultEndpoint(id, role) == 0;
                    return ok;
                } finally { Marshal.ReleaseComObject(policy); }
            } catch (Exception) { return false; }
        }
    }
}
