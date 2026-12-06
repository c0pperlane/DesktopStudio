using System;
using System.Collections.Generic;
using System.IO;
using System.Linq;
using System.Text;
using System.Text.RegularExpressions;
using System.Threading;
using Properties = System.Collections.Generic.Dictionary<string,object>;

namespace DesktopStudio.Addons {
    internal static class Themes {
        const int MaximumBytes = 8192;
        static readonly HashSet<string> Colors = new HashSet<string>(
            new[]{"background","panel","text","muted","border","accent","accent2"}, StringComparer.Ordinal);
        static readonly Regex Color = new Regex(@"\A#[0-9a-fA-F]{6}\z");
        static readonly Regex Font = new Regex(@"\A[\p{L}\p{N}][\p{L}\p{M}\p{N} ._-]{0,63}\z");

        internal static Dictionary<string,object> Read(Stream stream, long length) {
            if (length < 2 || length > MaximumBytes) throw new InvalidDataException("Themes must be 2–8192 UTF-8 bytes.");
            string json;
            using (var reader = new StreamReader(stream,new UTF8Encoding(false,true),false,1024,true))
                json = reader.ReadToEnd().TrimStart('\uFEFF');
            var values = Files.Json.DeserializeObject(json) as Dictionary<string,object>;
            if (values == null || values.Count == 0) throw new InvalidDataException("Enter at least one theme property.");
            foreach (var item in values) {
                if (Colors.Contains(item.Key)) {
                    if (!(item.Value is string) || !Color.IsMatch((string)item.Value))
                        throw new InvalidDataException(item.Key+" requires a #RRGGBB color.");
                } else if (item.Key == "finish") {
                    if (!new[]{"soft","tonal","outline","glass"}.Contains(item.Value as string, StringComparer.Ordinal))
                        throw new InvalidDataException("Unsupported widget finish.");
                } else if (item.Key == "font") {
                    var family = item.Value as string;
                    if (family == null || family != family.Trim() || !Font.IsMatch(family))
                        throw new InvalidDataException("Font must be a local family name of 1–64 characters.");
                } else if (item.Key == "radius") {
                    if (!(item.Value is int) || (int)item.Value < 0 || (int)item.Value > 64)
                        throw new InvalidDataException("Radius must be an integer from 0 to 64.");
                } else throw new InvalidDataException("Unsupported theme property: "+item.Key);
            }
            return values;
        }

        // Keep the reversible changes with the layout so a save, copy or Undo carries
        // the matching originals. Widget overrides are independent of the global theme.
        const string HistoryKey = "addonThemeHistory";
        sealed class Layer {
            public string id { get; set; }
            public Properties values { get; set; }
        }
        sealed class History {
            public bool hadTheme { get; set; }
            public Properties original { get; set; }
            public List<Layer> layers { get; set; }
        }

        static Properties Overlay(History history) {
            var result = new Properties();
            foreach (var layer in history.layers)
                foreach (var field in layer.values) result[field.Key] = field.Value;
            return result;
        }

        static bool Update(Properties profile, string id, Properties values) {
            object raw;
            bool hadTheme = profile.TryGetValue("theme",out raw);
            var theme = hadTheme ? raw as Properties : new Properties();
            if (theme == null) throw new InvalidDataException("The layout theme must be an object.");
            History history;
            if (profile.TryGetValue(HistoryKey,out raw)) {
                history = Files.Json.ConvertToType<History>(raw);
                if (history == null || history.original == null || history.layers == null ||
                    history.layers.Any(layer => layer == null || layer.values == null || String.IsNullOrEmpty(layer.id)))
                    throw new InvalidDataException("Cannot read the saved add-on theme history.");
            } else {
                history = new History { hadTheme=hadTheme, original=new Properties(), layers=new List<Layer>() };
            }
            if (values == null && !history.layers.Any(layer => layer.id == id)) return false;

            // Recover the underlying theme. A field edited in Studio belongs to the
            // user from that point, even when more than one add-on used to supply it.
            foreach (var field in Overlay(history)) {
                object current, original;
                if (!theme.TryGetValue(field.Key,out current) || !Object.Equals(current,field.Value)) {
                    foreach (var layer in history.layers) layer.values.Remove(field.Key);
                } else if (history.original.TryGetValue(field.Key,out original)) {
                    theme[field.Key] = original;
                } else {
                    theme.Remove(field.Key);
                }
            }
            history.layers.RemoveAll(layer => layer.id == id || layer.values.Count == 0);
            if (values != null) history.layers.Add(new Layer { id=id, values=values });
            history.original.Clear();
            foreach (var field in Overlay(history)) {
                object original;
                if (theme.TryGetValue(field.Key,out original)) history.original[field.Key] = original;
                theme[field.Key] = field.Value;
            }
            if (history.layers.Count > 0) profile[HistoryKey] = history;
            else profile.Remove(HistoryKey);
            if (history.hadTheme || theme.Count > 0) profile["theme"] = theme;
            else profile.Remove("theme");
            return true;
        }

        static void WriteTheme(string id, Properties values) {
            for (int attempt = 0; attempt < 4; attempt++) {
                var before = File.ReadAllText(Files.Profile,Files.Utf8);
                var layout = Files.Json.Deserialize<Properties>(before);
                if (layout == null || !layout.ContainsKey("widgets"))
                    throw new InvalidDataException("Apply a valid desktop layout in Studio first.");
                if (!Update(layout,id,values)) return;
                var after = Files.Json.Serialize(layout);
                if (before == after) return;
                if (File.ReadAllText(Files.Profile,Files.Utf8) != before) continue;
                Files.WriteProfile(after);
                return;
            }
            throw new IOException("The layout changed during the theme update. Try again.");
        }

        static void WithThemeLock(Action action) {
            using (var gate = new Mutex(false,@"Local\DesktopStudio.AddonThemes")) {
                try {
                    if (!gate.WaitOne(5000)) throw new IOException("Another add-on change is in progress.");
                } catch (AbandonedMutexException) { /* The previous process exited. */ }
                try { action(); } finally { gate.ReleaseMutex(); }
            }
        }

        internal static void Apply(Manifest selected) {
            WithThemeLock(delegate {
                Installed item;
                if (!Files.Load().installed.TryGetValue(selected.id,out item) || !item.manifest.IsTheme())
                    throw new InvalidOperationException("Install this theme before applying it.");
                var path = Path.Combine(Files.InstalledDir(item),"theme.json");
                using (var stream = File.OpenRead(path)) WriteTheme(selected.id,Read(stream,stream.Length));
            });
        }

        internal static void Disable(Manifest selected) {
            WithThemeLock(delegate {
                if (selected.IsTheme() && File.Exists(Files.Profile)) WriteTheme(selected.id,null);
                var settings = Files.Load();
                if (settings.installed.Remove(selected.id)) Files.Save(settings);
            });
        }
    }
}
