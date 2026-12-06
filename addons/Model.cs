using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.IO;
using System.IO.Compression;
using System.Linq;
using System.Security.Cryptography;
using System.Text;
using System.Text.RegularExpressions;
using System.Threading;
using System.Web.Script.Serialization;

namespace DesktopStudio.Addons {
    public sealed class Manifest {
        public int api { get; set; } public string id { get; set; } public string name { get; set; }
        public string publisher { get; set; } public string version { get; set; } public string kind { get; set; }
        public string description { get; set; } public string entry { get; set; }
        public int refreshSeconds { get; set; } public string[] capabilities { get; set; }
        public string endpoint { get; set; }
        public bool IsTheme() { return kind == "isolated" && entry == "theme.json"; }
        public override string ToString() { return name + "   ·   " + publisher + "   " + version; }
        public bool Matches(Manifest other) {
            return other!=null && api==other.api && id==other.id && name==other.name && publisher==other.publisher &&
                version==other.version && kind==other.kind && description==other.description && entry==other.entry &&
                refreshSeconds==other.refreshSeconds && endpoint==other.endpoint &&
                (capabilities??new string[0]).OrderBy(x=>x,StringComparer.Ordinal).SequenceEqual((other.capabilities??new string[0]).OrderBy(x=>x,StringComparer.Ordinal));
        }
        public void Validate() {
            if (api != 1 || !Regex.IsMatch(id ?? "", @"^[a-z][a-z0-9-]{0,32}(\.[a-z][a-z0-9-]{0,32})+$")
                || !Regex.IsMatch(version ?? "", @"^\d{1,4}\.\d{1,4}\.\d{1,4}$")
                || String.IsNullOrWhiteSpace(name) || String.IsNullOrWhiteSpace(publisher))
                throw new InvalidDataException("Invalid addon identity, version, or API.");
            if (IsTheme()) {
                if (refreshSeconds != 0 || (capabilities != null && capabilities.Length != 0) || !String.IsNullOrEmpty(endpoint))
                    throw new InvalidDataException("A theme declares visual properties only.");
                return;
            }
            if (refreshSeconds < 1 || refreshSeconds > 86400) throw new InvalidDataException("Refresh must be 1–86400 seconds.");
            if ((kind == "isolated" && entry != "widget.wasm" && entry != "widget.wat") ||
                (kind == "native" && entry != "widget.dll") || (kind != "isolated" && kind != "native"))
                throw new InvalidDataException("Invalid entry for this channel.");
            var caps=capabilities??new string[0];
            if (caps.Any(x => !new[]{"clock","uptime","memory","settings","https","input"}.Contains(x)))
                throw new InvalidDataException("Unknown SDK capability.");
            if(caps.Contains("https")){
                Uri uri;
                if(refreshSeconds<30||!Uri.TryCreate(endpoint,UriKind.Absolute,out uri)||uri.Scheme!="https"||uri.IsLoopback||uri.UserInfo!=""||uri.Fragment!=""||uri.HostNameType!=UriHostNameType.Dns)
                    throw new InvalidDataException("Remote data requires a fixed HTTPS hostname and a refresh interval of at least 30 seconds.");
            }
        }
    }
    public sealed class Package { public Manifest manifest { get; set; } public string sha256 { get; set; } public string file { get; set; } }
    public sealed class Feed { public int api { get; set; } public string channel { get; set; } public Package[] packages { get; set; } }
    public sealed class Installed { public Manifest manifest { get; set; } public string hash { get; set; } }
    public sealed class Settings {
        public bool allowNative { get; set; }
        public Dictionary<string,Installed> installed { get; set; }
        public Dictionary<string,Installed> previous { get; set; }
        public Settings() { installed=new Dictionary<string,Installed>(); previous=new Dictionary<string,Installed>(); }
    }
    public static class Files {
        public static readonly UTF8Encoding Utf8=new UTF8Encoding(false);
        public static readonly string Bin=AppDomain.CurrentDomain.BaseDirectory;
        public static readonly JavaScriptSerializer Json=new JavaScriptSerializer { MaxJsonLength=1048576 };
        public static string Profile=Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData),"DesktopStudio","layout.json");
        public static string Root { get { return Path.Combine(Path.GetDirectoryName(Path.GetFullPath(Profile)),"addons"); } }
        public static T Read<T>(string p) { return Json.Deserialize<T>(File.ReadAllText(p,Utf8)); }
        public static string Hash(string path) {
            using(var sha=SHA256.Create()) using(var s=File.OpenRead(path)) return BitConverter.ToString(sha.ComputeHash(s)).Replace("-","").ToLowerInvariant();
        }
        public static void Write(string path,string contents) {
            Directory.CreateDirectory(Path.GetDirectoryName(Path.GetFullPath(path))); string tmp=path+"."+Guid.NewGuid().ToString("N")+".tmp";
            File.WriteAllText(tmp,contents,Utf8);
            try {
                for (int i=0;;i++) try { if(File.Exists(path)) File.Replace(tmp,path,null); else File.Move(tmp,path); break; }
                    catch(IOException) { if(i>=4) throw; Thread.Sleep(15); }
            } finally { if(File.Exists(tmp)) File.Delete(tmp); }
        }
        // The runtime reads at most 1 MiB of profile (Studio refuses the same), so never write more.
        public const int ProfileLimit=1048576;
        public static void WriteProfile(string contents) {
            if(Utf8.GetByteCount(contents)>ProfileLimit) throw new InvalidDataException("The layout would exceed 1 MB, which Desktop Studio cannot load. Remove some widgets first.");
            Write(Profile,contents);
        }
        // Read, change and write the profile, starting over when another program saved it meanwhile.
        public static void UpdateProfile(Func<Dictionary<string,object>,bool> change) {
            for(int attempt=0;attempt<4;attempt++) {
                string before=File.ReadAllText(Profile,Utf8);
                var model=Json.Deserialize<Dictionary<string,object>>(before);
                if(model==null) throw new InvalidDataException("Apply a valid desktop layout in Studio first.");
                if(!change(model)) return;
                string after=Json.Serialize(model);
                if(File.ReadAllText(Profile,Utf8)!=before) continue;
                WriteProfile(after);
                return;
            }
            throw new IOException("The layout kept changing during the update. Try again.");
        }
        public static Settings Load() { var p=Path.Combine(Root,"settings.json"); return File.Exists(p)?Read<Settings>(p):new Settings(); }
        public static void Save(Settings s) { Write(Path.Combine(Root,"settings.json"),Json.Serialize(s)); }
        public static string InstalledDir(Installed p) {
            p.manifest.Validate();
            if (!Regex.IsMatch(p.hash??"","^[a-f0-9]{64}$")) throw new InvalidDataException("Invalid package digest.");
            return Path.Combine(Root,"packages",p.manifest.id,p.hash);
        }
        public static Feed Catalog(string folder,string channel) {
            if(channel!="isolated" && channel!="native") throw new InvalidDataException("Unknown catalog.");
            var p=Path.Combine(folder,channel+".json"); var contents=File.ReadAllBytes(p);
            using(var key=new RSACryptoServiceProvider()) {
                key.PersistKeyInCsp=false; key.FromXmlString(File.ReadAllText(Path.Combine(Bin,"catalog","publisher.pub")));
                if(!key.VerifyData(contents,"SHA256",Convert.FromBase64String(File.ReadAllText(p+".sig")))) throw new InvalidDataException("Catalog signature does not match this publisher.");
            }
            var f=Json.Deserialize<Feed>(Utf8.GetString(contents).TrimStart('\uFEFF'));
            if(f.api!=1 || f.channel!=channel || f.packages==null) throw new InvalidDataException("Incorrect catalog channel.");
            foreach(var item in f.packages) {
                item.manifest.Validate();
                if(item.manifest.kind!=channel || !Regex.IsMatch(item.sha256??"","^[a-f0-9]{64}$") ||
                    !Regex.IsMatch(item.file??"","^[a-z0-9.-]+[.]dsaddon$") || item.file.Contains("..")) throw new InvalidDataException("Invalid catalog package.");
            }
            return f;
        }
        public static Manifest Inspect(string path) {
            if(new FileInfo(path).Length>16*1024*1024) throw new InvalidDataException("Package exceeds 16 MiB.");
            using(var zip=ZipFile.OpenRead(path)) {
                var index=zip.GetEntry("manifest.json"); if(index==null || index.Length>32768) throw new InvalidDataException("Missing or oversized manifest.");
                Manifest m; using(var sr=new StreamReader(index.Open())) m=Json.Deserialize<Manifest>(sr.ReadToEnd());
                m.Validate();
                if(zip.Entries.Count!=2 || zip.Entries.Count(e=>e.FullName==m.entry)!=1 || zip.GetEntry(m.entry).Length>16*1024*1024) throw new InvalidDataException("Expected only manifest and widget entry.");
                if (m.IsTheme()) { var theme=zip.GetEntry(m.entry); using(var stream=theme.Open()) Themes.Read(stream,theme.Length); }
                return m;
            }
        }
        public static Installed Install(string path,Settings s,Package expected=null) {
            Directory.CreateDirectory(Root);
            string staging=Path.Combine(Root,"stage-"+Guid.NewGuid().ToString("N"));
            Directory.CreateDirectory(staging);
            try {
                var archive=Path.Combine(staging,"archive.dsaddon"); File.Copy(path,archive); var hash=Hash(archive); var m=Inspect(archive);
                if(expected!=null && (expected.sha256!=hash || !m.Matches(expected.manifest))) throw new InvalidDataException("Package or permissions changed before installation.");
                s=Load();
                if(m.kind=="native" && !s.allowNative) throw new InvalidOperationException("Enable native extensions in Experimental first.");
                var item=new Installed{manifest=m,hash=hash}; var destination=InstalledDir(item);
                using(var zip=ZipFile.OpenRead(archive)) zip.GetEntry(m.entry).ExtractToFile(Path.Combine(staging,m.entry));
                File.Delete(archive);
                Directory.CreateDirectory(Path.GetDirectoryName(destination)); if(!Directory.Exists(destination)) Directory.Move(staging,destination);
                Installed last; if(s.installed.TryGetValue(m.id,out last) && last.hash!=hash) s.previous[m.id]=last;
                s.installed[m.id]=item; Save(s); return item;
            } finally { if(Directory.Exists(staging)) Directory.Delete(staging,true); }
        }
        public static string Arg(string value) {
            if(value.IndexOf('"')>=0) throw new ArgumentException("Invalid argument");
            return "\""+value.TrimEnd('\\')+"\"";
        }
    }
}
