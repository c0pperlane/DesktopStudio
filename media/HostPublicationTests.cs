using System;
using System.IO;
using System.Threading;
using System.Threading.Tasks;

namespace DesktopStudio.Media
{
    static class HostPublicationTests
    {
        public static void Run()
        {
            TestLockedDemand();
            string folder=Path.Combine(Path.GetTempPath(),"DesktopStudio-media-publish-"+Guid.NewGuid().ToString("N"));
            Directory.CreateDirectory(folder);
            string state=Path.Combine(folder,"state.json");
            File.WriteAllText(state,"{\"status\":\"Connecting\"}");
            try
            {
                using(var host=new Host(folder))
                using(var attempted=new ManualResetEvent(false))
                using(var watcher=new FileSystemWatcher(folder,"*.tmp"))
                {
                    watcher.Deleted+=(sender,args)=>attempted.Set();
                    watcher.EnableRaisingEvents=true;
                    Task<int> worker=null;
                    try
                    {
                        using(File.Open(state,FileMode.Open,FileAccess.Read,FileShare.Read))
                        {
                            worker=Task.Run(()=>host.Run(0));
                            if(!attempted.WaitOne(4000))throw new Exception("Expected a blocked atomic media-state replacement.");
                        }
                        if(!SpinWait.SpinUntil(delegate {
                            try {
                                using(var file=new FileStream(state,FileMode.Open,FileAccess.Read,FileShare.ReadWrite|FileShare.Delete))
                                using(var reader=new StreamReader(file))return reader.ReadToEnd().Contains("\"workerPid\"");
                            }catch(IOException){return false;}
                        },4000))throw new Exception("Media state stayed stale after its lock was released without a new player event.");
                    }
                    finally
                    {
                        if(worker!=null)
                        {
                            Library.Write(Path.Combine(folder,"command.json"),"{\"id\":\"end-fixture\",\"action\":\"stop\"}");
                            if(!worker.Wait(4000))throw new Exception("Media publication fixture did not exit.");
                        }
                    }
                }
            }
            finally {Directory.Delete(folder,true);}
        }

        static bool StateContains(string path,string value)
        {
            try {
                using(var file=new FileStream(path,FileMode.Open,FileAccess.Read,FileShare.ReadWrite|FileShare.Delete))
                using(var reader=new StreamReader(file))return reader.ReadToEnd().Contains(value);
            }catch(IOException){return false;}
        }

        static void TestLockedDemand()
        {
            string folder=Path.Combine(Path.GetTempPath(),"DesktopStudio-demand-"+Guid.NewGuid().ToString("N"));
            Directory.CreateDirectory(folder);
            string demand=Path.Combine(folder,"demand.json"),state=Path.Combine(folder,"state.json");
            File.WriteAllText(demand,"{\"media\":true,\"artwork\":false,\"lyrics\":false,\"online\":false}");
            try {
                using(var host=new Host(folder)){
                    Task<int> worker=null;
                    try {
                        using(File.Open(demand,FileMode.Open,FileAccess.Read,FileShare.None)){
                            worker=Task.Run(()=>host.Run(0));
                            if(!SpinWait.SpinUntil(()=>worker.IsCompleted || StateContains(state,"\"status\":\"Off\""),4000) || worker.IsCompleted)
                                throw new Exception("Worker failed to start while media demand was temporarily unreadable.");
                        }
                        // Releasing a read-only handle does not produce a new file-change notification.
                        if(!SpinWait.SpinUntil(()=>StateContains(state,"\"trackState\""),4000))
                            throw new Exception("Worker lost media demand after the file was unlocked.");
                    }
                    finally {
                        if(worker!=null && !worker.IsCompleted){
                            Library.Write(Path.Combine(folder,"command.json"),"{\"id\":\"end-demand-fixture\",\"action\":\"stop\"}");
                            if(!worker.Wait(4000))throw new Exception("Demand fixture did not exit.");
                        }
                    }
                }
            } finally {Directory.Delete(folder,true);}
        }
    }
}
