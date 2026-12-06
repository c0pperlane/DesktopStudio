using System;
using System.IO;
using System.Text;
using System.Threading.Tasks;

namespace DesktopStudio
{
    // Unhandled-exception log for Addons.exe and Media.exe (media\build.ps1 compiles this file too):
    // %LOCALAPPDATA%\DesktopStudio\logs\<app>.log, rotated to <app>.1.log past 512 KiB.
    internal static class CrashLog
    {
        internal const long MaxBytes=512*1024;
        internal static string Folder=Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData),"DesktopStudio","logs");
        static readonly object gate=new object();

        internal static string FileFor(string app){return Path.Combine(Folder,app+".log");}

        // Never throws: logging must not turn a handled problem into a crash.
        internal static void Write(string app,string kind,object error)
        {
            try{
                lock(gate){
                    Directory.CreateDirectory(Folder);
                    string file=FileFor(app);
                    var info=new FileInfo(file);
                    if(info.Exists && info.Length>MaxBytes){
                        string old=Path.Combine(Folder,app+".1.log");
                        if(File.Exists(old))File.Delete(old);
                        File.Move(file,old);
                    }
                    var text=new StringBuilder();
                    text.Append(DateTime.Now.ToString("yyyy-MM-dd HH:mm:ss.fff",System.Globalization.CultureInfo.InvariantCulture));
                    text.Append(" [").Append(kind).Append("] pid ").Append(System.Diagnostics.Process.GetCurrentProcess().Id).AppendLine();
                    text.AppendLine(Convert.ToString(error));
                    text.AppendLine();
                    File.AppendAllText(file,text.ToString(),new UTF8Encoding(false));
                }
            }catch(Exception){}
        }

        // Background-thread crashes and unobserved task failures. UI-thread handlers are added by the app.
        internal static void Install(string app)
        {
            AppDomain.CurrentDomain.UnhandledException+=(s,e)=>Write(app,e.IsTerminating?"fatal":"unhandled",e.ExceptionObject);
            TaskScheduler.UnobservedTaskException+=(s,e)=>{Write(app,"unobserved task",e.Exception);e.SetObserved();};
        }

        internal static void SelfTest(string app)
        {
            string saved=Folder;
            Folder=Path.Combine(Path.GetTempPath(),"DesktopStudio-CrashLog-"+Guid.NewGuid().ToString("N"));
            try{
                Write(app,"test",new InvalidOperationException("first"));
                if(!File.ReadAllText(FileFor(app)).Contains("first"))throw new Exception("Crash log entry missing.");
                File.AppendAllText(FileFor(app),new string('x',(int)MaxBytes+1));
                Write(app,"test",new InvalidOperationException("second"));
                string current=File.ReadAllText(FileFor(app));
                if(!current.Contains("second") || current.Contains("first") || !File.Exists(Path.Combine(Folder,app+".1.log")))
                    throw new Exception("Crash log must rotate past "+MaxBytes+" bytes.");
            }finally{
                try{Directory.Delete(Folder,true);}catch(IOException){}catch(UnauthorizedAccessException){}
                Folder=saved;
            }
        }
    }
}
