using System;
using System.Collections;
using System.Collections.Generic;
using System.ComponentModel;
using System.Diagnostics;
using System.Globalization;
using System.IO;
using System.Linq;
using System.Text;
using System.Threading.Tasks;
using System.Web.Script.Serialization;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Controls.Primitives;
using System.Windows.Media;
using Json=System.Collections.Generic.Dictionary<string,object>;

namespace DesktopStudio
{
    // The Fans widget's detection probe: Runtime.exe --probe-fans lists every fan this PC reports
    // (fan_sensors.hpp). Studio runs it once in the background and lists the fans in the inspector.
    internal static class FanProbe
    {
        internal sealed class Fan
        {
            internal string Id="",Label="",Name="",Role="",Source="";
            internal double Rpm=Double.NaN,Percent=Double.NaN;
        }
        internal sealed class Source
        {
            internal string Name="",State="",Detail="";
        }
        internal sealed class Result
        {
            internal readonly List<Fan> Fans=new List<Fan>();
            internal readonly List<string> Defaults=new List<string>();
            internal readonly List<Source> Sources=new List<Source>();
            internal bool Laptop;
            internal string Hint="";
        }

        static Task<Result> pending;
        // The last probe's result, or null while none has finished (tests set a fixture here).
        internal static Result Current;

        internal static Result Parse(string text)
        {
            var root=new JavaScriptSerializer().DeserializeObject(text) as Json;
            if(root==null)throw new FormatException("The fan probe returned no report.");
            var r=new Result{Laptop=Format.B(root,"laptop",false),Hint=Format.S(root,"hint")};
            object raw;
            if(root.TryGetValue("fans",out raw) && raw is IEnumerable)
                foreach(var item in ((IEnumerable)raw).OfType<Json>()){
                    var f=new Fan{Id=Format.S(item,"id"),Label=Format.S(item,"label"),Name=Format.S(item,"name"),
                        Role=Format.S(item,"role"),Source=Format.S(item,"source"),Rpm=Number(item,"rpm"),Percent=Number(item,"percent")};
                    if(f.Id.Length>0)r.Fans.Add(f);
                }
            if(root.TryGetValue("defaults",out raw) && raw is IEnumerable)r.Defaults.AddRange(((IEnumerable)raw).OfType<string>());
            if(root.TryGetValue("providers",out raw) && raw is IEnumerable)
                foreach(var item in ((IEnumerable)raw).OfType<Json>())
                    r.Sources.Add(new Source{Name=Format.S(item,"name"),State=Format.S(item,"state"),Detail=Format.S(item,"detail")});
            return r;
        }
        static double Number(Json o,string key)
        {
            object v;
            if(!o.TryGetValue(key,out v) || v==null)return Double.NaN;
            try{return Convert.ToDouble(v,CultureInfo.InvariantCulture);}catch(FormatException){return Double.NaN;}catch(InvalidCastException){return Double.NaN;}
        }

        // Starts the probe once; done runs on the calling thread's dispatcher when it finishes.
        internal static void Request(Action done)
        {
            if(Current!=null || pending!=null)return;
            var ui=System.Windows.Threading.Dispatcher.CurrentDispatcher;
            pending=Task.Run((Func<Result>)Run);
            pending.ContinueWith(t=>{
                Current=t.Status==TaskStatus.RanToCompletion && t.Result!=null?t.Result:new Result{Hint="Fan detection did not finish."};
                pending=null;
                if(done!=null)ui.BeginInvoke(done);
            });
        }
        static Result Run()
        {
            var path=Path.Combine(AppDomain.CurrentDomain.BaseDirectory,"Runtime.exe");
            if(!File.Exists(path))return null;
            // --self-test keeps an older Runtime.exe without --probe-fans in command-line mode.
            var info=new ProcessStartInfo(path,"--probe-fans --self-test"){
                UseShellExecute=false,CreateNoWindow=true,RedirectStandardOutput=true,StandardOutputEncoding=Encoding.UTF8
            };
            try{
                using(var process=Process.Start(info)){
                    if(process==null)return null;
                    var output=process.StandardOutput.ReadToEndAsync();
                    if(!process.WaitForExit(15000)){process.Kill();return null;}
                    if(process.ExitCode!=0)return null;
                    return Parse(output.GetAwaiter().GetResult());
                }
            }catch(Win32Exception){return null;}
             catch(IOException){return null;}
             catch(ArgumentException){return null;}
             catch(InvalidOperationException){return null;}
             catch(FormatException){return null;}
        }

