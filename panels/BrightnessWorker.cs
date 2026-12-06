using System;
using System.Diagnostics;
using System.Linq;
using System.Management;
using System.Runtime.InteropServices;
using System.Threading;
using System.Windows.Forms;
namespace DesktopStudio.Panels
{
    internal sealed class BrightnessWorker:NativeWindow,IDisposable
    {
        const int Ready=0x8000+45, Changed=Ready+1, Step=Ready+2;
        [DllImport("user32.dll")] static extern bool PostMessage(IntPtr target,int msg,IntPtr w,IntPtr l);
        [DllImport("user32.dll")] static extern uint GetWindowThreadProcessId(IntPtr target,out uint process);
        readonly IntPtr owner;
        readonly int processId;
        readonly object gate=new object();
        bool busy, refresh, closed; int steps;
        ManagementEventWatcher watcher;
        BrightnessWorker(IntPtr target){owner=target;using(var self=Process.GetCurrentProcess())processId=self.Id;CreateHandle(new CreateParams{Caption="Desktop Studio brightness listener",Parent=new IntPtr(-3)});}
        void Request(int delta){
            lock(gate){if(closed)return;steps=Math.Max(-100,Math.Min(100,steps+delta));refresh=true;if(busy)return;busy=true;}
            ThreadPool.QueueUserWorkItem(delegate{
                for(;;){
                    int change;lock(gate){if(!refresh || closed){busy=false;return;}change=steps;steps=0;refresh=false;}
                    int value=-1;
                    try{
                        var display=IndicatorBrightness.Read().FirstOrDefault();
                        if(display!=null){
                            if(change!=0){var level=IndicatorBrightness.SupportedLevel(display.Value+change,display.Levels);IndicatorBrightness.Set(display,level);value=level;}
                            else value=display.Value;
                        }
                    }catch(ManagementException){continue;}catch(UnauthorizedAccessException){continue;}catch(InvalidOperationException){continue;}catch(COMException){continue;}
                    lock(gate){if(!closed)PostMessage(owner,Changed,new IntPtr(processId),new IntPtr(value));}
                }
            });
        }
        protected override void WndProc(ref Message msg){
            if(msg.Msg==Step){Request(Math.Max(-100,Math.Min(100,msg.WParam.ToInt32())));return;}
            if(msg.Msg==0x10){Application.ExitThread();return;}
            base.WndProc(ref msg);
        }
        public void Dispose(){lock(gate)closed=true;if(watcher!=null)watcher.Dispose();DestroyHandle();}
        internal static int Run(string window,string parent,string stopName){
            long hwnd;int pid;uint actual;
            if(!Int64.TryParse(window,out hwnd)||!Int32.TryParse(parent,out pid)||String.IsNullOrEmpty(stopName))return 2;
            var target=new IntPtr(hwnd);GetWindowThreadProcessId(target,out actual);if(actual!=pid)return 2;
            using(var stop=EventWaitHandle.OpenExisting(stopName))using(var process=Process.GetProcessById(pid))using(var worker=new BrightnessWorker(target)){
                IntPtr handle=worker.Handle;
                var quit=ThreadPool.RegisterWaitForSingleObject(stop,delegate{PostMessage(handle,0x10,IntPtr.Zero,IntPtr.Zero);},null,-1,true);
                try{
                    process.Exited+=delegate{PostMessage(handle,0x10,IntPtr.Zero,IntPtr.Zero);};process.EnableRaisingEvents=true;
                    if(process.HasExited || stop.WaitOne(0))return 0;
                    try{
                        worker.watcher=new ManagementEventWatcher(IndicatorBrightness.Namespace,"SELECT * FROM WmiMonitorBrightnessEvent");
                        worker.watcher.EventArrived+=delegate{worker.Request(0);};worker.watcher.Start();
                    }catch(ManagementException){}catch(UnauthorizedAccessException){}catch(COMException){}
                    PostMessage(target,Ready,new IntPtr(worker.processId),handle);
                    worker.Request(0);Application.Run();
                }finally{quit.Unregister(null);}
            }
            return 0;
        }
    }
}
