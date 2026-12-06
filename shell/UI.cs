using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.Drawing;
using System.IO;
using System.Linq;
using System.Threading;
using System.Threading.Tasks;
using System.Windows.Forms;
using DesktopStudio.Chrome;

namespace DesktopStudio.Shell
{
    class StudioForm:Form
    {
        protected Color Ink {get{return Surface.Text;}}
        protected Color Secondary {get{return Surface.Muted;}}
        protected Color PanelColor {get{return Surface.Panel;}}
        protected Control Section;
        protected StudioForm()
        {
            Surface.ThemeWindow(this);
            Font=new Font("Segoe UI",9.5f);
            AutoScaleDimensions=new SizeF(96,96);AutoScaleMode=AutoScaleMode.Dpi;
            StartPosition=FormStartPosition.CenterScreen;
            FormBorderStyle=FormBorderStyle.FixedDialog;MaximizeBox=false;
            Section=this;
        }
        protected void CardAt(int x,int y,int width,int height)
        {
            var card=new SurfacePanel {Left=x,Top=y,Width=width,Height=height};
            Controls.Add(card);Section=card;
        }
        protected Label LabelAt(string value,int x,int y,int w,int h,bool header=false)
        {
            var l=new Label {Text=value,Left=x,Top=y,Width=w,Height=h,ForeColor=header?Ink:Secondary,
                BackColor=Section.BackColor,UseMnemonic=false,TextAlign=ContentAlignment.MiddleLeft};
            if(header)l.Font=new Font("Segoe UI Semibold",12);
            Section.Controls.Add(l);return l;
        }
        protected SurfaceButton ButtonAt(string value,int x,int y,int w,Action run,bool primary=false)
        {
            var b=new SurfaceButton{Text=value,Left=x,Top=y,Width=w,Height=34,Prominent=primary,AccessibleName=value};
            b.Click+=(s,e)=>run();Section.Controls.Add(b);return b;
        }
        protected void Execute(string name,string arguments)
        {Process.Start(new ProcessStartInfo(name,arguments){UseShellExecute=true});}
    }