        // "1,850 RPM", "45%" or an em dash, in the user's number format.
        internal static string Reading(Fan f)
        {
            if(!Double.IsNaN(f.Rpm))return Math.Round(f.Rpm).ToString("N0",CultureInfo.CurrentCulture)+" RPM";
            if(!Double.IsNaN(f.Percent))return Math.Round(f.Percent).ToString(CultureInfo.CurrentCulture)+"%";
            return "—";
        }
        // Mirrors the runtime's defaultSelection: every fan on a laptop (up to four), else the CPU fan
        // (or the first fan that is not a GPU's) and the first GPU fan.
        internal static List<string> Defaults(IList<Fan> fans,bool laptop)
        {
            var ids=new List<string>();
            if(fans.Count==0)return ids;
            if(laptop)return fans.Take(4).Select(f=>f.Id).ToList();
            var cpu=fans.FirstOrDefault(f=>f.Role=="cpu")??fans.FirstOrDefault(f=>f.Role!="gpu");
            var gpu=fans.FirstOrDefault(f=>f.Role=="gpu");
            if(cpu!=null)ids.Add(cpu.Id);
            if(gpu!=null)ids.Add(gpu.Id);
            return ids;
        }
    }

    internal sealed partial class Format
    {
        // The profile's "fansShown" list, or null when the widget follows the defaults.
        internal static List<string> FansShown(Json w)
        {
            object raw;
            if(!w.TryGetValue("fansShown",out raw) || !(raw is IEnumerable) || raw is string)return null;
            return ((IEnumerable)raw).OfType<string>().ToList();
        }
        internal static void ValidateFans(Json w)
        {
            object raw;
            if(S(w,"type")!="fans" || !w.TryGetValue("fansShown",out raw))return;
            var list=raw as IEnumerable;
            if(list==null || raw is string)throw new FormatException("Fans shown must be a list of fan IDs.");
            int count=0;
            foreach(var item in list){
                var id=item as string;
                if(String.IsNullOrEmpty(id) || id.Length>200)throw new FormatException("Each fan shown must be a fan ID.");
                if(++count>16)throw new FormatException("A Fans widget shows at most 16 fans.");
            }
        }
        // The preview's sample: two laptop fans (CPU 2,350 RPM, GPU 2,100 RPM). A widget that chose
        // one fan previews one.
        internal static readonly string[] SampleFanLabels={"CPU","GPU"};
        internal static readonly double[] SampleFanRpm={2350,2100};
        internal static int PreviewFanCount(Json w)
        {
            var shown=FansShown(w);
            return shown==null?2:Math.Max(1,Math.Min(2,shown.Count));
        }
        internal static string PreviewFans(Json w)
        {
            int n=PreviewFanCount(w);
            if(n==1)return SampleFanRpm[0].ToString("N0",CultureInfo.CurrentCulture)+" RPM";
            return String.Join(" · ",SampleFanRpm.Take(n).Select(r=>r.ToString("N0",CultureInfo.CurrentCulture)));
        }
    }

