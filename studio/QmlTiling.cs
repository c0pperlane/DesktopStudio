using System;
using System.Diagnostics;
using System.IO;
using System.Security.Principal;
using System.Threading.Tasks;
using Json = System.Collections.Generic.Dictionary<string, object>;

namespace DesktopStudio
{
    // QML shells' tiling window manager (qmlhost\src\wm): shell.json "tiling" (bool). Without the key QmlHost tiles
    // only imported Hyprland dotfiles (source kind zip/folder whose QML imports Quickshell.Hyprland); this mirrors
    // that rule. QmlHost follows shell.json while running, so no restart is needed. Gaps, borders, layout and binds
    // come from the dotfiles' hypr config, overridable in %USERPROFILE%\.config\qmlhost\tiling.json.
    internal sealed partial class Editor
    {
        internal const string QmlTilingLabel="Tile windows like Hyprland";
        internal const string QmlTilingExplain="While the shell runs, QmlHost arranges windows in Hyprland's dwindle or master layout with the gaps, borders and keybinds from the shell's Hyprland config (Win+arrows to move focus, Win+Shift+arrows to move, Win+Alt+Space to float, Win+drag to move). Every app window tiles; real popups and dialogs float, and Desktop Studio is left alone. Fine-tune in .config\\qmlhost\\tiling.json.";

        internal static bool QmlUsesTiling(QmlShell shell)
        {
            object v;
            if(shell.Manifest!=null && shell.Manifest.TryGetValue("tiling",out v) && v is bool)return (bool)v;
            try{
                object src;string kind="";
                if(shell.Manifest!=null && shell.Manifest.TryGetValue("source",out src) && src is Json)kind=Format.S((Json)src,"kind");
                if(kind!="zip" && kind!="folder")return false;
                if(!Directory.Exists(shell.ConfigDir))return false;
                int n=0;
                foreach(var f in Directory.EnumerateFiles(shell.ConfigDir,"*.qml",SearchOption.AllDirectories)){
                    if(n++>=3000)break;
                    using(var r=new StreamReader(f)){
                        var buf=new char[65536];int len=r.Read(buf,0,buf.Length);
                        if(new string(buf,0,len).Contains("import Quickshell.Hyprland"))return true;
                    }
                }
            }catch(Exception){}
            return false;
        }

        void QmlTilingCheck(QmlShell shell)
        {
            Check(QmlTilingLabel,QmlUsesTiling(shell),v=>{
                try{shell.Manifest["tiling"]=v;QmlShells.Save(shell);
                    Note(v?shell.Name+" tiles your windows while it runs.":shell.Name+" leaves your windows where they are.");}
                catch(Exception e){NoteError("Could not save "+shell.Name+". "+e.GetBaseException().Message);}
            });
            Explain(QmlTilingExplain);
            if(QmlUsesTiling(shell))QmlAdminHelperControls(shell);
        }

        // ---- Elevated helper (qmlhost\src\win\wmhelper.hpp) ----------------------------------------
        // Windows of programs that run as administrator (Task Manager, admin terminals, installers) cannot
        // be moved by QmlHost (UIPI). The opt-in helper is a copy of QmlHostWmHelper.exe in
        // %ProgramFiles%\DesktopStudio\QmlHostWmHelper started by the scheduled task below (highest run
        // level, so no prompt each time); installing and removing it asks for permission once.
        internal const string QmlAdminHelperLabel="Tile admin windows too (Task Manager, admin terminals)";
        internal const string QmlAdminHelperExplain="Installs a helper that runs with admin rights; asks for permission once.";
        internal const string QmlAdminHelperTask="DesktopStudio QmlHost WM helper";
        bool qmlHelperBusy;

        internal static string QmlAdminHelperPath()
        {
            string pf=Environment.GetEnvironmentVariable("ProgramW6432");
            if(String.IsNullOrEmpty(pf))pf=Environment.GetFolderPath(Environment.SpecialFolder.ProgramFiles);
            return Path.Combine(pf,"DesktopStudio","QmlHostWmHelper","QmlHostWmHelper.exe");
        }

        internal static bool QmlAdminHelperInstalled(){try{return File.Exists(QmlAdminHelperPath());}catch(Exception){return false;}}

        // tiling-status.json (written by QmlHost while it tiles): admin windows it could not tile.
        internal static int QmlUntiledAdminWindows(string shellDir,out string helper)
        {
            helper="";
            try{
                string path=Path.Combine(shellDir,"tiling-status.json");
                if(!File.Exists(path))return 0;
                var o=new System.Web.Script.Serialization.JavaScriptSerializer().Deserialize<Json>(File.ReadAllText(path));
                if(o==null)return 0;
                object h;if(o.TryGetValue("helper",out h) && h is string)helper=(string)h;
                object n;if(o.TryGetValue("elevatedUntiled",out n) && n is int)return (int)n;
            }catch(Exception){}
            return 0;
        }