    sealed class SettingsForm:StudioForm
    {
        readonly Label state,result,gapLabel;
        readonly SurfaceButton style;
        string presetName="Midnight";
        readonly Button apply, visibility, surfaceButton, borderButton;
        readonly NumericUpDown corners,gaps;
        readonly CheckBox clickThrough,attachBottom;
        Color surface,border;
        Dictionary<string,object> CurrentPreset()
        {
            return Presets.Get(presetName,ColorTranslator.ToHtml(surface),ColorTranslator.ToHtml(border),(int)corners.Value,(int)gaps.Value,clickThrough.Checked,attachBottom.Enabled && attachBottom.Checked);
        }
        void SelectColor(bool foreground)
        {
            using(var d=new ColorDialog{FullOpen=true,Color=foreground?border:surface})
            {
                if(d.ShowDialog(this)!=DialogResult.OK)return;
                var rgb=Color.FromArgb(d.Color.R,d.Color.G,d.Color.B);
                if(foreground)border=rgb;else surface=rgb;
                borderButton.Text="Border "+ColorTranslator.ToHtml(border);
                surfaceButton.Text="Surface "+ColorTranslator.ToHtml(surface);
            }
        }
        NumericUpDown Number(string label,int x,int y,int max,int initial)
        {
            var n=new NumericUpDown{Left=x,Top=y,Width=52,AccessibleName=label,BorderStyle=BorderStyle.FixedSingle,Minimum=0,Maximum=max,Value=initial,ForeColor=Ink,BackColor=PanelColor};
            Section.Controls.Add(n);return n;
        }
        bool busy;
        public SettingsForm()
        {
            Text="Windows taskbar · Desktop Studio";ClientSize=new Size(572,660);
            AutoScroll=true;
            LabelAt("Windows taskbar",24,12,320,40,true).Font=new Font("Segoe UI Semibold",19);
            ButtonAt("Shell surfaces…",400,15,154,delegate{
                using(var surfaces=new SurfaceStylesForm("start"))surfaces.ShowDialog(this);
            });
            CardAt(18,62,536,118);
            LabelAt("Visibility",18,10,132,25,true);
            state=LabelAt("",18,37,500,23);
            visibility=ButtonAt("Enable auto-hide",17,69,140,()=>Perform(delegate {
                bool next=!WindowsBar.AutoHide;Journal.SetHide(next);
                return next?"Explorer will reveal the taskbar at the screen edge.":"Explorer will keep the taskbar visible.";
            }),true);
            ButtonAt("Windows settings",166,69,142,()=>Execute("ms-settings:taskbar",""));
            ButtonAt("Restore previous",317,69,149,()=>Perform(Journal.Restore));

            CardAt(18,190,536,265);
            LabelAt("Explorer styling",18,12,250,30,true);
            bool available=Styler.FindCli()!=null;
            ButtonAt("Set up backend…",365,11,152,()=>{
                var answer=MessageBox.Show(this,"Download official Windhawk 2.0 alpha 8 and Taskbar Styler 1.11.2 into Studio’s private folder? Applying a style starts the portable backend.","Set up taskbar styling",MessageBoxButtons.OKCancel,MessageBoxIcon.Information);
                if(answer==DialogResult.OK)Perform(PortableBackend.Prepare);
            });
            LabelAt(available?"Choose a preset or adjust its geometry.":"Export a preset, or set up the backend to apply it to Explorer.",18,47,500,24);
            style=ButtonAt(presetName+"  ▾",17,78,185,ChoosePreset);
            style.AccessibleRole=AccessibleRole.ButtonDropDown;style.AccessibleName="Taskbar preset";
            surfaceButton=ButtonAt("Surface color",214,78,144,()=>SelectColor(false));
            borderButton=ButtonAt("Border color",366,78,151,()=>SelectColor(true));
            LabelAt("Radius",18,127,58,20);corners=Number("Corner radius",77,125,64,22);
            gapLabel=LabelAt("Gap",150,127,59,20);gaps=Number("Island gap",212,125,12,6);
            clickThrough=new CheckBox{Text="Click through empty space",Left=280,Top=121,Width=238,Height=32,Checked=true,ForeColor=Ink,BackColor=PanelColor};
            Section.Controls.Add(clickThrough);
            attachBottom=new CheckBox{Text="Flush to bottom edge",Left=18,Top=154,Width=268,Height=28,ForeColor=Ink,BackColor=PanelColor};
            attachBottom.CheckedChanged+=(s,e)=>{gapLabel.Text=attachBottom.Checked?"Top gap":"Gap";gaps.AccessibleName=attachBottom.Checked?"Top gap":"Island gap";};
            Section.Controls.Add(attachBottom);
            LabelAt("Studio saves the current Explorer style before applying changes.",18,183,499,24);
            apply=ButtonAt("Apply to Explorer",17,209,147,()=>{var preset=CurrentPreset();Perform(delegate{Journal.SetStyle(preset);return "Explorer confirmed the selected style.";});},true);
            apply.Enabled=available;
            ButtonAt("Export preset…",173,209,138,Export);
            SelectPreset(presetName);

            CardAt(18,465,536,133);
            LabelAt("Taskbar lyrics",18,10,400,26,true);
            LabelAt("Set “Combine taskbar buttons and hide labels” to Never in Windows settings to show the current line beside running apps.",18,40,500,39);
            ButtonAt("Open lyric button",17,87,155,()=>Execute(Application.ExecutablePath,"--lyric-button"));
            Section=this;
            result=LabelAt("",24,607,518,42);
            RefreshState();
        }
        void SelectPreset(string picked)
        {
            var a=Presets.Defaults(picked);
            presetName=picked;style.Text=picked+"  ▾";style.AccessibleDescription="Selected preset "+picked;
            surface=ColorTranslator.FromHtml(a.fill);border=ColorTranslator.FromHtml(a.border);
            surfaceButton.Text="Surface "+a.fill;borderButton.Text="Border "+a.border;
            corners.Value=a.radius;gaps.Value=a.gap;
            bool islands=picked!="Flat Charcoal" && picked!="Minimal Windows";
            corners.Enabled=gaps.Enabled=clickThrough.Enabled=attachBottom.Enabled=islands;
            if(!islands)attachBottom.Checked=false;
            surfaceButton.Enabled=borderButton.Enabled=picked!="Minimal Windows";
        }
        void ChoosePreset()
        {
            var menu=new ContextMenuStrip{BackColor=Surface.Panel,ForeColor=Ink,Font=Font,ShowImageMargin=false};
            foreach(var name in Presets.Names){
                var option=new ToolStripMenuItem(name){Checked=name==presetName,ForeColor=Ink,BackColor=Surface.Panel};
                option.Click+=delegate{SelectPreset(name);};menu.Items.Add(option);
            }
            menu.Closed+=(s,e)=>menu.Dispose();
            menu.Show(style,new Point(0,style.Height));
        }
        void RefreshState()
        {
            try{bool hide=WindowsBar.AutoHide;state.Text=hide?"Auto-hide is on. Move to the screen edge to reveal the taskbar.":"The Windows taskbar stays visible.";visibility.Text=hide?"Keep taskbar visible":"Enable auto-hide";visibility.AccessibleName=visibility.Text;}
            catch(Exception e){state.Text=e.Message;}
        }
        async void Perform(Func<string> fn)
        {
            if(busy)return;busy=true;Enabled=false;
            try{result.Text=await Task.Run(fn);}
            catch(Exception e){result.Text=e.Message;}
            finally{busy=false;Enabled=true;RefreshState();apply.Enabled=Styler.FindCli()!=null;}
        }
        void Export()
        {
            string picked=presetName;
            using(var d=new SaveFileDialog {Title="Export a Taskbar Styler preset",Filter="Windhawk advanced settings (*.json)|*.json",FileName=picked.Replace(" ","-")+".json"})
            {
                if(d.ShowDialog(this)!=DialogResult.OK)return;
                try{Data.Atomic(Path.GetFullPath(d.FileName),Data.Json.Serialize(Presets.Export(CurrentPreset())));result.Text="Exported for Windows 11 Taskbar Styler → Advanced → Mod settings. Keep a copy of your current settings before importing.";}
                catch(Exception e){result.Text=e.Message;}
            }
        }
    }

