using System;
using System.Collections.Generic;
using System.Linq;
using System.Management;

namespace DesktopStudio.Panels
{
    sealed class BrightnessDisplay
    {
        internal string Instance, MethodPath;
        internal int Value;
        internal byte[] Levels;
        public override string ToString(){return Instance;}
    }
    static class IndicatorBrightness
    {
        internal const string Namespace=@"root\WMI";
        internal static List<BrightnessDisplay> Read()
        {
            var paths=new Dictionary<string,string>(StringComparer.OrdinalIgnoreCase);
            using(var search=new ManagementObjectSearcher(Namespace,"SELECT * FROM WmiMonitorBrightnessMethods WHERE Active=TRUE"))
            using(var list=search.Get())
                foreach(ManagementObject entry in list)using(entry)paths[Convert.ToString(entry["InstanceName"])]=entry.Path.Path;
            var monitors=new List<BrightnessDisplay>();
            using(var search=new ManagementObjectSearcher(Namespace,"SELECT InstanceName,CurrentBrightness,Level FROM WmiMonitorBrightness WHERE Active=TRUE"))
            using(var list=search.Get())
                foreach(ManagementObject entry in list)using(entry){
                    string instance=Convert.ToString(entry["InstanceName"]),method;
                    if(paths.TryGetValue(instance,out method))monitors.Add(new BrightnessDisplay{Instance=instance,MethodPath=method,
                        Value=IndicatorPanel.Percent(Convert.ToDouble(entry["CurrentBrightness"])),Levels=(entry["Level"] as byte[])??new byte[0]});
                }
            return monitors.OrderBy(d=>d.Instance,StringComparer.OrdinalIgnoreCase).ToList();
        }
        internal static int SupportedLevel(int desired,byte[] levels)
        {
            int value=IndicatorPanel.Percent(desired);
            var supported=levels.Where(n=>n<=100).OrderBy(n=>Math.Abs(n-value)).ThenBy(n=>n);
            return supported.Select(n=>(int?)n).FirstOrDefault()??value;
        }
        internal static void Set(BrightnessDisplay display,int value)
        {
            using(var target=new ManagementObject(display.MethodPath))
            using(var input=target.GetMethodParameters("WmiSetBrightness")){
                input["Timeout"]=(uint)0;input["Brightness"]=(byte)SupportedLevel(value,display.Levels);
                using(var result=target.InvokeMethod("WmiSetBrightness",input,new InvokeMethodOptions{Timeout=TimeSpan.FromSeconds(3)})){
                    if(result==null || Convert.ToUInt32(result["ReturnValue"])!=0)throw new InvalidOperationException("The display declined the requested brightness.");
                }
            }
        }
    }
}
