using System;
using System.Collections.Generic;
using System.IO;
using System.Linq;
using System.Net;
using System.Runtime.InteropServices;
using System.Text;
namespace DesktopStudio.Addons {
static class Capabilities {
    [StructLayout(LayoutKind.Sequential)]
    struct Memory { public uint length, load; public ulong total, available, totalPageFile, availablePageFile, totalVirtual, availableVirtual, availableExtended; }
    [DllImport("kernel32.dll")]static extern bool GlobalMemoryStatusEx(ref Memory m);
    public static void Append(Dictionary<string,object> data,Manifest m) {
        var caps=m.capabilities??new string[0];
        if(caps.Contains("memory")){Memory mem=new Memory();mem.length=(uint)Marshal.SizeOf(typeof(Memory));if(GlobalMemoryStatusEx(ref mem)){data["memoryTotalBytes"]=mem.total;data["memoryAvailableBytes"]=mem.available;}}
        if(caps.Contains("settings")){
            var path=SettingsPath(m);if(File.Exists(path)&&new FileInfo(path).Length<=16384)data["settings"]=Files.Read<Dictionary<string,object>>(path);else data["settings"]=new Dictionary<string,object>();
        }
        if(caps.Contains("https")){
            try{data["response"]=Fetch(m.endpoint);}catch(Exception ex){data["networkError"]=ex.GetBaseException().Message;}
        }
    }
    public static string SettingsPath(Manifest m){m.Validate();return Path.Combine(Files.Root,"preferences",m.id+".json");}
    static string Fetch(string url){
        var req=(HttpWebRequest)WebRequest.Create(url);req.AllowAutoRedirect=false;req.Method="GET";req.Timeout=1800;req.ReadWriteTimeout=1800;req.UseDefaultCredentials=false;req.Proxy=null;
        req.UserAgent="DesktopStudio/0.1";req.Accept="application/json, text/plain";
        using(var res=(HttpWebResponse)req.GetResponse())using(var src=res.GetResponseStream())using(var dst=new MemoryStream()){
            byte[] buffer=new byte[2048];int count;
            while((count=src.Read(buffer,0,buffer.Length))>0){if(dst.Length+count>32768)throw new InvalidDataException("Response exceeds 32 KiB.");dst.Write(buffer,0,count);}
            return Encoding.UTF8.GetString(dst.ToArray());
        }
    }
    public static bool NeedsApproval(Manifest m){return m.kind=="native"||(m.capabilities??new string[0]).Contains("https");}
}}