    sealed class LyricButton:StudioForm
    {
        readonly string session, marker, stateFile;
        readonly Label heading,line,detail;
        readonly FileSystemWatcher watcher;
        EventWaitHandle closeSignal;
        RegisteredWaitHandle closeWatch;
        internal static void CloseButton()
        {
            try{using(var ev=EventWaitHandle.OpenExisting(@"Local\DesktopStudio.LyricButton.Close"))ev.Set();}
            catch(WaitHandleCannotBeOpenedException){}
        }
        public LyricButton()
        {
            Text="Desktop Studio lyrics";ClientSize=new Size(480,222);ShowInTaskbar=true;MinimizeBox=true;
            CardAt(12,12,456,198);
            session=Path.Combine(Data.Root,"media-session");Directory.CreateDirectory(session);
            marker=Path.Combine(session,"task-list-consumer.json");stateFile=Path.Combine(session,"state.json");
            heading=LabelAt("Now playing",20,10,413,26,true);
            heading.Font=new Font("Segoe UI Semibold",10);heading.ForeColor=SystemInformation.HighContrast?Ink:Surface.Accent;
            line=LabelAt("Waiting for Windows media…",20,40,413,65);
            line.Font=new Font("Segoe UI Semibold",17);line.ForeColor=Ink;
            detail=LabelAt("",20,107,411,30);
            ButtonAt("Previous",18,148,111,()=>Command("previous"));
            ButtonAt("Play / pause",139,148,158,()=>Command("playpause"),true);
            ButtonAt("Next",307,148,127,()=>Command("next"));
            watcher=new FileSystemWatcher(session,"state.json"){NotifyFilter=NotifyFilters.FileName|NotifyFilters.LastWrite};
            watcher.Changed+=(s,e)=>Schedule();watcher.Created+=(s,e)=>Schedule();watcher.Renamed+=(s,e)=>Schedule();watcher.Deleted+=(s,e)=>Schedule();watcher.Error+=(s,e)=>Schedule();
            Shown+=(s,e)=>{
                closeSignal=new EventWaitHandle(false,EventResetMode.AutoReset,@"Local\DesktopStudio.LyricButton.Close");
                closeWatch=ThreadPool.RegisterWaitForSingleObject(closeSignal,(state,timeout)=>{
                    try{if(IsHandleCreated && !IsDisposed)BeginInvoke((Action)Close);}catch(InvalidOperationException){}
                },null,Timeout.Infinite,true);
                watcher.EnableRaisingEvents=true;
                Data.Atomic(marker,Data.Json.Serialize(new {pid=Process.GetCurrentProcess().Id}));
                Reload();StartRuntimeIfNeeded();
            };
            FormClosed+=(s,e)=>{watcher.Dispose();if(closeWatch!=null)closeWatch.Unregister(null);if(closeSignal!=null)closeSignal.Dispose();try{if(File.Exists(marker) && Data.Text(Data.Read(marker),"pid")==Process.GetCurrentProcess().Id.ToString())File.Delete(marker);}catch(IOException){}};
        }
        void StartRuntimeIfNeeded()
        {
            string runtime=Path.Combine(AppDomain.CurrentDomain.BaseDirectory,"Runtime.exe");
            string profile=Path.Combine(Data.Root,"layout.json");
            if(!File.Exists(profile) || !File.Exists(runtime))
            {
                detail.Text="Open Studio and apply a layout to start receiving lyrics.";
                return;
            }
            foreach(var process in Process.GetProcessesByName("Runtime"))
            using(process)
            {
                try{if(String.Equals(process.MainModule.FileName,runtime,StringComparison.OrdinalIgnoreCase))return;}
                catch(System.ComponentModel.Win32Exception){}
                catch(InvalidOperationException){}
            }
            try{Process.Start(new ProcessStartInfo(runtime,"--profile \""+profile+"\""){UseShellExecute=false,CreateNoWindow=true,WorkingDirectory=Path.GetDirectoryName(runtime)});}
            catch(System.ComponentModel.Win32Exception e){detail.Text=e.Message;}
        }
        void Schedule()
        {
            try{if(IsHandleCreated && !IsDisposed)BeginInvoke((Action)Reload);}catch(InvalidOperationException){}
        }
        void Reload()
        {
            try
            {
                var state=new FileInfo(stateFile);
                var d=state.Exists && state.Length<=1024*1024?Data.Read(stateFile):null;
                string current=Data.Text(d,"current"),title=Data.Text(d,"title"),artist=Data.Text(d,"artist"),status=Data.Text(d,"status");
                string mode=Data.Text(d,"lyricMode"),lyricStatus=Data.Text(d,"lyricStatus"),gap=Data.Text(d,"lyricGap"),next=Data.Text(d,"next");
                if(mode=="plain"||mode=="no-timeline")
                    current=Data.Text(d,"plainLyrics").Split(new[]{'\r','\n'},StringSplitOptions.RemoveEmptyEntries).FirstOrDefault()??"";
                if(current.Length==0 && gap.Length>0)current=next.Length>0?gap+" · "+next:gap;
                if(current.Length==0)current=lyricStatus.Length>0?lyricStatus:title.Length>0?"Waiting for lyrics":"Waiting for a track";
                Text=current.Replace("\r"," ").Replace("\n"," ");
                line.Text=current;
                heading.Text=mode=="plain"||mode=="no-timeline"?lyricStatus:artist.Length>0?artist:"Lyrics";
                detail.Text=title.Length>0?title:status.Length>0?status:"Start the Desktop Studio runtime to connect this taskbar button.";
            }
            catch(IOException){}catch(ArgumentException){}
        }
        void Command(string action)
        {try{Data.Atomic(Path.Combine(session,"command.json"),Data.Json.Serialize(new { id=Guid.NewGuid().ToString("N"), action=action}));}catch(IOException e){detail.Text=e.Message;}}
    }

