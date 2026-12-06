using System;
using System.Linq;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Controls.Primitives;
using System.Windows.Media;
using System.Windows.Media.Imaging;
using Json=System.Collections.Generic.Dictionary<string,object>;

namespace DesktopStudio
{
    internal sealed partial class Editor
    {
        // VPN status, camera/mic in use, lock keys and language, and storage: library entries,
        // accessible names, previews at every scale, and their content options.
        internal static readonly string[] LocalWidgetTypes={"vpn","privacy","lockKeys","storage"};
        void TestLocalWidgets()
        {
            var saved=Format.JsonText(layout);var oldHistory=history.ToArray();
            try{
                Library();
                var buttons=Get<StackPanel>("Library").Children.OfType<Button>().ToArray();
                foreach(string type in LocalWidgetTypes){
                    string label=Format.Label(type);
                    if(label==type || Icon(type)=="")throw new Exception(type+" needs a library label and symbol.");
                    if(!BarPreviewSizing.ResponsiveReadout(type) || BarPreviewSizing.Caption(Format.Widget(type,"top","right",160,36),DateTime.Now).Length==0)
                        throw new Exception(type+" has no bar preview reading.");
                    var add=buttons.FirstOrDefault(b=>System.Windows.Automation.AutomationProperties.GetName(b)=="Add "+label);
                    if(add==null)throw new Exception("The library has no accessible Add button for "+label+".");
                    int before=Format.Widgets(layout).Count;
                    add.RaiseEvent(new RoutedEventArgs(ButtonBase.ClickEvent));
                    var added=Format.Each(layout).LastOrDefault();
                    if(Format.Widgets(layout).Count!=before+1 || added==null || Format.S(added,"type")!=type)
                        throw new Exception("Adding "+label+" from the library failed.");
                    Format.Parse(Format.JsonText(layout)); // The saved profile stays valid.
                    foreach(double scale in new[]{1.0,1.25,1.5,2.0}){
                        if(BlankArt(Format.Widget(type,"top","right",186,36),186,36,scale))throw new Exception(label+" bar preview is blank at "+scale*96+" DPI.");
                        if(BlankArt(Format.Widget(type,"desktop","left",208,92),208,92,scale))throw new Exception(label+" desktop preview is blank at "+scale*96+" DPI.");
                    }
                }
                CheckContentArtwork("lockKeys","keyboardShow","both","locks",186,36);
                CheckContentArtwork("lockKeys","keyboardShow","both","language",208,92);
                CheckContentArtwork("storage","storageDrive","system","all",260,130);
                var keys=Format.Widget("lockKeys","top","right",160,36);keys["keyboardShow"]="locks";
                if(BarPreviewSizing.Caption(keys,DateTime.Now)!="Num")throw new Exception("Lock keys preview ignores its setting.");
                // The VPN click action (Mullvad): offered as a dropdown, the three values accepted, others refused.
                var vpn=Format.Widget("vpn","top","right",160,36);
                var click=Format.WidgetContentOptions.FirstOrDefault(s=>s.Key=="vpnClick");
                if(click==null || !click.Applies(vpn) || String.Join("|",click.Values)!="toggle|app|none" || click.Labels.Length!=3)
                    throw new Exception("The VPN widget has no click action setting.");
                foreach(string value in click.Values){vpn["vpnClick"]=value;Format.ValidateWidgetContent(vpn);}
                vpn["vpnClick"]="explode";bool refused=false;
                try{Format.ValidateWidgetContent(vpn);}catch(FormatException){refused=true;}
                if(!refused)throw new Exception("An unknown VPN click action was accepted.");
                if(BarPreviewSizing.BarCaption(Format.Widget("vpn","top","right",160,36),DateTime.Now)!="Connected · Frankfurt")
                    throw new Exception("The VPN bar preview lacks its city.");
                // Privacy and Lock keys bars keep their detail on one line; the card keeps its short value.
                var privacy=Format.Widget("privacy","top","right",160,36);
                if(BarPreviewSizing.BarCaption(privacy,DateTime.Now)!="Mic · Teams" || BarPreviewSizing.Caption(privacy,DateTime.Now)!="Microphone in use" ||
                   Format.PrivacyCaption(true,true)!="Both in use" || WidgetArt.PreviewGlyph("privacy")!="microphone")
                    throw new Exception("The privacy previews do not match the runtime's wording.");
                keys["keyboardShow"]="both";
                if(BarPreviewSizing.BarCaption(keys,DateTime.Now)!="ENG UK · Num" || !BarPreviewSizing.ReadoutDetail(keys).Contains("Scroll Lock off"))
                    throw new Exception("The lock keys bar preview lacks the region or Scroll Lock.");
                // Storage: "All drives" only with a second fixed drive; a saved "all" still loads; a chosen letter previews itself.
                Func<string[],string[]> offered=letters=>Format.StorageDriveSetting("C",letters.Select(l=>new System.Collections.Generic.KeyValuePair<string,string>(l,""))).Values;
                if(offered(new[]{"C"}).Contains("all") || !offered(new[]{"C","D"}).Contains("all") || String.Join("|",offered(new[]{"C","D"}))!="system|D|all")
                    throw new Exception("All drives must be offered only with more than one fixed drive.");
                var storage=Format.Widget("storage","desktop","left",208,92);storage["storageDrive"]="all";Format.ValidateWidgetContent(storage);
                storage["storageDrive"]="F";
                if(BarPreviewSizing.Caption(storage,DateTime.Now)!="F: 800 GiB free")throw new Exception("The storage preview ignores the chosen drive letter.");
            }finally{
                layout=Format.Parse(saved);history.Clear();history.AddRange(oldHistory);
                SetSelectedIds(new string[0]);Save();Refresh();
            }
        }
        static bool BlankArt(Json w,int width,int height,double scale)
        {
            var theme=Format.Skin("Midnight");
            Func<Json,byte[]> render=item=>{
                var art=new WidgetArt(item,theme,height<=46,width,height,new DateTime(2025,7,15,19,3,0),1){Width=width,Height=height};
                var canvas=new Canvas();
                VisualTreeHelper.SetRootDpi(canvas,new DpiScale(scale,scale));
                canvas.Children.Add(art);
                var size=new Size(width,height);
                canvas.Measure(size);canvas.Arrange(new Rect(size));canvas.UpdateLayout();
                int pw=(int)Math.Ceiling(width*scale),ph=(int)Math.Ceiling(height*scale);
                var bmp=new RenderTargetBitmap(pw,ph,96*scale,96*scale,PixelFormats.Pbgra32);bmp.Render(canvas);
                var pixels=new byte[pw*ph*4];bmp.CopyPixels(pixels,pw*4,0);return pixels;
            };
            var empty=new Json(w);empty["type"]="spacer";
            var a=render(w);var b=render(empty);
            int differ=0;for(int i=0;i<a.Length;i++)if(a[i]!=b[i])differ++;
            return differ<40;
        }
    }
}
