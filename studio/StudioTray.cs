using System;
using System.ComponentModel;
using System.Drawing;
using System.IO;
using System.Reflection;
using System.Runtime.InteropServices;
using System.Security.Cryptography;
using System.Text;
using System.Threading;
using System.Windows;
using System.Windows.Interop;
using Forms = System.Windows.Forms;

namespace DesktopStudio
{
    internal sealed class StudioTray : Forms.NativeWindow, IDisposable
    {
        const int TrayCallback = 0x8000 + 71, WindowCommand = 0x0111, ContextMenu = 0x007B;
        const int Select = 0x0400, KeySelect = 0x0401, OpenCommand = 1, QuitCommand = 2;
        const uint AddIcon = 0, ModifyIcon = 1, DeleteIcon = 2, SetVersion = 4;
        static readonly uint showEditor = RegisterWindowMessage("DesktopStudio.ShowEditor.1");
        static readonly uint closeEditor = RegisterWindowMessage("DesktopStudio.CloseEditor.1");
        static readonly uint editorOnline = RegisterWindowMessage("DesktopStudio.Tray.EditorOnline.1");
        static readonly uint editorOffline = RegisterWindowMessage("DesktopStudio.Tray.EditorOffline.1");
        static readonly uint editorQuit = RegisterWindowMessage("DesktopStudio.Tray.EditorQuit.1");
        // The runtime loaded a new tray hook into Explorer: add the icon again so the hook (and the
        // QML shells' tray that it feeds) learns it (runtime\tray.hpp RuntimeTray::reannounce).
        static readonly uint reannounce = RegisterWindowMessage("DesktopStudio.Tray.Reannounce.1");
        // The menu of the icon, shared with the runtime's own icon (runtime\tray.hpp menuItems).
        internal const string OpenLabel = "Open Studio", ExitLabel = "Exit Desktop Studio";
        const string inspectorDemandName = "DesktopStudio.MediaInspector.1";
        static readonly uint inspectorChanged = RegisterWindowMessage(inspectorDemandName);
        int inspectorDemand;
        static readonly uint taskbarCreated = RegisterWindowMessage("TaskbarCreated");
        static readonly string executable = Assembly.GetExecutingAssembly().Location;
        static readonly string runtime = Path.Combine(Path.GetDirectoryName(executable), "Runtime.exe");
        const string iconReady = "DesktopStudio.Tray.IconReady.1";
        Window window;
        WindowState restoreState;
        Icon icon;
        bool registered, versionFour, disposing, restoring, readyForInput, pendingClose, pendingShow;

        // Serialize endpoint creation so simultaneous shortcuts reach the same editor.
        internal static StudioTray Start(string profile, bool closeOnly)
        {
            return Start(profile, closeOnly, null);
        }

        // "Edit in Desktop Studio" from a runtime widget: --select <widgetId>. A running editor gets the
        // ID through WM_COPYDATA (tagged so other senders are ignored) before it is brought to the front.
        const int CopyData = 0x004A;
        static readonly IntPtr SelectTag = new IntPtr(0x44535331); // "DSS1"
        [StructLayout(LayoutKind.Sequential)] struct CopyDataStruct { public IntPtr Tag; public int Size; public IntPtr Data; }
        internal Action<string> SelectRequested;
        string pendingSelect;

        // Widget IDs are short and plain ("clock-1a2b3c4d"); anything else is refused.
        internal static bool ValidSelectId(string id)
        {
            if(String.IsNullOrEmpty(id) || id.Length > 128) return false;
            foreach(char c in id)
                if(!(c >= 'a' && c <= 'z' || c >= 'A' && c <= 'Z' || c >= '0' && c <= '9' || c == '-' || c == '_' || c == '.' || c == ':')) return false;
            return true;
        }

