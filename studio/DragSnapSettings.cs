using System;
using System.Collections;
using System.Collections.Generic;
using System.Globalization;
using System.Linq;
using Json = System.Collections.Generic.Dictionary<string, object>;

namespace DesktopStudio
{
    internal sealed class DragSnapSettings
    {
        internal bool Enabled = true, Edges = true, Centers = true;
        internal string Reference = "work";
        internal int[] Paddings = {16, 32};
    }

    internal sealed partial class Format
    {
        internal static string SnapReference(Json item, string key, string fallback)
        {
            object value;
            if (!item.TryGetValue(key, out value)) return fallback;
            string reference = value as string;
            if (reference != "screen" && reference != "work")
                throw new FormatException("Choose the screen or usable desktop for " + key + ".");
            return reference;
        }

        static bool SnapFlag(Json item, string key)
        {
            object value;
            if (!item.TryGetValue(key, out value)) return true;
            if (!(value is bool)) throw new FormatException("Drag snapping " + key + " must be true or false.");
            return (bool)value;
        }

        const string PaddingRange = "Use whole padding values from 1 to 8192 DIP.";

        static int[] SnapPaddings(IList values)
        {
            var pads = new SortedSet<int>();
            foreach (object value in values)
            {
                if (!(value is int || value is long || value is decimal || value is double))
                    throw new FormatException(PaddingRange);
                double number = Convert.ToDouble(value, CultureInfo.InvariantCulture);
                if (number < 1 || number > 8192 || Math.Floor(number) != number)
                    throw new FormatException(PaddingRange);
                pads.Add((int)number);
                if (pads.Count > 16) throw new FormatException("Choose up to 16 different snap paddings.");
            }
            return pads.ToArray();
        }

        internal static int[] ParseSnapPaddingText(string text)
        {
            if (String.IsNullOrWhiteSpace(text)) return new int[0];
            var values = new List<int>();
            foreach (string part in text.Split(','))
            {
                int value;
                if (!Int32.TryParse(part.Trim(), NumberStyles.None, CultureInfo.InvariantCulture, out value))
                    throw new FormatException("Separate whole padding values with commas.");
                values.Add(value);
            }
            return SnapPaddings(values);
        }

        internal static DragSnapSettings DragSnapping(Json layout)
        {
            var result = new DragSnapSettings();
            object raw;
            if (!layout.TryGetValue("dragSnap", out raw)) return result;
            var settings = raw as Json;
            if (settings == null) throw new FormatException("Drag snapping settings must be an object.");
            result.Enabled = SnapFlag(settings, "enabled");
            result.Edges = SnapFlag(settings, "edges");
            result.Centers = SnapFlag(settings, "centers");
            result.Reference = SnapReference(settings, "reference", result.Reference);
            if (settings.TryGetValue("paddings", out raw))
            {
                var values = raw as IList;
                if (values == null) throw new FormatException("Snap paddings must be an array.");
                result.Paddings = SnapPaddings(values);
            }
            return result;
        }
    }
}
