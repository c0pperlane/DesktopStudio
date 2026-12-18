using System;
using System.Linq;
using System.Runtime.InteropServices;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Interop;
using System.Windows.Media;
using Json=System.Collections.Generic.Dictionary<string,object>;

namespace DesktopStudio
{
    internal sealed partial class Editor
    {
        internal void TestBarMaterialControls()
        {
            string before=Format.JsonText(layout),previousMode=mode;
            var savedHistory=history.ToArray();
            try{
                layout=Format.Preset(Format.Presets[0]);
                foreach(string k in new[]{"topBarMaterialOpacity","dockMaterialOpacity","topBarBlur","dockBlur"})layout.Remove(k);
                layout["topBarBackdrop"]="islands";layout["dockBackdrop"]="islands";
                Format.Theme(layout)["backgroundOpacity"]=100;Format.Theme(layout)["backdropBlur"]=false;
                layout["topBarOpacity"]=38; // On an old island layout this value belonged to a dormant shared face.
                var top=Format.Each(layout).First(w=>Format.S(w,"surface")=="top");
                string id=Format.S(top,"id");
                mode="theme";Refresh();
                if(MergedControl<TextBox>("Top bar opacity (%)").Text!="100" || artwork[id].BackingOpacity!=1)
                    throw new Exception("A legacy island inherited a dormant shared-bar opacity.");
                TypeMerged("Top bar opacity (%)","45");
                MergedControl<ComboBox>("Top bar blur").SelectedIndex=1;
                var material=artwork[id];
                if(Math.Abs(material.BackingOpacity-.45)>.001 || !material.BackdropBlur ||
                    MergedControl<ComboBox>("Dock blur").SelectedIndex!=0 || MergedControl<TextBox>("Dock opacity (%)").Text!="100")
                    throw new Exception("Editing an island material did not target just the top bar.");
                MergedControl<Button>("Top bar look, Strip").RaiseEvent(new RoutedEventArgs(System.Windows.Controls.Button.ClickEvent));
                var backing=barFaces["top"].Art;
                if(Math.Abs(backing.BackingOpacity-.45)>.001 || !backing.BackdropBlur ||
                    !artwork[id].ContentOnly || artwork[id].BackingOpacity!=1 ||
                    MergedControl<Button>("Top bar look, Strip, selected")==null)
                    throw new Exception("The shared bar must retain the custom material on its single background.");
                MergedControl<Button>("Reset top bar opacity").RaiseEvent(new RoutedEventArgs(System.Windows.Controls.Button.ClickEvent));
                if(layout.ContainsKey("topBarMaterialOpacity") || barFaces["top"].Art.BackingOpacity!=1)
                    throw new Exception("Reset did not restore the Strip look's opacity.");
                Undo();
                MergedControl<ComboBox>("Top bar blur").SelectedIndex=2;
                var saved=Format.Parse(System.IO.File.ReadAllText(path));
                if(Format.BarMaterialOpacity(saved,"top")!=45 || Format.B(saved,"topBarBlur",true) || barFaces["top"].Art.BackdropBlur)
                    throw new Exception("The blur override or manually edited opacity did not save.");
                MergedControl<ComboBox>("Top bar blur").SelectedIndex=0;
                if(layout.ContainsKey("topBarBlur"))throw new Exception("The inherited blur setting retained a local override.");
            }finally{
                layout=Format.Parse(before);mode=previousMode;history.Clear();history.AddRange(savedHistory);Save();Refresh();
            }
        }
    }
    internal static class MaterialProfileTests
    {
        internal static void Run()
        {
            TestBlurContour();
            var profile=Format.Preset(Format.Presets[0]);
            var item=Format.Each(profile).First();
            var theme=Format.Theme(profile);
            theme.Remove("backgroundOpacity");theme.Remove("backdropBlur");
            var legacy=Format.EffectiveTheme(profile,item);
            if(!Object.Equals(legacy.ContainsKey("backgroundOpacity")?legacy["backgroundOpacity"]:null,100) ||
               !Object.Equals(legacy.ContainsKey("backdropBlur")?legacy["backdropBlur"]:null,false))
                throw new Exception("A legacy theme must resolve to a solid unblurred background.");
            theme["backgroundOpacity"]=42;theme["backdropBlur"]=true;
            item["theme"]=new Json{{"backgroundOpacity",0}};
            var loaded=Format.Parse(Format.JsonText(profile));
            var effective=Format.EffectiveTheme(loaded,Format.Each(loaded).First());
            if(!Equals(effective["backgroundOpacity"],0) || !Equals(effective["backdropBlur"],true))
                throw new Exception("A transparent widget must inherit the global blur after reloading.");
            foreach(object bad in new object[]{-1,101,37.5,"50",true,null}){
                theme["backgroundOpacity"]=bad;RequireInvalid(profile);
            }
            theme["backgroundOpacity"]=100;
            foreach(object bad in new object[]{1,"true",null}){
                ((Json)item["theme"])["backdropBlur"]=bad;RequireInvalid(profile);
            }
        }
        static void TestBlurContour()
        {
            var window=new Window{WindowStyle=WindowStyle.None,AllowsTransparency=true,ShowInTaskbar=false,Width=240,Height=120};
            Geometry shape=null;
            var material=new SurfaceMaterial(window,()=>shape,delegate{});
            var settings=new Json{{"backgroundOpacity",52},{"backdropBlur",true}};
            material.Configure(settings);
            var region=CreateRectRgn(0,0,0,0);
            try{
                var hwnd=new WindowInteropHelper(window).EnsureHandle();
                if(material.BlurActive)throw new Exception("Blur started before the panel had an arranged face.");
                shape=new RectangleGeometry(new Rect(0,0,146,84),18,18);
                material.UpdateRegion();
                if(!SurfaceMaterial.WindowsBlurEnabled() || !System.IO.File.Exists(System.IO.Path.Combine(AppDomain.CurrentDomain.BaseDirectory,"StudioBackdrop.dll"))){
                    if(material.BlurActive)throw new Exception("A panel enabled blur without a usable compositor.");
                    return;
                }
                if(!material.BlurActive)throw new Exception("The arranged translucent face did not acquire its backdrop.");
                var scale=HwndSource.FromHwnd(hwnd).CompositionTarget.TransformToDevice;
                Func<int,int,bool> contains=(x,y)=>{
                    var point=scale.Transform(new Point(x,y));
                    return PtInRegion(region,(int)Math.Round(point.X),(int)Math.Round(point.Y));
                };
                if(GetWindowRgn(material.BackdropWindow,region)<=1 || contains(0,0) || !contains(100,42))
                    throw new Exception("A rounded flyout must blur inside its own face.");
                shape=new RectangleGeometry(new Rect(20,2,48,24),8,8);
                material.UpdateRegion();
                if(GetWindowRgn(material.BackdropWindow,region)<=1 || contains(100,42) || !contains(44,14))
                    throw new Exception("Shrinking or moving a face must replace its previous blur contour.");
                shape=null;material.UpdateRegion();
                if(material.BlurActive || material.BackdropWindow!=IntPtr.Zero)
                    throw new Exception("An empty face retained its previous blur or clipping region.");
                shape=new RectangleGeometry(new Rect(20,2,48,24),8,8);
                material.UpdateRegion();
                if(!material.BlurActive)throw new Exception("The blur did not return when the face was arranged.");
                settings["backgroundOpacity"]=100;material.Configure(settings);
                material.UpdateRegion();
                if(material.BlurActive || material.BackdropWindow!=IntPtr.Zero)
                    throw new Exception("An opaque face retained native backdrop blur.");
            }finally{DeleteObject(region);window.Close();}
        }
        [DllImport("gdi32.dll")]static extern IntPtr CreateRectRgn(int x,int y,int r,int b);
        [DllImport("gdi32.dll")]static extern bool PtInRegion(IntPtr r,int x,int y);
        [DllImport("gdi32.dll")]static extern bool DeleteObject(IntPtr obj);
        [DllImport("user32.dll")]static extern int GetWindowRgn(IntPtr window,IntPtr region);
        static void RequireInvalid(Json profile)
        {
            try{Format.Parse(Format.JsonText(profile));}
            catch(FormatException){return;}
            throw new Exception("An invalid material setting was accepted.");
        }
    }
}
