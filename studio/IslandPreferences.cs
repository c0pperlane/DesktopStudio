using System;
using Json=System.Collections.Generic.Dictionary<string,object>;

namespace DesktopStudio
{
    internal static class IslandPreferences
    {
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

        internal static void Validate(Json layout)
        {
            object raw,value;
            if(!layout.TryGetValue("dynamicIsland",out raw))return;
            var island=raw as Json;
            if(island==null)throw new FormatException("Dynamic island settings must be an object.");
            foreach(var key in new[]{"enabled","volume","brightness","notifications","replaceNativeOsd","expandOnHover"})
                if(island.TryGetValue(key,out value) && !(value is bool))
                    throw new FormatException("The dynamic island "+key+" setting must be true or false.");
            IslandDashboardSettings.Validate(island);
        }
    }
}
