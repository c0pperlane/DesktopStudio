using System;
using System.Collections.Generic;
using System.IO;
using System.Linq;
using System.Runtime.InteropServices;
using System.Text;
using System.Xml;

namespace DesktopStudio.Panels
{
    // Reads the toasts in the Windows notification center from the current user's own notification
    // history (wpndatabase.db) with Windows' built-in SQLite. Unlike UserNotificationListener this needs
    // no package identity, so it works without Developer Mode or a signed package. It is read-only:
    // dismissing hides a toast in Desktop Studio only.
    internal static class NotificationHistory
    {
        internal sealed class Toast
        {
            internal long Order;
            internal DateTimeOffset Arrived;
            internal NotificationPanel.Row Row;
        }

        internal static string Folder {
            get { return Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData), "Microsoft", "Windows", "Notifications"); }
        }
        internal static string Database { get { return Path.Combine(Folder, "wpndatabase.db"); } }
        internal static bool Available { get { return File.Exists(Database) && File.Exists(Path.Combine(Environment.SystemDirectory, "winsqlite3.dll")); } }

        const int SQLITE_OK = 0, SQLITE_ROW = 100, OPEN_READONLY = 0x1, OPEN_URI = 0x40;
        [DllImport("winsqlite3.dll", CallingConvention = CallingConvention.StdCall)] static extern int sqlite3_open_v2(byte[] file, out IntPtr db, int flags, IntPtr vfs);
        [DllImport("winsqlite3.dll", CallingConvention = CallingConvention.StdCall)] static extern int sqlite3_busy_timeout(IntPtr db, int ms);
        [DllImport("winsqlite3.dll", CallingConvention = CallingConvention.StdCall)] static extern int sqlite3_prepare_v2(IntPtr db, byte[] sql, int bytes, out IntPtr statement, IntPtr tail);
        [DllImport("winsqlite3.dll", CallingConvention = CallingConvention.StdCall)] static extern int sqlite3_step(IntPtr statement);
        [DllImport("winsqlite3.dll", CallingConvention = CallingConvention.StdCall)] static extern long sqlite3_column_int64(IntPtr statement, int column);
        [DllImport("winsqlite3.dll", CallingConvention = CallingConvention.StdCall)] static extern IntPtr sqlite3_column_blob(IntPtr statement, int column);
        [DllImport("winsqlite3.dll", CallingConvention = CallingConvention.StdCall)] static extern int sqlite3_column_bytes(IntPtr statement, int column);
        [DllImport("winsqlite3.dll", CallingConvention = CallingConvention.StdCall)] static extern int sqlite3_finalize(IntPtr statement);
        [DllImport("winsqlite3.dll", CallingConvention = CallingConvention.StdCall)] static extern int sqlite3_close(IntPtr db);

        static string ColumnText(IntPtr statement, int column)
        {
            int length = sqlite3_column_bytes(statement, column);
            IntPtr data = sqlite3_column_blob(statement, column);
            if (data == IntPtr.Zero || length <= 0) return "";
            var bytes = new byte[length];
            Marshal.Copy(data, bytes, 0, length);
            return Encoding.UTF8.GetString(bytes).TrimEnd('\0');
        }

        // Toasts newer than `after` (by insertion order), newest first.
        internal static List<Toast> Read(long after = 0, int limit = 100)
        {
            var result = new List<Toast>();
            IntPtr db;
            string uri = "file:" + new Uri(Database).AbsolutePath + "?mode=ro";
            if (sqlite3_open_v2(Encoding.UTF8.GetBytes(uri + "\0"), out db, OPEN_READONLY | OPEN_URI, IntPtr.Zero) != SQLITE_OK) {
                if (db != IntPtr.Zero) sqlite3_close(db);
                throw new IOException("Windows' notification history could not be opened.");
            }
            try {
                sqlite3_busy_timeout(db, 400);
                string sql = "SELECT n.\"Order\", n.ArrivalTime, n.Payload, h.PrimaryId FROM Notification n " +
                    "LEFT JOIN NotificationHandler h ON h.RecordId = n.HandlerId " +
                    "WHERE n.Type = 'toast' AND n.\"Order\" > " + after + " ORDER BY n.\"Order\" DESC LIMIT " + limit;
                IntPtr statement;
                if (sqlite3_prepare_v2(db, Encoding.UTF8.GetBytes(sql + "\0"), -1, out statement, IntPtr.Zero) != SQLITE_OK)
                    throw new IOException("Windows' notification history has an unexpected format.");
                try {
                    while (sqlite3_step(statement) == SQLITE_ROW) {
                        long order = sqlite3_column_int64(statement, 0);
                        long stamp = sqlite3_column_int64(statement, 1);
                        DateTimeOffset arrived;
                        try { arrived = DateTimeOffset.FromFileTime(stamp); } catch (ArgumentException) { arrived = DateTimeOffset.MinValue; }
                        string app = AppName(ColumnText(statement, 3));
                        var lines = PayloadText(ColumnText(statement, 2));
                        var row = new NotificationPanel.Row { Id = (uint)(order & 0xFFFFFFFF), Created = arrived,
                            App = String.IsNullOrWhiteSpace(app) ? "Windows" : app,
                            Title = lines.Count == 0 ? "Notification" : lines[0],
                            Body = String.Join(Environment.NewLine, lines.Skip(1)) };
                        result.Add(new Toast { Order = order, Arrived = arrived, Row = row });
                    }
                } finally { sqlite3_finalize(statement); }
            } finally { sqlite3_close(db); }
            return result;
        }

        // The visible text lines of a toast's generic binding.
        internal static List<string> PayloadText(string xml)
        {
            var lines = new List<string>();
            if (String.IsNullOrWhiteSpace(xml)) return lines;
            try {
                var document = new XmlDocument { XmlResolver = null };
                using (var reader = XmlReader.Create(new StringReader(xml), new XmlReaderSettings { DtdProcessing = DtdProcessing.Prohibit, XmlResolver = null }))
                    document.Load(reader);
                XmlNode binding = document.SelectSingleNode("/toast/visual/binding[@template='ToastGeneric']") ??
                    document.SelectSingleNode("/toast/visual/binding");
                if (binding == null) return lines;
                foreach (XmlNode text in binding.SelectNodes("text")) {
                    if (text.Attributes != null && text.Attributes["placement"] != null &&
                        text.Attributes["placement"].Value == "attribution") continue;
                    string value = text.InnerText.Trim();
                    if (value.Length > 0) lines.Add(value);
                }
            } catch (XmlException) { }
            return lines;
        }

        static readonly Dictionary<string, string> names = new Dictionary<string, string>(StringComparer.OrdinalIgnoreCase);

        [ComImport, Guid("43826d1e-e718-42ee-bc55-a1e261c37bfe"), InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
        interface IShellItem
        {
            void BindToHandler(IntPtr pbc, ref Guid bhid, ref Guid riid, out IntPtr ppv);
            void GetParent(out IShellItem ppsi);
            void GetDisplayName(uint sigdnName, [MarshalAs(UnmanagedType.LPWStr)] out string ppszName);
        }
        [DllImport("shell32.dll", CharSet = CharSet.Unicode, PreserveSig = false)]
        static extern void SHCreateItemFromParsingName(string path, IntPtr pbc, [MarshalAs(UnmanagedType.LPStruct)] Guid riid, out IShellItem item);

        // Resolves an app user model ID to the name Windows shows for it.
        internal static string AppName(string aumid)
        {
            if (String.IsNullOrWhiteSpace(aumid)) return "";
            string cached;
            lock (names) if (names.TryGetValue(aumid, out cached)) return cached;
            string name = null;
            try {
                IShellItem item;
                SHCreateItemFromParsingName(@"shell:AppsFolder\" + aumid, IntPtr.Zero, typeof(IShellItem).GUID, out item);
                string display;
                item.GetDisplayName(0, out display);
                Marshal.ReleaseComObject(item);
                if (!String.IsNullOrWhiteSpace(display) && display != aumid) name = display;
            } catch (Exception) { }
            if (name == null) {
                try {
                    var value = Microsoft.Win32.Registry.GetValue(@"HKEY_CURRENT_USER\Software\Classes\AppUserModelId\" + aumid, "DisplayName", null) as string;
                    if (!String.IsNullOrWhiteSpace(value) && !value.StartsWith("@", StringComparison.Ordinal)) name = value;
                } catch (Exception) { }
            }
            if (name == null) name = FallbackName(aumid);
            lock (names) names[aumid] = name;
            return name;
        }

        internal static string FallbackName(string aumid)
        {
            string id = aumid;
            int bang = id.IndexOf('!');
            if (bang > 0) id = id.Substring(0, bang);
            int family = id.IndexOf('_');
            if (family > 0) id = id.Substring(0, family);
            int brace = id.IndexOf(".{", StringComparison.Ordinal);
            if (brace > 0) id = id.Substring(0, brace);
            var parts = id.Split('.').Where(p => p.Length > 0 && !p.Equals("com", StringComparison.OrdinalIgnoreCase) &&
                !p.Equals("Microsoft", StringComparison.OrdinalIgnoreCase) && !p.Equals("Windows", StringComparison.OrdinalIgnoreCase)).ToArray();
            string last = parts.Length == 0 ? id : parts[parts.Length - 1];
            if (last.Length > 0 && Char.IsLower(last[0])) last = Char.ToUpperInvariant(last[0]) + last.Substring(1);
            return last;
        }

        // Toasts hidden from the Desktop Studio list. Windows keeps them in its own center.
        static string HiddenFile {
            get { return Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData), "DesktopStudio", "hidden-notifications.txt"); }
        }
        internal static HashSet<long> Hidden()
        {
            var set = new HashSet<long>();
            try {
                if (File.Exists(HiddenFile))
                    foreach (var line in File.ReadAllLines(HiddenFile)) { long n; if (Int64.TryParse(line, out n)) set.Add(n); }
            } catch (IOException) { } catch (UnauthorizedAccessException) { }
            return set;
        }
        internal static void Hide(IEnumerable<long> orders)
        {
            try {
                var set = Hidden();
                foreach (var order in orders) set.Add(order);
                Directory.CreateDirectory(Path.GetDirectoryName(HiddenFile));
                // Keep the newest few hundred; Windows reuses nothing below its current order.
                File.WriteAllLines(HiddenFile, set.OrderByDescending(n => n).Take(500).Select(n => n.ToString()).ToArray());
            } catch (IOException) { } catch (UnauthorizedAccessException) { }
        }

        // A watcher that reports changes to the history, coalesced by the caller.
        internal static FileSystemWatcher Watch(Action changed)
        {
            if (!Directory.Exists(Folder)) return null;
            var watcher = new FileSystemWatcher(Folder, "wpndatabase.db*") { NotifyFilter = NotifyFilters.LastWrite | NotifyFilters.Size };
            FileSystemEventHandler handler = delegate { changed(); };
            watcher.Changed += handler; watcher.Created += handler;
            watcher.EnableRaisingEvents = true;
            return watcher;
        }

        internal static void Test()
        {
            var lines = PayloadText("<toast><visual><binding template='ToastGeneric'><text>Build done</text><text> 3 tests </text>" +
                "<text placement='attribution'>via CI</text></binding></visual></toast>");
            if (!lines.SequenceEqual(new[] { "Build done", "3 tests" })) throw new Exception("Toast payload text failed.");
            if (PayloadText("<not xml").Count != 0) throw new Exception("Malformed toast payload must be ignored.");
            if (FallbackName("Claude_pzs8sxrjxfjjc!Claude") != "Claude" || FallbackName("com.squirrel.Discord.Discord") != "Discord" ||
                FallbackName("Lenovo.LegionSpace.{8528E8AC-FD9F-4019-A0FA-9777BE15D0DB}") != "LegionSpace")
                throw new Exception("Notification app name fallback failed.");
            if (Available) {
                var toasts = Read(0, 20);
                if (toasts.Any(t => t.Row == null || t.Order <= 0)) throw new Exception("Notification history rows are incomplete.");
                if (toasts.Count > 1 && toasts[0].Order < toasts[1].Order) throw new Exception("Notification history order failed.");
            }
        }
    }
}
