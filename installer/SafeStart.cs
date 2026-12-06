using System;
using System.Diagnostics;
using System.IO;
using System.Windows.Forms;
static class SafeStart{
    static void Log(string message){
        try{
            string folder=Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData),"DesktopStudio","logs");
            Directory.CreateDirectory(folder);
            File.AppendAllText(Path.Combine(folder,"safestart.log"),DateTime.Now.ToString("yyyy-MM-dd HH:mm:ss")+" "+message+Environment.NewLine);
        }catch(Exception){}
    }
    static int Run(string exe,string args,int timeout){
        using(var p=Process.Start(new ProcessStartInfo(exe,args){UseShellExecute=false,CreateNoWindow=true})){
            if(!p.WaitForExit(timeout))throw new IOException(Path.GetFileName(exe)+" "+args+" did not finish.");
            return p.ExitCode;
        }
    }
    [STAThread] static int Main(){
        try{
            var dir=AppDomain.CurrentDomain.BaseDirectory;
            // Runtime.exe --stop force-ends a hung runtime. 0: clean; 9: an Explorer taskbar is still
            // hidden, which the taskbar restore below brings back.
            var runtime=Path.Combine(dir,"Runtime.exe");
            if(File.Exists(runtime)){
                int code=Run(runtime,"--stop",30000);
                if(code==9)Log("Runtime.exe --stop left a taskbar hidden (exit 9); restoring it.");
                else if(code!=0)throw new IOException("Runtime.exe could not finish recovery (exit "+code+").");
            }
            var qmlHost=Path.Combine(dir,"QmlHost.exe");
            if(File.Exists(qmlHost)){
                try{
                    int lockCode=Run(qmlHost,"--restore-native-lock",15000);
                    if(lockCode!=0)Log("QmlHost.exe --restore-native-lock exited with "+lockCode+".");
                }catch(Exception ex){Log("QmlHost native lock restore skipped: "+ex.Message);}
            }
            var shell=Path.Combine(dir,"ShellSettings.exe");
            if(File.Exists(shell)){
                int code=Run(shell,"--restore",20000);
                if(code!=0)throw new IOException("ShellSettings.exe could not finish recovery (exit "+code+").");
            }
            Log("Restored the Windows taskbar.");
            return 0;
        }catch(Exception ex){Log("Recovery failed: "+ex.Message);MessageBox.Show(ex.Message,"Restore Windows taskbar");return 1;}
    }
}