        // Packs an ID as WM_COPYDATA would carry it; the caller frees Data and the block with FreeSelect.
        internal static IntPtr PackSelect(string id)
        {
            byte[] bytes = Encoding.Unicode.GetBytes(id);
            IntPtr data = Marshal.AllocHGlobal(Math.Max(1, bytes.Length));
            Marshal.Copy(bytes, 0, data, bytes.Length);
            var block = new CopyDataStruct { Tag = SelectTag, Size = bytes.Length, Data = data };
            IntPtr pointer = Marshal.AllocHGlobal(Marshal.SizeOf(typeof(CopyDataStruct)));
            Marshal.StructureToPtr(block, pointer, false);
            return pointer;
        }
        internal static void FreeSelect(IntPtr pointer)
        {
            if(pointer == IntPtr.Zero) return;
            var block = (CopyDataStruct)Marshal.PtrToStructure(pointer, typeof(CopyDataStruct));
            Marshal.FreeHGlobal(block.Data); Marshal.FreeHGlobal(pointer);
        }
        // The widget ID in a WM_COPYDATA block, or null when it is not a valid Studio selection.
        internal static string UnpackSelect(IntPtr pointer)
        {
            if(pointer == IntPtr.Zero) return null;
            var block = (CopyDataStruct)Marshal.PtrToStructure(pointer, typeof(CopyDataStruct));
            if(block.Tag != SelectTag || block.Size <= 0 || block.Size > 256 || (block.Size & 1) != 0 || block.Data == IntPtr.Zero) return null;
            var bytes = new byte[block.Size];
            Marshal.Copy(block.Data, bytes, 0, block.Size);
            string id = Encoding.Unicode.GetString(bytes);
            return ValidSelectId(id) ? id : null;
        }

        internal static StudioTray Start(string profile, bool closeOnly, string selectId)
        {
            if(!ValidSelectId(selectId)) selectId = null;
            string title = "Desktop Studio Editor | " + executable + " | " + profile;
            string key;
            using(var sha = SHA256.Create())
                key = BitConverter.ToString(sha.ComputeHash(Encoding.Unicode.GetBytes(title.ToUpperInvariant()))).Replace("-", "");
            using(var gate = new Mutex(false, @"Local\DesktopStudio.Editor." + key)) {
                try {
                    if(!gate.WaitOne(5000)) throw new TimeoutException("Desktop Studio is still starting. Try opening it again.");
                } catch(AbandonedMutexException) { /* The abandoned gate is now ours. */ }
                try {
                    IntPtr previous = IntPtr.Zero;
                    while((previous = FindWindowEx(IntPtr.Zero,previous,null,title)) != IntPtr.Zero) {
                        uint pid;
                        if(!OwnedBy(previous,executable,out pid)) continue;
                        if(!closeOnly) AllowSetForegroundWindow(pid);
                        if(!closeOnly && selectId != null) {
                            IntPtr packed = PackSelect(selectId);
                            try { UIntPtr ignored; SendMessageTimeout(previous,CopyData,IntPtr.Zero,packed,2,3000,out ignored); }
                            finally { FreeSelect(packed); }
                        }
                        if(PostMessage(previous,closeOnly ? closeEditor : showEditor,IntPtr.Zero,IntPtr.Zero)) return null;
                        if(IsWindow(previous)) throw new Win32Exception(Marshal.GetLastWin32Error());
                    }
                    if(closeOnly) return null;
                    var tray = new StudioTray();
                    tray.CreateHandle(new Forms.CreateParams { Caption=title, Style=unchecked((int)0x80000000), ExStyle=0x80 });
                    return tray;
                } finally { gate.ReleaseMutex(); }
            }
        }

        internal void Attach(Window editor)
        {
            window = editor;
            restoreState = editor.WindowState == WindowState.Maximized ? WindowState.Maximized : WindowState.Normal;
            icon = Icon.ExtractAssociatedIcon(executable) ?? (Icon)SystemIcons.Application.Clone();
            RegisterIcon();
            editor.StateChanged += StateChanged;
            editor.Loaded += EditorLoaded;
        }

        void EditorLoaded(object sender, RoutedEventArgs args)
        {
            window.Loaded -= EditorLoaded;
            readyForInput = true;
            if(pendingSelect != null && SelectRequested != null) { SelectRequested(pendingSelect); pendingSelect = null; }
            if(pendingClose) window.Dispatcher.BeginInvoke((Action)window.Close);
            else if(pendingShow) Restore();
        }

        void CloseEditor()
        {
            if(readyForInput) window.Close();
            else pendingClose = true;
        }

        void StateChanged(object sender, EventArgs args)
        {
            if(restoring) return;
            if(window.WindowState == WindowState.Minimized) {
                if(registered) window.Hide();
            } else restoreState = window.WindowState;
        }

