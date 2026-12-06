using System;
using System.IO;
using System.Text;
using System.Web.Script.Serialization;
using Json = System.Collections.Generic.Dictionary<string, object>;

namespace DesktopStudio
{
    // Shared desktop / workspace switch animation preference ("desktopSwitchAnimation", default true).
    // Stored in layout.json and mirrored atomically to desktop-switch-animation.json beside layout.json
    // so both Runtime.exe (Windows Widgets) and QmlHost.exe / QmlHostCore.exe (QML Dotfiles) follow it
    // live on every virtual-desktop or Hyprland workspace switch without restarting processes.
    internal static class DesktopSwitchSettings
    {
        internal const string Key = "desktopSwitchAnimation";
        internal const string SidecarName = "desktop-switch-animation.json";
        internal const string ControlName = "Enable Desktop Switch Animation";
        internal const string Explanation =
            "Plays a smooth directional slide transition across your monitors whenever switching virtual desktops or Hyprland workspaces " +
            "(including QML dotfile workspace bars, keyboard shortcuts and Hyprland animation curves).";

        internal static bool Enabled(Json layout)
        {
            return layout == null || Format.B(layout, Key, true);
        }

        internal static void Set(Json layout, bool enabled)
        {
            if (layout == null) return;
            if (enabled) layout.Remove(Key);
            else layout[Key] = false;
        }

        internal static void Validate(Json layout)
        {
            if (layout == null || !layout.ContainsKey(Key)) return;
            if (!(layout[Key] is bool))
                throw new FormatException("desktopSwitchAnimation must be true or false.");
        }

        internal static string SidecarPathFor(string profilePath)
        {
            if (String.IsNullOrWhiteSpace(profilePath))
                return Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData), "DesktopStudio", SidecarName);
            string dir = Path.GetDirectoryName(Path.GetFullPath(profilePath));
            return Path.Combine(String.IsNullOrEmpty(dir) ? "." : dir, SidecarName);
        }

        internal static bool ReadSidecarEnabled(string profilePath)
        {
            try
            {
                string file = SidecarPathFor(profilePath);
                if (!File.Exists(file)) return true;
                var obj = new JavaScriptSerializer().DeserializeObject(Format.ReadShared(file)) as Json;
                return obj == null || Format.B(obj, Key, true);
            }
            catch (Exception)
            {
                return true;
            }
        }

        internal static void SyncSidecar(string profilePath, Json layout)
        {
            bool enabled = Enabled(layout);
            string sidecar = SidecarPathFor(profilePath);
            try
            {
                string dir = Path.GetDirectoryName(Path.GetFullPath(sidecar));
                if (!String.IsNullOrEmpty(dir)) Directory.CreateDirectory(dir);
                var doc = new Json
                {
                    { Key, enabled },
                    { "updatedUtc", DateTime.UtcNow.ToString("o") }
                };
                string json = new JavaScriptSerializer().Serialize(doc) + "\n";
                string tmp = Path.Combine(dir, ".desktop-switch-" + Guid.NewGuid().ToString("N") + ".tmp");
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
    }
}