        internal static string QmlAdminStatusLine(int untiled,string helper,bool installed)
        {
            if(untiled<=0)return null;
            string n=untiled==1?"1 admin window can't be tiled":untiled+" admin windows can't be tiled";
            if(!installed)return n+" — enable the helper";
            if(helper=="outdated")return n+" — the helper is out of date; remove it and install it again";
            if(helper=="failed")return n+" — the helper did not start; remove it and install it again";
            return n+" yet — the helper is starting";
        }

        void QmlAdminHelperControls(QmlShell shell)
        {
            string host=QmlShells.FindHost();
            bool installed=QmlAdminHelperInstalled();
            string helper;
            int untiled=QmlUntiledAdminWindows(shell.Dir,out helper);
            if(!installed){
                QmlButton(qmlHelperBusy?"Installing…":QmlAdminHelperLabel,host==null?"Needs QmlHost.":QmlAdminHelperExplain,()=>QmlAdminHelper(true),host!=null && !qmlHelperBusy);
                Explain(QmlAdminHelperExplain);
            }else{
                Explain("Admin windows tile too: the helper is installed and starts with the shell.");
                QmlButton(qmlHelperBusy?"Removing…":"Remove the admin-window helper",host==null?"Needs QmlHost.":"Deletes the helper and its scheduled task; asks for permission once.",
                    ()=>QmlAdminHelper(false),host!=null && !qmlHelperBusy);
            }
            string line=QmlAdminStatusLine(untiled,helper,installed);
            if(line!=null)QmlLine(line,false);
        }

        static string QmlAdminHelperResult(bool install,int code)
        {
            if(code==0)return install?"Admin windows tile too. Task Manager and other admin windows join the layout within a few seconds.":"Removed the admin-window helper.";
            switch(code){
                case 3:return "The helper needs administrator rights, and they were not granted.";
                case 6:return "The permission came from another account. The helper only works for an administrator account signing in itself.";
                case 7:return "QmlHostCore.exe was not found next to QmlHost.exe.";
                case 8:return "Could not copy the helper to Program Files.";
                case 9:return "Could not create the scheduled task \""+QmlAdminHelperTask+"\".";
                default:return (install?"Installing":"Removing")+" the helper failed (code "+code+").";
            }
        }

        // Called from TestQmlShells (QmlShellsTests.cs): the status line from tiling-status.json (no helper is installed).
        internal void TestQmlAdminHelper(string dir)
        {
            Directory.CreateDirectory(dir);
            string helper;
            QmlCheck(QmlUntiledAdminWindows(dir,out helper)==0 && helper=="","no tiling-status.json: nothing to report");
            File.WriteAllText(Path.Combine(dir,"tiling-status.json"),"{\"elevatedUntiled\": 2, \"helper\": \"not-installed\", \"helperInstalled\": false}");
            int n=QmlUntiledAdminWindows(dir,out helper);
            QmlCheck(n==2 && helper=="not-installed","tiling-status.json is read ("+n+", "+helper+")");
            QmlCheck(QmlAdminStatusLine(n,helper,false)=="2 admin windows can't be tiled — enable the helper","status line without the helper");
            QmlCheck(QmlAdminStatusLine(1,"failed",true)=="1 admin window can't be tiled — the helper did not start; remove it and install it again","status line when the helper failed");
            QmlCheck(QmlAdminStatusLine(0,"connected",true)==null,"no line when every admin window tiles");
            QmlCheck(QmlAdminHelperPath().EndsWith("\\DesktopStudio\\QmlHostWmHelper\\QmlHostWmHelper.exe",StringComparison.OrdinalIgnoreCase),"helper copy lives in Program Files");
        }

        void QmlAdminHelper(bool install)
        {
            if(test){Note("The admin-window helper is not installed in tests.");return;}
            string host=QmlShells.FindHost();
            if(host==null || qmlHelperBusy)return;
            string args=install?"--wm-helper-install --expect-user "+WindowsIdentity.GetCurrent().User.Value:"--wm-helper-uninstall";
            Process p;
            try{
                p=Process.Start(new ProcessStartInfo(host,args){UseShellExecute=true,Verb="runas",WindowStyle=ProcessWindowStyle.Hidden});
            }catch(System.ComponentModel.Win32Exception e){
                if(e.NativeErrorCode==1223){Note(install?"The admin-window helper was not installed.":"The admin-window helper was kept.");return;}
                NoteError("Could not start QmlHost. "+e.Message);return;
            }catch(Exception e){NoteError("Could not start QmlHost. "+e.GetBaseException().Message);return;}
            if(p==null)return;
            qmlHelperBusy=true;RebuildInspector();
            Task.Run(()=>{int code=-1;try{p.WaitForExit(120000);code=p.HasExited?p.ExitCode:-1;}catch(Exception){}return code;})
                .ContinueWith(t=>window.Dispatcher.BeginInvoke((Action)delegate{
                    qmlHelperBusy=false;
                    if(t.Result==0)Note(QmlAdminHelperResult(install,0));else NoteError(QmlAdminHelperResult(install,t.Result));
                    RebuildInspector();
                }));
        }
    }
}