        void Restore()
        {
            if(disposing) return;
            if(!readyForInput) { pendingShow = true; return; }
            var hwnd = new WindowInteropHelper(window).Handle;
            if(!window.IsVisible || window.WindowState == WindowState.Minimized || IsIconic(hwnd)) {
                restoring = true;
                try {
                    if(!window.IsVisible) window.Show();
                    // The display it was on may have been unplugged while the editor sat in the tray.
                    if(restoreState == WindowState.Normal) EditorPlacement.KeepOnScreen(window);
                    window.WindowState = restoreState;
                    // WPF can retain the native HWND's minimized placement across Hide/Show.
                    ShowWindow(hwnd,restoreState == WindowState.Maximized ? 3 : 1);
                } finally { restoring = false; }
            }
            window.Activate();
            SetForegroundWindow(hwnd);
        }

        void RegisterIcon()
        {
            var data = IconData();
            data.Flags = 1 | 2 | 4 | 0x80; // callback, icon, tooltip, and standard tooltip on version 4
            data.Callback = TrayCallback;
            data.Icon = icon.Handle;
            data.Tip = "Desktop Studio";
            bool wasRegistered = registered;
            registered = Shell_NotifyIcon(AddIcon,ref data) || Shell_NotifyIcon(ModifyIcon,ref data);
            data.Version = 4;
            versionFour = registered && Shell_NotifyIcon(SetVersion,ref data);
            if(registered && !wasRegistered) {
                SetProp(Handle,iconReady,new IntPtr(1));
                NotifyRuntime(editorOnline);
            } else if(!registered && wasRegistered) {
                RemoveProp(Handle,iconReady);
                NotifyRuntime(editorOffline);
            }
        }

        TrayIconData IconData()
        {
            return new TrayIconData { Size = (uint)Marshal.SizeOf(typeof(TrayIconData)), Window = Handle, Id = 1 };
        }

        protected override void WndProc(ref Forms.Message m)
        {
            uint msg = (uint)m.Msg;
            if(msg == showEditor) { Restore(); return; }
            if(m.Msg == CopyData && !disposing) {
                string id = UnpackSelect(m.LParam);
                if(id != null) {
                    m.Result = new IntPtr(1);
                    if(SelectRequested != null && readyForInput) { var select = SelectRequested; window.Dispatcher.BeginInvoke((Action)delegate { select(id); }); }
                    else pendingSelect = id;
                    return;
                }
            }
            if(msg == closeEditor || msg == 0x0010) { CloseEditor(); return; }
            if(msg == reannounce && reannounce != 0 && icon != null && !disposing) {
                if(registered) { var data=IconData(); Shell_NotifyIcon(DeleteIcon,ref data); }
                RegisterIcon();
                return;
            }
            if(msg == taskbarCreated && icon != null && !disposing) {
                RegisterIcon();
                if(window.WindowState == WindowState.Minimized) {
                    if(registered) window.Hide();
                    else if(!window.IsVisible) window.Show();
                }
                return;
            }
            if(m.Msg == TrayCallback && !disposing) {
                int notification = (int)(m.LParam.ToInt64() & 0xffff);
                if(notification == Select || notification == KeySelect || (!versionFour && notification == 0x0202)) Restore();
                else if(notification == ContextMenu || (!versionFour && notification == 0x0205)) {
                    long point = m.WParam.ToInt64();
                    var position = new System.Drawing.Point((short)(point & 0xffff),(short)((point >> 16) & 0xffff));
                    if(!versionFour || (position.X == -1 && position.Y == -1)) position = Forms.Cursor.Position;
                    OpenMenu(position);
                }
                return;
            }
            if(m.Msg == WindowCommand && m.LParam == IntPtr.Zero && window != null && !disposing) {
                long command = m.WParam.ToInt64();
                if(command == OpenCommand) { Restore(); return; }
                if(command == QuitCommand) { ExitDesktopStudio(); return; }
            }
            base.WndProc(ref m);
        }

        // Exit Desktop Studio: the runtime runs its clean exit (QML shells stopped, Windows' taskbar and
        // its auto-hide restored, helpers stopped), then the editor closes. Also Studio's own Exit button.
        internal void ExitDesktopStudio()
        {
            if(window == null || disposing) return;
            if(NotifyRuntime(editorQuit)) CloseEditor();
            else {
                Restore();
                MessageBox.Show(window,"The desktop widgets did not respond. Try Exit Desktop Studio again.","Desktop Studio",MessageBoxButton.OK,MessageBoxImage.Warning);
            }
        }

