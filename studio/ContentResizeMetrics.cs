using System;
using System.Collections.Generic;
using System.ComponentModel;
using System.Diagnostics;
using System.IO;
using System.Linq;
using System.Text;
using System.Threading.Tasks;
using System.Web.Script.Serialization;
using Json = System.Collections.Generic.Dictionary<string, object>;

namespace DesktopStudio
{
    internal static class ContentResizeMetrics
    {
        // Snap stops and artwork read the same immutable snapshot on the UI thread.
        static string[] gpuNames=new string[0];
        internal static string[] GpuNames { get { return gpuNames; } }
        static Task<string[]> pending;

        internal static void Invalidate() { pending=null; }

        internal static void LoadForExport()
        {
            var names=ReadAdapterNames();
            if(names!=null)gpuNames=names;
        }

        internal static async Task<bool> Load()
        {
            var request=pending ?? (pending=Task.Run((Func<string[]>)ReadAdapterNames));
            var names=await request;
            if(request!=pending)return false;
            if(names==null){pending=null;return false;}
            if(GpuNames.SequenceEqual(names))return false;
            gpuNames=names;
            return true;
        }

        internal static string[] ReadAdapterNames()
        {
            var path=Path.Combine(AppDomain.CurrentDomain.BaseDirectory,"Runtime.exe");
            if(!File.Exists(path))return null;
            // The fallback flag also keeps an older side-by-side binary in command-line mode.
            var info=new ProcessStartInfo(path,"--list-graphics-adapters --self-test"){
                UseShellExecute=false,CreateNoWindow=true,RedirectStandardOutput=true,
                StandardOutputEncoding=Encoding.UTF8
            };
            try{
                using(var process=Process.Start(info)){
                    if(process==null)return null;
                    var output=process.StandardOutput.ReadToEndAsync();
                    if(!process.WaitForExit(5000)){process.Kill();return null;}
                    if(process.ExitCode!=0)return null;
                    return new JavaScriptSerializer().Deserialize<string[]>(output.GetAwaiter().GetResult());
                }
            }catch(Win32Exception){return null;}
             catch(IOException){return null;}
             catch(ArgumentException){return null;}
             catch(InvalidOperationException){return null;}
        }
    }

    internal sealed partial class Editor
    {
        bool inventoryRequested,inventoryPaintPending;

        void FinishInventoryPaint()
        {
            if(!inventoryPaintPending || !window.IsVisible || drag!=null || marquee!=null)return;
            window.Dispatcher.BeginInvoke((Action)delegate{
                if(inventoryPaintPending && window.IsVisible && drag==null && marquee==null)Paint();
            });
        }

        internal void LoadExportInventory()
        {
            if(Format.Each(layout).Any(w=>DisplayOf(w)==MonitorIndex && Format.B(w,"enabled",true) &&
                (Format.S(w,"type")=="gpu" || Format.S(w,"type")=="system")))
                ContentResizeMetrics.LoadForExport();
        }

        bool RefreshPreviewTaskCount()
        {
            if(test || !window.IsVisible || drag!=null && drag.Moving)return false;
            int count=BarPreviewSizing.ExampleApps.Length;
            if(MonitorIndex<monitors.Length && Format.Each(layout).Any(w=>DisplayOf(w)==MonitorIndex &&
                Format.S(w,"type")=="tasks" && Format.B(w,"enabled",true))){
                var b=monitors[MonitorIndex].Bounds;
                count=StudioTray.PreviewTaskGroupCount(MonitorFromPoint(new System.Drawing.Point(b.Left+1,b.Top+1),2));
            }
            bool changed=BarPreviewSizing.PreviewAppCount!=count;
            BarPreviewSizing.PreviewAppCount=count;
            return changed;
        }

        async void LoadPreviewInventory(IEnumerable<Json> widgets)
        {
            if(test || inventoryRequested || !window.IsVisible ||
                !widgets.Any(w=>Format.S(w,"type")=="gpu" || Format.S(w,"type")=="system"))return;
            inventoryRequested=true;
            if(await ContentResizeMetrics.Load())inventoryPaintPending=true;
            FinishInventoryPaint();
        }
    }
}