    internal sealed partial class WidgetArt
    {
        // One blade in a unit circle pointing up, as the runtime's fanBladeGeometry draws it.
        static readonly Geometry fanBlade=Geometry.Parse("M 0.12,-0.2 C 0.5,-0.36 0.62,-0.8 0.22,-1 C -0.06,-1.03 -0.24,-0.66 -0.13,-0.2 Z");
        // The runtime's fan icon: housing ring, five blades and the hub (upright: previews do not spin).
        void FanGlyph(double x,double y,double s,Brush color)
        {
            if(s<4)return;
            double r=s/2,pen=Math.Max(StrokeWidth(Math.Max(1.2,s*.055)),.8);
            var c=new Point(x+r,y+r);
            dc.DrawEllipse(null,Stroke(color,pen),c,r-pen/2,r-pen/2);
            double reach=r-pen*1.6;
            if(reach<=1)return;
            for(int i=0;i<5;i++){
                var turn=new TransformGroup();
                turn.Children.Add(new ScaleTransform(reach,reach));
                turn.Children.Add(new RotateTransform(i*72));
                turn.Children.Add(new TranslateTransform(c.X,c.Y));
                dc.PushTransform(turn);dc.DrawGeometry(color,null,fanBlade);dc.Pop();
            }
            dc.DrawEllipse(color,null,c,reach*.26,reach*.26);
        }
        // The Fans card: one fan per sample fan with its label and RPM beside it, or beneath when narrow.
        void FansCard(double w,double h,double pad)
        {
            bool caption=h>=104 && Format.CardCaption(widget);
            if(caption)Text("Fans",pad,pad-3,12,muted,w-2*pad,bold);
            double top=caption?pad+22:pad,bottom=h-pad,left=pad,right=w-pad;
            if(bottom<=top || right<=left)return;
            int n=Format.PreviewFanCount(widget);
            bool label=Format.B(widget,"fanShowLabels",true),value=Format.B(widget,"fanShowRpm",true);
            double cellW=(right-left)/n,cellH=bottom-top;
            double valueSize=Math.Max(12,Math.Min(22,cellH*.26)),labelSize=Math.Max(11,Math.Min(13,cellH*.16));
            double textHeight=(label?labelSize*1.35:0)+(value?valueSize*1.3:0);
            for(int i=0;i<n;i++){
                double x=left+cellW*i;
                Brush color=i==1?secondary:accent;
                string reading=Format.SampleFanRpm[i].ToString("N0",CultureInfo.CurrentCulture);
                double size=Math.Min(cellH-4,Math.Min(64,cellW*.42));
                bool beside=(label||value) && size>=24;
                if(beside){
                    FanGlyph(x,top+(cellH-size)/2,size,color);
                    double tx=x+size+Math.Min(8,cellW*.06),ty=top+cellH/2-((label||value?labelSize*1.35:0)+(value?valueSize*1.3:0))/2;
                    Text(label?Format.SampleFanLabels[i]+(value?" · RPM":""):"RPM",tx,ty,labelSize,muted,x+cellW-tx-2,bold);
                    if(value)Text(reading,tx,ty+labelSize*1.35,valueSize,ink,x+cellW-tx-2,bold);
                }else{
                    size=Math.Max(0,Math.Min(label||value?cellH-textHeight-6:cellH-4,Math.Min(72,cellW-4)));
                    double ty=top+(cellH-size-(label||value?4+textHeight:0))/2;
                    FanGlyph(x+(cellW-size)/2,ty,size,color);
                    ty+=size+4;
                    if(label){Text(Format.SampleFanLabels[i],x,ty,labelSize,muted,cellW,bold,0,false,false,TextAlignment.Center);ty+=labelSize*1.35;}
                    if(value)Text(reading+" RPM",x,ty,valueSize,ink,cellW,bold,0,true,false,TextAlignment.Center);
                }
            }
        }
    }

    internal sealed partial class Editor
    {
        // "Fans shown": one checkbox per fan the probe found. Without a saved choice the widget shows
        // the defaults, so the boxes start from those.
        void FanList(Json[] targets,int total)
        {
            MergedLabel("Fans shown",targets,total);
            var probe=FanProbe.Current;
            if(probe==null){
                Hint(Side,"Detecting fans…");
                if(!test)FanProbe.Request(delegate{if(!building)Refresh();});
                return;
            }
            if(probe.Fans.Count==0){
                Hint(Side,"No fan sensors found on this PC. "+(probe.Hint.Length>0?probe.Hint+".":""));
                foreach(var s in probe.Sources.Where(s=>s.State=="denied"))Hint(Side,s.Detail+".");
                return;
            }
            foreach(var fan in probe.Fans){
                var f=fan;
                string title=f.Label+" ("+FanProbe.Reading(f)+")";
                MergedCheck(title,targets,total,w=>ShownFans(w,probe).Contains(f.Id),(w,on)=>SetFanShown(w,probe,f.Id,on));
            }
        }
        static List<string> ShownFans(Json w,FanProbe.Result probe)
        {
            return Format.FansShown(w)??(probe.Defaults.Count>0?probe.Defaults:FanProbe.Defaults(probe.Fans,probe.Laptop));
        }
        // Keeps the probe's order; IDs of fans absent here (chosen on another PC) stay at the end.
        static void SetFanShown(Json w,FanProbe.Result probe,string id,bool on)
        {
            var current=ShownFans(w,probe);
            var next=new ArrayList();
            foreach(var f in probe.Fans)if(f.Id==id?on:current.Contains(f.Id))next.Add(f.Id);
            foreach(var other in current)if(!probe.Fans.Any(f=>f.Id==other) && next.Count<16)next.Add(other);
            w["fansShown"]=next;
        }