    static class Entry
    {
        static bool ParseAutoHide(string value)
        {
            if(value=="on")return true;
            if(value=="off")return false;
            throw new ArgumentException("Use --auto-hide on or --auto-hide off.");
        }
        static int SelfTest()
        {
            var prior=new Dictionary<string,object>{{"theme","My old theme"},{"controlStyles[5].target","Existing"},{"otherSetting",42}};
            var merged=Presets.Combine(prior,Presets.Get("Floating Islands"));
            if(merged.ContainsKey("controlStyles[5].target") || !prior.ContainsKey("controlStyles[5].target") || (int)merged["otherSetting"]!=42 || (string)merged["theme"]!="DockLike")return 1;
            var round=Data.Json.Deserialize<Dictionary<string,object>>(Data.Json.Serialize(merged));
            if(!Presets.Same(merged,round) || Presets.Same(merged,prior))return 1;
            if(!Presets.Names.All(s=>Presets.Get(s).ContainsKey("theme")))return 1;
            if((string)Presets.Get("Orbit")["controlStyles[0].styles[0]"]!="CornerRadius=30")return 1;
            if(!((string)Presets.Get("Smoke")["styleConstants[0]"]).Contains("#CE1A1918"))return 1;
            if((string)Presets.Get("Inkline")["controlStyles[1].styles[1]"]!="BorderThickness=2")return 1;
            var attached=Presets.Get("Inkline","#151515","#444444",18,7,true,true);
            var exported=Presets.Export(attached);
            foreach(int part in new[]{0,1}){
                string styles="controlStyles["+part+"].styles";
                if(Data.Text(exported,styles+"[0]")!="CornerRadius=18,18,0,0" || Data.Text(exported,styles+"[1]")!="BorderThickness=2,2,2,0")return 1;
            }
            if(Data.Text(exported,"styleConstants[1]")!="DockTopGap=7" || Data.Text(exported,"styleConstants[2]")!="DockBottomGap=0")return 1;
            if(Data.Text(Presets.Get("Orbit"),"styleConstants[2]")!="DockBottomGap=6")return 1;
            if(!ParseAutoHide("on") || ParseAutoHide("off"))return 1;
            try{ParseAutoHide("toggle");return 1;}catch(ArgumentException){}
            SurfaceStyles.Test();
            SurfaceStylesForm.Test();
            return 0;
        }
        [STAThread]
        static int Main(string[] args)
        {
            try
            {
                if(args.SequenceEqual(new[]{"--self-test"}))return SelfTest();
                if(args.Length==2 && args[0]=="--auto-hide")
                {
                    bool enabled=ParseAutoHide(args[1]);
                    Journal.SetHide(enabled);
                    return WindowsBar.AutoHide==enabled?0:1;
                }
                if(args.Length==2 && args[0]=="--inspect")
                {
                    Data.Atomic(Path.GetFullPath(args[1]),Data.Json.Serialize(new {
                        autoHide=WindowsBar.AutoHide,portableReady=PortableBackend.Ready(),settingsCli=Styler.FindCli()!=null,
                        explorer=FileVersionInfo.GetVersionInfo(Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.Windows),"explorer.exe")).FileVersion
                    }));
                    return 0;
                }
                if(args.SequenceEqual(new[]{"--restore"})){LyricButton.CloseButton();Journal.Restore();return 0;}
                if(args.SequenceEqual(new[]{"--uninstall-backend"})){PortableBackend.Remove();return 0;}
                if(args.Length==3 && args[0]=="--export"){Data.Atomic(Path.GetFullPath(args[2]),Data.Json.Serialize(Presets.Export(Presets.Get(args[1]))));return 0;}
                Application.EnableVisualStyles();Application.SetCompatibleTextRenderingDefault(false);
                if(args.SequenceEqual(new[]{"--lyric-button"}))
                {
                    bool fresh;
                    using(var guard=new Mutex(true,"Local\\DesktopStudio.TaskListLyricButton",out fresh))
                    {
                        if(fresh)Application.Run(new LyricButton());
                    }
                }
                else if(args.Length>=1 && args.Length<=2 && args[0]=="--surfaces"){
                    string surface=args.Length==2?args[1]:"start";
                    if(!SurfaceStylesForm.Known(surface))return 2;
                    Application.Run(new SurfaceStylesForm(surface));
                }
                else if(args.Length==0)Application.Run(new SettingsForm());else return 2;
                return 0;
            }
            catch(Exception e){if(args.Length==0)MessageBox.Show(e.Message,"Desktop Studio");return 1;}
        }
    }
}