        void OpenMenu(System.Drawing.Point position)
        {
            IntPtr menu = CreatePopupMenu();
            if(menu == IntPtr.Zero) return;
            try {
                AppendMenu(menu,0,(UIntPtr)OpenCommand,OpenLabel);
                SetMenuDefaultItem(menu,OpenCommand,false);
                AppendMenu(menu,0x0800,UIntPtr.Zero,null);
                AppendMenu(menu,0,(UIntPtr)QuitCommand,ExitLabel);
                SetForegroundWindow(Handle);
                TrackPopupMenuEx(menu,0x0002,position.X,position.Y,Handle,IntPtr.Zero);
                PostMessage(Handle,0,IntPtr.Zero,IntPtr.Zero);
            } finally { DestroyMenu(menu); }
        }

        // The runtime checks both this editor's executable and the complete profile path.
        internal void SetInspectorDemand(int demand)
        {
            if(disposing || demand==inspectorDemand)return;
            if(demand==0)RemoveProp(Handle,inspectorDemandName);
            else if(!SetProp(Handle,inspectorDemandName,new IntPtr(demand)))return;
            inspectorDemand=demand;
            NotifyRuntime(inspectorChanged);
        }

        bool NotifyRuntime(uint message)
        {
            bool responded = true;
            IntPtr found = IntPtr.Zero;
            while((found = FindWindowEx(IntPtr.Zero,found,"DesktopStudio.Runtime.Control.1","Desktop Studio Runtime")) != IntPtr.Zero) {
                uint pid;
                if(!OwnedBy(found,runtime,out pid)) continue;
                if(message == editorOffline || message == inspectorChanged) PostMessage(found,message,Handle,IntPtr.Zero);
                else {
                    UIntPtr result;
                    if(SendMessageTimeout(found,message,Handle,IntPtr.Zero,2,1500,out result)==IntPtr.Zero && IsWindow(found))
                        responded = false;
                }
            }
            return responded;
        }