        void TestFans()
        {
            var saved=Format.JsonText(layout);var oldHistory=history.ToArray();var oldProbe=FanProbe.Current;
            try{
                // The probe report as Runtime.exe --probe-fans prints it.
                var report=FanProbe.Parse("{\"laptop\":false,\"fans\":[{\"id\":\"lhm:/lpc/fan/0\",\"label\":\"System 1\",\"role\":\"system\",\"source\":\"lhm\",\"rpm\":1205,\"percent\":40},"+
                    "{\"id\":\"lhm:/lpc/fan/1\",\"label\":\"CPU\",\"role\":\"cpu\",\"source\":\"lhm\",\"rpm\":1850},"+
                    "{\"id\":\"nvml:0:0\",\"label\":\"GPU\",\"role\":\"gpu\",\"source\":\"nvml\",\"percent\":30}],"+
                    "\"defaults\":[\"lhm:/lpc/fan/1\",\"nvml:0:0\"],\"providers\":[{\"name\":\"lenovo\",\"state\":\"absent\",\"detail\":\"Not a Lenovo PC\",\"fans\":0}]}");
                if(report.Fans.Count!=3 || report.Fans[0].Rpm!=1205 || report.Fans[0].Percent!=40 || !Double.IsNaN(report.Fans[2].Rpm) ||
                   report.Laptop || report.Sources.Count!=1 || FanProbe.Reading(report.Fans[2])!="30%")
                    throw new Exception("The fan probe report was not read.");
                // Default fans mirror the runtime: CPU and GPU on a desktop, every fan on a laptop.
                if(!FanProbe.Defaults(report.Fans,false).SequenceEqual(new[]{"lhm:/lpc/fan/1","nvml:0:0"}) ||
                   !FanProbe.Defaults(report.Fans,true).SequenceEqual(report.Fans.Select(f=>f.Id)) ||
                   !FanProbe.Defaults(report.Fans.Take(1).ToList(),false).SequenceEqual(new[]{"lhm:/lpc/fan/0"}) ||
                   FanProbe.Defaults(new List<FanProbe.Fan>(),true).Count!=0)
                    throw new Exception("Default fans differ from the runtime's rules.");
                // Library entry, saved profile, previews at every scale.
                Library();
                var buttons=Get<StackPanel>("Library").Children.OfType<Button>().ToArray();
                var add=buttons.FirstOrDefault(b=>System.Windows.Automation.AutomationProperties.GetName(b)=="Add Fans");
                if(Format.Label("fans")!="Fans" || add==null)throw new Exception("The library has no Fans entry.");
                int before=Format.Widgets(layout).Count;
                add.RaiseEvent(new RoutedEventArgs(ButtonBase.ClickEvent));
                var fans=Format.Each(layout).LastOrDefault();
                if(Format.Widgets(layout).Count!=before+1 || fans==null || Format.S(fans,"type")!="fans")throw new Exception("Adding Fans from the library failed.");
                foreach(double scale in new[]{1.0,1.5,2.0}){
                    if(BlankArt(Format.Widget("fans","top","right",160,36),160,36,scale))throw new Exception("Fans bar preview is blank at "+scale*96+" DPI.");
                    if(BlankArt(Format.Widget("fans","desktop","left",260,120),260,120,scale))throw new Exception("Fans card preview is blank at "+scale*96+" DPI.");
                }
                if(!BarPreviewSizing.ResponsiveReadout("fans") || !BarPreviewSizing.Caption(Format.Widget("fans","top","right",160,36),DateTime.Now).Contains(" · "))
                    throw new Exception("The Fans bar preview lacks its two sample readings.");
                // The inspector lists the probed fans, checked by the defaults, and saves a choice.
                FanProbe.Current=report;
                SetSelectedIds(new[]{Format.S(fans,"id")});Refresh();
                var boxes=MergedElements(Side).OfType<CheckBox>().Where(c=>report.Fans.Any(f=>(c.Content as string??"").StartsWith(f.Label+" (",StringComparison.Ordinal))).ToArray();
                if(boxes.Length!=3 || boxes[0].IsChecked!=false || boxes[1].IsChecked!=true || boxes[2].IsChecked!=true)
                    throw new Exception("Fans shown does not list the detected fans with the default ones checked ("+
                        String.Join(", ",MergedElements(Side).OfType<CheckBox>().Select(c=>c.Content+"="+c.IsChecked))+").");
                if(!MergedElements(Side).OfType<CheckBox>().Any(c=>Equals(c.Content,"Show RPM")) ||
                   !MergedElements(Side).OfType<CheckBox>().Any(c=>Equals(c.Content,"Show labels")))
                    throw new Exception("The Fans widget lacks Show RPM or Show labels.");
                boxes[0].IsChecked=true;boxes[0].RaiseEvent(new RoutedEventArgs(ButtonBase.ClickEvent));
                var live=Format.Each(layout).First(w=>Format.S(w,"id")==Format.S(fans,"id"));
                var shown=Format.FansShown(live);
                if(shown==null || !shown.SequenceEqual(new[]{"lhm:/lpc/fan/0","lhm:/lpc/fan/1","nvml:0:0"}))
                    throw new Exception("Checking a fan did not save it in its detected order.");
                Format.Parse(Format.JsonText(layout));
                // A fan chosen on another PC is kept when this PC's fans change the list.
                live["fansShown"]=new ArrayList{"asus:cpu","nvml:0:0"};
                SetFanShown(live,report,"lhm:/lpc/fan/1",true);
                if(!Format.FansShown(live).SequenceEqual(new[]{"lhm:/lpc/fan/1","nvml:0:0","asus:cpu"}))
                    throw new Exception("A fan chosen on another PC was dropped.");
                // Invalid lists are refused.
                foreach(object bad in new object[]{"cpu",new ArrayList{3},new ArrayList{""}}){
                    var w=Format.Widget("fans","desktop","left",260,120);w["fansShown"]=bad;bool refused=false;
                    try{Format.ValidateFans(w);}catch(FormatException){refused=true;}
                    if(!refused)throw new Exception("An invalid fan list was accepted.");
                }
                // One chosen fan previews one reading with its unit.
                var one=Format.Widget("fans","top","right",160,36);one["fansShown"]=new ArrayList{"lhm:/lpc/fan/1"};
                if(!Format.PreviewFans(one).EndsWith(" RPM"))throw new Exception("A single fan preview lacks its unit.");
                // No fans: the inspector says how to get motherboard fans.
                FanProbe.Current=FanProbe.Parse("{\"laptop\":true,\"fans\":[],\"defaults\":[],\"hint\":\"Run LibreHardwareMonitor or HWiNFO for motherboard fans\",\"providers\":[{\"name\":\"lenovo\",\"state\":\"denied\",\"detail\":\"Lenovo's fan interface is open to administrators only\",\"fans\":0}]}");
                Refresh();
                if(!MergedElements(Side).OfType<TextBlock>().Any(t=>t.Text.Contains("LibreHardwareMonitor")) ||
                   !MergedElements(Side).OfType<TextBlock>().Any(t=>t.Text.Contains("administrators")))
                    throw new Exception("Without fans the inspector does not explain how to get them.");
            }finally{
                FanProbe.Current=oldProbe;
                layout=Format.Parse(saved);history.Clear();history.AddRange(oldHistory);
                SetSelectedIds(new string[0]);Save();Refresh();
            }
        }
    }
}
