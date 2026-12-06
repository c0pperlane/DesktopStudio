using System;
using Json=System.Collections.Generic.Dictionary<string,object>;

namespace DesktopStudio
{
    internal static class IslandPreferences
    {
        internal const string DefaultMonitor="primary";

        internal static bool Enabled(Json layout){return Flag(layout,"enabled");}

        internal static bool Flag(Json layout,string key)
        {
            object raw,value;
            var island=layout.TryGetValue("dynamicIsland",out raw)?raw as Json:null;
            if(island!=null && island.TryGetValue(key,out value) && value is bool)return (bool)value;
            return key=="volume" || key=="brightness" || key=="replaceNativeOsd";
        }

        internal static void Set(Json layout,string key,bool enabled)
        {
            object raw;
            if(!layout.TryGetValue("dynamicIsland",out raw))
                layout["dynamicIsland"]=raw=new Json();
            ((Json)raw)[key]=enabled;
        }

        internal static string Monitor(Json layout)
        {
            object raw,value;
            var island=layout.TryGetValue("dynamicIsland",out raw)?raw as Json:null;
            if(island==null || !island.TryGetValue("monitor",out value) || !(value is string))return DefaultMonitor;
            string s=((string)value).Trim();
            if(s.Length==0 || String.Equals(s,DefaultMonitor,StringComparison.OrdinalIgnoreCase))return DefaultMonitor;
            if(String.Equals(s,"all",StringComparison.OrdinalIgnoreCase))return "all";
            return s;
        }

        internal static void SetMonitor(Json layout,string monitor)
        {
            string s=(monitor??"").Trim();
            if(s.Length==0 || String.Equals(s,DefaultMonitor,StringComparison.OrdinalIgnoreCase)){
                object raw;
                if(layout.TryGetValue("dynamicIsland",out raw) && raw is Json)((Json)raw).Remove("monitor");
                return;
            }
            if(String.Equals(s,"all",StringComparison.OrdinalIgnoreCase))s="all";
            object existing;
            if(!layout.TryGetValue("dynamicIsland",out existing))
                layout["dynamicIsland"]=existing=new Json();
            ((Json)existing)["monitor"]=s;
        }

        internal static bool ValidMonitor(string value)
        {
            if(value==null)return false;
            string s=value.Trim();
            if(s.Length==0 || s.Length>128)return false;
            if(String.Equals(s,DefaultMonitor,StringComparison.OrdinalIgnoreCase) ||
               String.Equals(s,"all",StringComparison.OrdinalIgnoreCase))return true;
            if(s.StartsWith(@"\\.\",StringComparison.Ordinal) && s.Length>4)return true;
            int idx;
            return Int32.TryParse(s,System.Globalization.NumberStyles.Integer,System.Globalization.CultureInfo.InvariantCulture,out idx) && idx>=0 && idx<=127;
        }

        internal static void Validate(Json layout)
        {
            object raw,value;
            if(!layout.TryGetValue("dynamicIsland",out raw))return;
            var island=raw as Json;
            if(island==null)throw new FormatException("Dynamic island settings must be an object.");
            foreach(var key in new[]{"enabled","volume","brightness","notifications","replaceNativeOsd","expandOnHover"})
                if(island.TryGetValue(key,out value) && !(value is bool))
                    throw new FormatException("The dynamic island "+key+" setting must be true or false.");
            if(island.TryGetValue("monitor",out value)){
                var mon=value as string;
                if(mon==null || !ValidMonitor(mon))
                    throw new FormatException("The dynamic island monitor setting must be primary, all, a display index, or a display device name.");
            }
            IslandDashboardSettings.Validate(island);
        }
    }
}