        // A runtime from another folder (a development build or an older install) would ignore this
        // editor, so its preview fell back to example data and showed a different arrangement.
        // Start this installation's runtime instead; it takes over from the other copy.
        // Only the installed copy adopts automatically: opening a development or other copy of Studio
        // never swaps out the user's running shell (its runtime also refuses without --takeover).
        internal static bool AdoptForeignRuntime(string profile)
        {
            string installed=Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData),"Programs","DesktopStudio");
            if(!String.Equals(Path.GetFullPath(Path.GetDirectoryName(runtime)).TrimEnd('\\'),Path.GetFullPath(installed).TrimEnd('\\'),StringComparison.OrdinalIgnoreCase))return false;
            IntPtr found=IntPtr.Zero;bool foreign=false;
            while((found=FindWindowEx(IntPtr.Zero,found,"DesktopStudio.Runtime.Control.1","Desktop Studio Runtime"))!=IntPtr.Zero){
                uint pid;
                if(OwnedBy(found,runtime,out pid))return false;
                if(pid!=0)foreign=true;
            }
            if(!foreign || !File.Exists(runtime))return false;
            try{System.Diagnostics.Process.Start(new System.Diagnostics.ProcessStartInfo(runtime,"--profile \""+profile.Replace("\"","")+"\""){UseShellExecute=false});return true;}
            catch(Exception){return false;}
        }

        // Whether this installation's desktop runtime is running (Studio's header shows it).
        internal static bool RuntimeRunning()
        {
            IntPtr found=IntPtr.Zero;
            while((found=FindWindowEx(IntPtr.Zero,found,"DesktopStudio.Runtime.Control.1","Desktop Studio Runtime"))!=IntPtr.Zero){
                uint pid;
                if(OwnedBy(found,runtime,out pid))return true;
            }
            return false;
        }

        internal static int PreviewTaskGroupCount(IntPtr monitor)
        {
            string executable=Path.Combine(AppDomain.CurrentDomain.BaseDirectory,"Runtime.exe");
            IntPtr found=IntPtr.Zero;
            while((found=FindWindowEx(IntPtr.Zero,found,"DesktopStudio.Runtime.Control.1","Desktop Studio Runtime"))!=IntPtr.Zero){
                uint pid;
                if(!OwnedBy(found,executable,out pid))continue;
                UIntPtr result;
                if(SendMessageTimeout(found,0x8008,monitor,IntPtr.Zero,2,100,out result)!=IntPtr.Zero){
                    ulong encoded=result.ToUInt64();
                    if(encoded>=1 && encoded<=8193)return (int)encoded-1;
                }
            }
            return BarPreviewSizing.ExampleApps.Length;
        }

        static bool OwnedBy(IntPtr hwnd,string expected,out uint pid)
        {
            GetWindowThreadProcessId(hwnd,out pid);
            if(pid == 0) return false;
            IntPtr process = OpenProcess(0x1000,false,pid);
            if(process == IntPtr.Zero) return false;
            try {
                var name = new StringBuilder(32768);
                int size = name.Capacity;
                return QueryFullProcessImageName(process,0,name,ref size) &&
                    String.Equals(name.ToString(),expected,StringComparison.OrdinalIgnoreCase);
            } finally { CloseHandle(process); }
        }

        public void Dispose()
        {
            if(disposing) return;
            disposing = true;
            if(window != null) { window.StateChanged -= StateChanged; window.Loaded -= EditorLoaded; }
            if(registered) { var data=IconData(); Shell_NotifyIcon(DeleteIcon,ref data); }
            if(Handle != IntPtr.Zero) {
                RemoveProp(Handle,iconReady);
                if(registered) NotifyRuntime(editorOffline);
                DestroyHandle();
            }
            if(icon != null) icon.Dispose();
        }

        [StructLayout(LayoutKind.Sequential,CharSet=CharSet.Unicode)]
        struct TrayIconData
        {
            public uint Size;
            public IntPtr Window;
            public uint Id, Flags, Callback;
            public IntPtr Icon;
            [MarshalAs(UnmanagedType.ByValTStr,SizeConst=128)] public string Tip;
            public uint State, StateMask;
            [MarshalAs(UnmanagedType.ByValTStr,SizeConst=256)] public string Info;
            public uint Version;
            [MarshalAs(UnmanagedType.ByValTStr,SizeConst=64)] public string InfoTitle;
            public uint InfoFlags;
            public Guid Guid;
            public IntPtr BalloonIcon;
        }
        [DllImport("shell32.dll",CharSet=CharSet.Unicode)] static extern bool Shell_NotifyIcon(uint message,ref TrayIconData data);
        [DllImport("user32.dll",CharSet=CharSet.Unicode)] static extern uint RegisterWindowMessage(string name);
        [DllImport("user32.dll",CharSet=CharSet.Unicode)] static extern IntPtr FindWindowEx(IntPtr parent,IntPtr after,string cls,string title);
        [DllImport("user32.dll",SetLastError=true)] static extern bool PostMessage(IntPtr hwnd,uint message,IntPtr wParam,IntPtr lParam);
        [DllImport("user32.dll")] static extern IntPtr SendMessageTimeout(IntPtr hwnd,uint message,IntPtr wParam,IntPtr lParam,uint flags,uint timeout,out UIntPtr result);
        [DllImport("user32.dll")] static extern uint GetWindowThreadProcessId(IntPtr hwnd,out uint pid);
        [DllImport("user32.dll")] static extern bool AllowSetForegroundWindow(uint pid);
        [DllImport("user32.dll")] static extern bool SetForegroundWindow(IntPtr hwnd);
        [DllImport("user32.dll")] static extern bool IsWindow(IntPtr hwnd);
        [DllImport("user32.dll")] static extern bool IsIconic(IntPtr hwnd);
        [DllImport("user32.dll")] static extern bool ShowWindow(IntPtr hwnd,int command);
        [DllImport("user32.dll",CharSet=CharSet.Unicode)] static extern bool SetProp(IntPtr hwnd,string key,IntPtr value);
        [DllImport("user32.dll",CharSet=CharSet.Unicode)] static extern IntPtr RemoveProp(IntPtr hwnd,string key);
        [DllImport("kernel32.dll")] static extern IntPtr OpenProcess(uint access,bool inherit,uint pid);
        [DllImport("kernel32.dll",CharSet=CharSet.Unicode)] static extern bool QueryFullProcessImageName(IntPtr process,uint flags,StringBuilder name,ref int size);
        [DllImport("kernel32.dll")] static extern bool CloseHandle(IntPtr handle);
        [DllImport("user32.dll")] static extern IntPtr CreatePopupMenu();
        [DllImport("user32.dll",CharSet=CharSet.Unicode)] static extern bool AppendMenu(IntPtr menu,uint flags,UIntPtr id,string text);
        [DllImport("user32.dll")] static extern bool SetMenuDefaultItem(IntPtr menu,uint item,bool byPosition);
        [DllImport("user32.dll")] static extern bool TrackPopupMenuEx(IntPtr menu,uint flags,int x,int y,IntPtr owner,IntPtr parameters);
        [DllImport("user32.dll")] static extern bool DestroyMenu(IntPtr menu);
    }
}
