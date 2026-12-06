using System;
using System.Diagnostics;
using System.IO;
using System.Windows.Automation;
using System.Windows.Controls;
using Microsoft.Win32;

namespace DesktopStudio
{
    // The sign-in entry that Task Manager lists under Startup apps: a "Desktop Studio" shortcut in the
    // Startup folder (Task Manager on 26H2 did not list the older Run entry). Task Manager records its
    // own enable or disable choice under StartupApproved\StartupFolder: a first byte of 2 is enabled
    // and 3 is disabled. Turning the setting off writes a disabled record, exactly as Task Manager does.
    internal static class SignInStartup
    {
        const string RunPath=@"Software\Microsoft\Windows\CurrentVersion\Run";
        const string RunApprovedPath=@"Software\Microsoft\Windows\CurrentVersion\Explorer\StartupApproved\Run";
        const string ApprovedPath=@"Software\Microsoft\Windows\CurrentVersion\Explorer\StartupApproved\StartupFolder";
        const string RunName="Desktop Studio";
        const string LinkName="Desktop Studio.lnk";
        internal static string Folder{get{return AppDomain.CurrentDomain.BaseDirectory;}}
        internal static string Command{get{return "\""+Path.Combine(Folder,"Runtime.exe")+"\" --startup";}}
        static string LinkPath{get{return Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.Startup),LinkName);}}
        internal static bool Installed{get{return File.Exists(Path.Combine(Folder,"Setup.exe")) && File.Exists(Path.Combine(Folder,".desktop-studio-install"));}}
        // A Startup folder shortcut runs unless a disabled record says otherwise.
        internal static bool ApprovedFlag(byte[] data){return data==null || data.Length==0 || (data[0]&1)==0;}
        internal static bool Enabled()
        {
            if(!File.Exists(LinkPath))return false;
            using(var approved=Registry.CurrentUser.OpenSubKey(ApprovedPath))
                return ApprovedFlag(approved==null?null:approved.GetValue(LinkName) as byte[]);
        }
        internal static void Set(bool on)
        {
            if(on && !File.Exists(LinkPath)){
                Type type=Type.GetTypeFromProgID("WScript.Shell");object shell=Activator.CreateInstance(type);
                const System.Reflection.BindingFlags call=System.Reflection.BindingFlags.InvokeMethod,put=System.Reflection.BindingFlags.SetProperty;
                object link=type.InvokeMember("CreateShortcut",call,null,shell,new object[]{LinkPath});
                Type lt=link.GetType();
                lt.InvokeMember("TargetPath",put,null,link,new object[]{Path.Combine(Folder,"Runtime.exe")});
                lt.InvokeMember("Arguments",put,null,link,new object[]{"--startup"});
                lt.InvokeMember("WorkingDirectory",put,null,link,new object[]{Folder.TrimEnd('\\')});
                lt.InvokeMember("Description",put,null,link,new object[]{"Desktop Studio widgets and bars"});
                lt.InvokeMember("IconLocation",put,null,link,new object[]{Path.Combine(Folder,"Studio.exe")+",0"});
                lt.InvokeMember("Save",call,null,link,null);
            }
            using(var approved=Registry.CurrentUser.CreateSubKey(ApprovedPath))
                approved.SetValue(LinkName,new byte[]{(byte)(on?2:3),0,0,0,0,0,0,0,0,0,0,0},RegistryValueKind.Binary);
            // The older Run entry is retired so it can never start a second copy.
            using(var run=Registry.CurrentUser.OpenSubKey(RunPath,true))if(run!=null)run.DeleteValue(RunName,false);
            using(var approved=Registry.CurrentUser.OpenSubKey(RunApprovedPath,true))if(approved!=null)approved.DeleteValue(RunName,false);
        }
        internal static string UpdateSource()
        {
            using(var key=Registry.CurrentUser.OpenSubKey(@"Software\DesktopStudio"))return key==null?null:key.GetValue("UpdateSource") as string;
        }
        internal static void SelfTest()
        {
            if(!ApprovedFlag(null) || !ApprovedFlag(new byte[]{2,0,0,0}) || ApprovedFlag(new byte[]{3,0,0,0}) || !ApprovedFlag(new byte[]{6}))
                throw new InvalidOperationException("Task Manager's startup choice was read incorrectly.");
            if(!Command.EndsWith("Runtime.exe\" --startup",StringComparison.OrdinalIgnoreCase))
                throw new InvalidOperationException("The sign-in entry must start the runtime.");
        }
    }

    internal sealed partial class Editor
    {
        void StartupInspector()
        {
            Section("Startup and updates");
            var startup=new CheckBox{Content="Start with Windows",IsChecked=SignInStartup.Enabled()};
            AutomationProperties.SetName(startup,"Start with Windows");
            startup.Click+=delegate{
                if(building)return;
                try{
                    bool on=startup.IsChecked==true;SignInStartup.Set(on);
                    Note(on?"Desktop Studio starts its widgets when you sign in.":"Desktop Studio no longer starts when you sign in.");
                }catch(Exception e){Refresh();Note("Windows did not accept the startup setting. "+e.GetBaseException().Message);}
            };
            Side.Children.Add(startup);
            Explain("Task Manager lists it under Startup apps, where you can also turn it off.");
            if(!SignInStartup.Installed){
                Explain("This portable copy does not update itself. Install it with DesktopStudioSetup.exe to get updates at sign-in.");
                return;
            }
            string source=SignInStartup.UpdateSource();
            Explain(String.IsNullOrEmpty(source)?"No update source is set yet. Run a newer installer once to set it.":
                "Checks for updates at sign-in from "+source+".");
            Button("Check for updates now",()=>{
                try{Process.Start(new ProcessStartInfo(Path.Combine(SignInStartup.Folder,"Setup.exe"),"--check-for-updates"){UseShellExecute=false});Note("Checking for updates…");}
                catch(Exception e){Note("Could not start the update check. "+e.GetBaseException().Message);}
            });
        }
    }
}
