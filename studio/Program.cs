using System;
using System.IO;
using System.Linq;
using System.Text;
using System.Reflection;
using System.Windows;
using System.Windows.Interop;
using System.Windows.Markup;
using System.Runtime.InteropServices;
using System.Windows.Controls;
using System.Windows.Documents;
using System.Windows.Media;
using System.Windows.Media.Imaging;
using System.Windows.Threading;
using Json = System.Collections.Generic.Dictionary<string, object>;

namespace DesktopStudio
{
    internal static class Program
    {
        [DllImport("dwmapi.dll")] internal static extern int DwmSetWindowAttribute(IntPtr hwnd,int attr,ref int value,int size);
        private static string Arg(string[] args,string name) { int i=Array.IndexOf(args,name); return i>=0 && i+1<args.Length?args[i+1]:null; }
        [STAThread] public static int Main(string[] args)
        {
            StudioTray tray=null;
            try {
                if(args.Contains("--self-test")) { TextScale.Override(1); return Tests.Run(Arg(args,"--report")); }
                string profile=Path.GetFullPath(Arg(args,"--profile") ?? Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData),"DesktopStudio","layout.json"));
                if(args.Contains("--app-themes-revert-all")) return AppThemes.RevertAllFromCommandLine();
                if(args.Contains("--apply-app-themes"))
                    return AppThemes.ApplyFromCommandLine(profile,args.Contains("--spicetify-apply"),args.Contains("--spicetify-reset"));
                string render=Arg(args,"--render");
                // Renders are reproducible at 100% text unless --text-scale <1..2.25> asks otherwise.
                double textScale;
                if(render!=null)TextScale.Override(Double.TryParse(Arg(args,"--text-scale"),System.Globalization.NumberStyles.Float,System.Globalization.CultureInfo.InvariantCulture,out textScale)?textScale:1);
                else CrashLog.Install("studio");
                bool autoStart=args.Contains("--startup");
                string selectArg=SelectArgument(args);
                if(render==null) {
                    tray=StudioTray.Start(profile,args.Contains("--close-editor"),selectArg);
                    if(tray==null) return 0;
                    StudioTray.AdoptForeignRuntime(profile);
                }
                var app=new Application();
                if(render==null)CrashLog.Attach(app);
                var window = LoadWindow();
                if(render==null)EditorChrome.Attach(window);
                window.Topmost = true;
                var editor=new Editor(window,profile,render!=null,tray==null ? (Action<int>)null : tray.SetInspectorDemand,autoStart,selectArg!=null);
                if(render!=null) {
                    editor.LoadExportInventory();
                    // --render-view appearance|performance|switcher picks a view; --render-help shows the F1 sheet.
                    string view=Arg(args,"--render-view");
                    // --render-view liveedit draws the full-screen live editor (LiveEditorTests.cs).
                    if(view=="liveedit")return editor.RenderLiveEditor(render,args);
                    if(view=="switcher")editor.ShowModeSwitcher(true);
                    else if(view=="appearance" || view=="performance")
                        ((System.Windows.Controls.Primitives.ButtonBase)window.FindName(view=="appearance"?"ThemeTab":"PerfTab")).RaiseEvent(new RoutedEventArgs(System.Windows.Controls.Primitives.ButtonBase.ClickEvent));
                    if(args.Contains("--render-help"))editor.ShowHelp(true);
                    // --render-page <page> picks an Appearance page, e.g. wallpaper or panels.
                    if(Arg(args,"--render-page")!=null)editor.ShowAppearancePage(Arg(args,"--render-page"));
                    // --render-page qml opens Layout › QML shells (DESKTOPSTUDIO_QML_SHELLS_ROOT picks the shells folder).
                    if(Arg(args,"--render-page")!=null)editor.ShowLayoutPage(Arg(args,"--render-page"));
                    if(Arg(args,"--render-select")!=null)editor.SelectForRender(Arg(args,"--render-select"));
                    // --render-snapshot <performance.json> labels the Performance preview with a saved runtime snapshot.
                    if(Arg(args,"--render-snapshot")!=null)editor.LoadPerformanceSnapshot(Arg(args,"--render-snapshot"));
                    var content=(FrameworkElement)window.Content;
                    window.Content=null;
                    var host=new Border{Child=content,Resources=window.Resources,Background=window.Background};
                    TextElement.SetForeground(host,window.Foreground); TextElement.SetFontFamily(host,window.FontFamily); TextElement.SetFontSize(host,window.FontSize);
                    // --render-width / --render-height pick the window size, e.g. 1000 or 2560 wide.
                    int renderWidth,renderHeight;
                    if(!Int32.TryParse(Arg(args,"--render-width"),out renderWidth))renderWidth=1190;
                    if(!Int32.TryParse(Arg(args,"--render-height"),out renderHeight))renderHeight=778;
                    renderWidth=Math.Max(800,Math.Min(4000,renderWidth));
                    renderHeight=Math.Max(500,Math.Min(4000,renderHeight));
                    // The window's material is translucent: render it over a dark desktop as people see it.
                    var desk=new Border{Child=host,Background=new SolidColorBrush(Color.FromRgb(0x1E,0x1E,0x22))};
                    desk.Measure(new Size(renderWidth,renderHeight));desk.Arrange(new Rect(0,0,renderWidth,renderHeight));desk.UpdateLayout();
                    editor.Paint();desk.UpdateLayout();
                    double scale=Arg(args,"--render-scale")=="1.5"?1.5:1;
                    var bitmap=new RenderTargetBitmap((int)(renderWidth*scale),(int)(renderHeight*scale),96*scale,96*scale,PixelFormats.Pbgra32);
                    bitmap.Render(desk);
                    var encoder=new PngBitmapEncoder();encoder.Frames.Add(BitmapFrame.Create(bitmap));
                    using(var file=File.Create(render)) encoder.Save(file);
                    return 0;
                }
                window.SourceInitialized+=delegate { try {int value=1; DwmSetWindowAttribute(new WindowInteropHelper(window).Handle,20,ref value,4);}catch(DllNotFoundException){} };
                tray.Attach(window);
                editor.ExitRequested=tray.ExitDesktopStudio;
                // --select <widgetId> ("Edit in Desktop Studio" on a desktop widget); later requests arrive through the tray.
                tray.SelectRequested=id=>editor.SelectFromCommandLine(id);
                if(selectArg!=null)editor.SelectFromCommandLine(selectArg);
                app.Run(window);
                GC.KeepAlive(editor);
                return 0;
            } catch(Exception ex) {
                string report=Arg(args,"--report");
                CrashLog.Write("Studio stopped",ex);
                if(report!=null) File.WriteAllText(report,ex.ToString());
                else if(!args.Contains("--self-test")&&!args.Contains("--render")&&!args.Contains("--apply-app-themes")&&!args.Contains("--app-themes-revert-all")) MessageBox.Show(ex.GetBaseException().Message,"Desktop Studio",MessageBoxButton.OK,MessageBoxImage.Error);
                return 1;
            } finally { if(tray!=null) tray.Dispose(); }
        }
        // The widget to open from --select, or null when missing or not a plain widget ID.
        internal static string SelectArgument(string[] args)
        {
            string id=Arg(args,"--select");
            return StudioTray.ValidSelectId(id)?id:null;
        }
        internal static Window LoadWindow()
        {
            using(var xml=Assembly.GetExecutingAssembly().GetManifestResourceStream("Studio.xaml"))
            using(var reader=new StreamReader(xml)){var window=(Window)XamlReader.Parse(Palette.Prepare(reader.ReadToEnd()));Palette.Attach(window);return window;}
        }
    }
    internal static class Tests
    {
        internal static int Run(string report)
        {
            string root=Path.Combine(Path.GetTempPath(),"desktop-studio-tests-"+Guid.NewGuid().ToString("N"));
            Directory.CreateDirectory(root);
            try {
                VerifySkins();
                BarLooks.SelfTest();
                Format.CheckSkinContrast();
                WallpaperEngineLibrary.SelfTest();
                Format.DockTurnSelfTest();
                BarThickness.SelfTest();
                BarSpacing.SelfTest();
                BarPreviewSizing.ReadoutSelfTest();
                SignInStartup.SelfTest();
                MaterialProfileTests.Run();
                WidgetJoins.SelfTest();
                AccessibilityTests.Run(root);
                foreach(string name in Format.Presets) {
                    var layout=Format.Preset(name);
                    string json=Format.JsonText(layout); var loaded=Format.Parse(json);
                    Check(Format.S(loaded,"name")==name,"Preset name round trip");
                    Check(Format.Each(loaded).Count()==Format.Each(layout).Count(),"Preset widgets round trip");
                    Check(Format.Each(loaded).All(w=>Format.S(w,"id").Length>0),"Stable IDs");
                    bool hasDock=Format.Each(loaded).Any(w=>Format.S(w,"surface")=="dock");
                    Check(Format.StartsReplacementDock(loaded)==hasDock &&
                        Format.B(loaded,"matchWindowsTaskbarSize",false)==hasDock,"New dock presets follow Windows");
                    foreach(var w in Format.Each(loaded))w["enabled"]=false;
                    Check(!Format.StartsReplacementDock(loaded),"Disabled dock cannot take over the taskbar");
                }
                var legacy=Format.Preset(Format.Presets[0]);
                legacy.Remove("matchWindowsTaskbarSize");legacy.Remove("hideWindowsTaskbar");
                legacy=Format.Parse(Format.JsonText(legacy));
                Check(!Format.StartsReplacementDock(legacy) && !Format.B(legacy,"matchWindowsTaskbarSize",false),"Preserve older layouts");
                foreach(string key in new[]{"hideWindowsTaskbar","matchWindowsTaskbarSize"}){
                    legacy[key]="yes";bool invalid=false;
                    try{Format.Parse(Format.JsonText(legacy));}catch(FormatException){invalid=true;}
                    Check(invalid,"Invalid "+key+" was accepted");legacy.Remove(key);
                }
                var model=Format.Preset(Format.Presets[0]); string path=Path.Combine(root,"layout.json");
                // This persisted layout exercises the existing fixed/content/percent size controls.
                model.Remove("hideWindowsTaskbar");model.Remove("matchWindowsTaskbarSize");
                Format.Write(path,Format.JsonText(model)); var widget=Format.Each(model).First();
                widget["surface"]="desktop";widget["x"]=137;widget["type"]="addon";widget["addonId"]="sample.clock";
                Format.Write(path,Format.JsonText(model)); var loadedWidget=Format.Each(Format.Parse(File.ReadAllText(path))).First();
                Check(Format.N(loadedWidget,"x",0)==137&&Format.S(loadedWidget,"addonId")=="sample.clock","External addon and position preservation");
                string good=File.ReadAllText(path); bool refused=false;
                try{Format.Write(path,"{}");}catch(FormatException){refused=true;}
                Check(refused&&File.ReadAllText(path)==good,"Malformed save preserves previous layout");
                Format.Widgets(model).Add(widget);refused=false;try{Format.Parse(Format.JsonText(model));}catch(FormatException){refused=true;}
                Check(refused,"Duplicate instance rejection");
                var window=Program.LoadWindow();var editor=new Editor(window,path,true);
                var surfaceEditor=window.FindName("PreviewCanvas") as Canvas;Check(surfaceEditor!=null,"Editor XAML and canvas");
                window.Measure(new Size(1150,730));window.Arrange(new Rect(0,0,1150,730));window.UpdateLayout();editor.Paint();
                Check(surfaceEditor.Children.Count>0,"Populated editor canvas");
                editor.TestWindowsTaskbarControls();
                editor.TestExitButton();
                editor.TestBarMaterialControls();
                editor.TestPreviewDrag();
                editor.TestDesktopDrop();
                editor.TestNativeLine();
                editor.TestDragSnapSettings();
                editor.TestEditing();
                Format.WidgetCapabilityTest();
                Format.WidgetOverrideTest();
                editor.TestWidgetOverrides();
                editor.TestMultiSelection();
                editor.TestMergedInspector();
                editor.TestTaskButtons();
                TaskResizeTests.Run();
                if(File.Exists(Path.Combine(AppDomain.CurrentDomain.BaseDirectory,"Runtime.exe")))
                    Check(ContentResizeMetrics.ReadAdapterNames()!=null,"Read the renderer's adapter inventory for Studio resize stops");
                editor.TestWidgetContent();
                editor.TestShellPanelInspector();
                editor.TestIsland();
                editor.TestIslandDashboard();
                editor.TestMergedMedia();
                editor.TestNavigation();
                editor.TestEditorWindow();
                EditorWindowTests.RecoveredProfileResyncs(root);
                DynamicWallpapers.Test();
                editor.TestCombinedWidgets();
                editor.TestAccessibility();
                editor.TestLiveEditor();
                editor.TestQmlShells();
                editor.TestSavedProfiles();
                AppThemes.Test();
                if(report!=null) File.WriteAllText(report,"PASS: profiles, appearance inheritance and applicability, layout canvas, live drag, box selection, merged inspector, batch Undo, external edits, visualizer settings, and guarded lyric commands.");
                return 0;
            } finally { foreach(string file in Directory.GetFiles(root)) File.Delete(file); Directory.Delete(root); }
        }
        private static void VerifySkins()
        {
            var layout=Format.Preset(Format.Presets[0]);
            var clock=Format.Each(layout).First(w=>Format.S(w,"type")=="clock" && Format.S(w,"surface")=="desktop");
            foreach(var name in Format.SkinNames) {
                layout["theme"]=Format.Skin(name);
                Check(Format.MatchSkin(Format.EffectiveTheme(layout,clock))==Array.IndexOf(Format.SkinNames,name),"Inherited style "+name);
            }
            clock["theme"]=new Json{{"radius",30},{"accent","#CCDDEE"}};
            clock["finish"]="outline";
            var effective=Format.EffectiveTheme(layout,clock);
            Check(Format.S(effective,"accent")=="#CCDDEE" && Format.S(effective,"finish")=="outline" && Format.N(effective,"radius",0)==30,"Independent widget appearance");
            var global=Format.Theme(layout);global.Remove("accent");global.Remove("accent2");global.Remove("finish");
            var restored=Format.Parse(Format.JsonText(layout));
            Check(Format.S(Format.EffectiveTheme(restored,null),"accent")=="#CECECE","Neutral default accent for partial themes");
            var old=Format.Skin("Midnight");
            string[] previous={"#14151a","#1c1d24","#f4f2f7","#b6b3c1","#383942","#b9ace9","#98cbbe"};
            for(int j=0;j<previous.Length;j++)old[Format.ColorKeys[j]]=previous[j];
            old["radius"]=26;
            layout["theme"]=old;
            clock["theme"]=new Json(old){{"customKey","kept"}};
            var upgraded=Format.Parse(Format.JsonText(layout));
            var upgradedClock=Format.Each(upgraded).First(w=>Format.S(w,"id")==Format.S(clock,"id"));
            var local=(Json)upgradedClock["theme"];
            Check(Format.S(Format.Theme(upgraded),"accent")=="#CECECE" && Format.S(local,"accent2")=="#989898" &&
                  Format.N(local,"radius",0)==26 && Format.S(local,"customKey")=="kept","Saved preset colors upgrade in place");
            old["accent"]="#CADDEE";
            upgraded=Format.Parse(Format.JsonText(layout));
            Check(Format.S(Format.Theme(upgraded),"accent2")=="#98cbbe","Preserve custom palette");
            Format.MoveToSurface(clock,"top");Check(Format.N(clock,"width",0)==108 && Format.N(clock,"height",0)==36,"Compact clock size");
            Format.MoveToSurface(clock,"desktop");Check(Format.N(clock,"width",0)==352 && Format.N(clock,"height",0)==152,"Clock keeps desktop dimensions");
            clock["finish"]="bad";bool rejected=false;try{Format.Parse(Format.JsonText(layout));}catch(FormatException){rejected=true;}
            Check(rejected,"Unknown per-widget finish must be rejected");
        }
        private static void Check(bool ok,string message){if(!ok)throw new InvalidOperationException(message);}
    }
}
