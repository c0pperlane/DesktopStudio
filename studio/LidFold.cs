using System;
using System.IO;
using System.Web.Script.Serialization;
using Json=System.Collections.Generic.Dictionary<string,object>;

namespace DesktopStudio
{
    // Lid fold is drawn by LidFold.exe, which the runtime starts while the profile's "lidFold" is on. It can be
    // turned on in Studio (Appearance → Effects) or in the Addons window, where it is listed as a built-in addon.
    // LidFold.exe records what it found in %LOCALAPPDATA%\DesktopStudio\lidfold.json; Studio and Addons only
    // read it. Studio and Addons both compile this file, so they describe it the same way.
    internal static class LidFoldSettings
    {
        internal const string Key="lidFold";
        internal const string What="As the lid closes past 80°, the screen tips toward you and frosts over like a sheet of glass folding shut. It needs the laptop to report its lid angle: a hinge sensor, or an accelerometer in the lid as most 2-in-1s have. It learns which sensor follows the lid the first time you close it.";

        // Tests point this at a temporary file.
        internal static string StateFile=Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData),"DesktopStudio","lidfold.json");

        internal static bool Enabled(Json layout){object v;return layout!=null && layout.TryGetValue(Key,out v) && v is bool && (bool)v;}
        internal static void Set(Json layout,bool on){if(on)layout[Key]=true;else layout.Remove(Key);}
        internal static void Validate(Json layout)
        {
            if(layout.ContainsKey(Key) && !(layout[Key] is bool))throw new FormatException("Lid fold must be on or off.");
        }

        // What turning it on does, shown before opting in from the Addons window.
        internal static string Consequences()
        {
            return What+Environment.NewLine+Environment.NewLine+
                "While the lid is closing, a click-through layer covers the built-in screen; it is never shown for more than 15 seconds. Nothing outside Desktop Studio is changed. Turn it off here or under Appearance → Effects."+
                (Status()=="no-sensor"?Environment.NewLine+Environment.NewLine+NoSensor:"");
        }

        internal const string NotOnThisLaptop="Not available on this laptop",NotOnThisPC="Not available on this PC";
        const string NoSensor=NotOnThisLaptop+": it doesn't report its lid angle to Windows, so there is nothing for the fold to follow.";
        const string NoRenderer=NotOnThisPC+": Direct3D 11 or screen capture isn't available, so the fold can't be drawn.";

        // Why the fold can't run here, from LidFold.exe's last check, or null when nothing rules it out. While the
        // effect is on, the runtime runs that check again every time it starts, so this stays current.
        internal static string Unavailable()
        {
            string status=Status();
            return status=="no-sensor"?NotOnThisLaptop:status=="no-renderer"?NotOnThisPC:null;
        }

        static Json State()
        {
            try{if(File.Exists(StateFile))return new JavaScriptSerializer().DeserializeObject(File.ReadAllText(StateFile)) as Json;}catch(Exception){}
            return null;
        }
        static string Text(Json state,string key){object v;return state!=null && state.TryGetValue(key,out v) && v is string?(string)v:"";}
        internal static string Status(){return Text(State(),"status");}

        // One line for the inspector about what LidFold.exe last found on this device.
        internal static string Describe(bool on)
        {
            var state=State();
            if(state==null)return What;
            string status=Text(state,"status"),source=Text(state,"chosenLabel");
            object c;bool confirmed=state.TryGetValue("confirmed",out c) && c is bool && (bool)c;
            if(status=="no-sensor")return NoSensor+" "+What;
            if(status=="no-renderer")return NoRenderer+" "+What;
            if(!on)return What;
            if(source.Length>0)return (confirmed?"Following the ":"Trying the ")+source+(confirmed?", confirmed by closing the lid.":"; closing the lid once confirms it.");
            return What;
        }
    }
}
