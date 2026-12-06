using System;
using System.IO;
using System.IO.Compression;
using System.Linq;
using System.Threading;
using System.Windows.Forms;
namespace DesktopStudio.Addons{
static class Development {
    public static int Watch(string project){
        project=Path.GetFullPath(project);
        var manifestPath=Path.Combine(project,"manifest.json");
        var identity=Files.Read<Manifest>(manifestPath);identity.Validate();
        var approvedEndpoint=identity.endpoint;
        if((identity.capabilities??new string[0]).Contains("https")&&MessageBox.Show("Allow this development project to fetch "+approvedEndpoint+"?","Addon network access",MessageBoxButtons.OKCancel)!=DialogResult.OK)return 1;
        var s=Files.Load();
        if(identity.kind=="native" && (!s.allowNative||MessageBox.Show("Run and reload your local project "+identity.name+" with your Windows account permissions?","Experimental native development",MessageBoxButtons.OKCancel,MessageBoxIcon.Warning)!=DialogResult.OK))
            throw new InvalidOperationException("Approve native development in Experimental first.");
        string before="";using(var signal=new AutoResetEvent(true))
        using(var watcher=new FileSystemWatcher(project)){
            watcher.NotifyFilter=NotifyFilters.LastWrite|NotifyFilters.FileName|NotifyFilters.Size;
            FileSystemEventHandler changed=(o,e)=>signal.Set();watcher.Changed+=changed;watcher.Created+=changed;watcher.Renamed+=(o,e)=>signal.Set();watcher.EnableRaisingEvents=true;
            while(signal.WaitOne()){
                Thread.Sleep(160);while(signal.WaitOne(0)){}
                string archive=Path.Combine(Path.GetTempPath(),"studio-dev-"+Guid.NewGuid().ToString("N")+".dsaddon");
                try{
                    var m=Files.Read<Manifest>(manifestPath);m.Validate();
                    if(m.id!=identity.id||m.kind!=identity.kind||m.IsTheme()!=identity.IsTheme()||m.publisher!=identity.publisher||m.endpoint!=approvedEndpoint||!(m.capabilities??new string[0]).SequenceEqual(identity.capabilities??new string[0]))throw new InvalidDataException("Restart development to change the identity or permissions.");
                    string entry=Path.Combine(project,m.entry), fingerprint=Files.Hash(manifestPath)+Files.Hash(entry);
                    if(fingerprint==before)continue;
                    using(var zip=ZipFile.Open(archive,ZipArchiveMode.Create)){zip.CreateEntryFromFile(manifestPath,"manifest.json");zip.CreateEntryFromFile(entry,m.entry);}
                    Files.Install(archive,Files.Load());if(m.IsTheme())Themes.Apply(m);before=fingerprint;Console.WriteLine("Reloaded "+m.name+" at "+DateTime.Now.ToLongTimeString());
                }catch(Exception ex){Console.Error.WriteLine(ex.GetBaseException().Message);}
                finally{if(File.Exists(archive))File.Delete(archive);}
            }
        }return 0;
    }
}
}
