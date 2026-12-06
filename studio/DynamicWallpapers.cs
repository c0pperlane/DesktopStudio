using System;
using System.Collections.Generic;
using System.IO;
using System.Linq;
using System.Windows;
using System.Windows.Media;
using System.Windows.Media.Imaging;
using Json=System.Collections.Generic.Dictionary<string,object>;

namespace DesktopStudio
{
    // Code-drawn wallpapers in the spirit of the editor's contour backdrop: smooth, quiet and
    // drawn from the profile's palette. They render at the primary display's resolution, are
    // applied as the Windows wallpaper, and are drawn again when the Appearance colours change.
    // The profile keeps only {"dynamicWallpaper":{"name":"Silk","follow":true}}.
    internal static class DynamicWallpapers
    {
        internal static readonly string[] Names={"Contours","Silk","Dunes","Aurora","Strata","Halo"};
        internal static readonly string[] Descriptions={
            "Layered ridges traced with fine contour lines",
            "Soft ribbons of colour flowing across the screen",
            "Calm overlapping hills fading into the distance",
            "Glowing colour fields under gentle light waves",
            "Fine parallel waves, like sediment or sound",
            "Wide rings rising from a corner"};

        internal sealed class Palette
        {
            internal Color Back,Deep,Accent,Second,Ink;
            internal bool Light;
            internal string Key{get{return Back+"|"+Deep+"|"+Accent+"|"+Second+"|"+Ink;}}
        }

        static Color C(string hex,string fallback)
        {
            try{return (Color)ColorConverter.ConvertFromString(String.IsNullOrEmpty(hex)?fallback:hex);}
            catch(FormatException){return (Color)ColorConverter.ConvertFromString(fallback);}
        }
        static Color Mix(Color a,Color b,double t)
        {
            t=Math.Max(0,Math.Min(1,t));
            return Color.FromRgb((byte)Math.Round(a.R+(b.R-a.R)*t),(byte)Math.Round(a.G+(b.G-a.G)*t),(byte)Math.Round(a.B+(b.B-a.B)*t));
        }
        static Color Alpha(Color c,double a){return Color.FromArgb((byte)Math.Round(255*Math.Max(0,Math.Min(1,a))),c.R,c.G,c.B);}
        static double Luma(Color c){return (.2126*c.R+.7152*c.G+.0722*c.B)/255;}

        internal static Palette From(Json theme)
        {
            var back=C(Format.S(theme,"background"),"#161616");
            var panel=C(Format.S(theme,"panel"),"#202020");
            var p=new Palette{Accent=C(Format.S(theme,"accent"),"#CECECE"),Second=C(Format.S(theme,"accent2"),"#989898"),Ink=C(Format.S(theme,"text"),"#F2F2F2")};
            p.Light=Luma(back)>.55;
            // A wallpaper sits behind translucent bars, so it stays a little deeper than the panels.
            p.Back=p.Light?Mix(back,Colors.White,.25):Mix(back,Colors.Black,.18);
            p.Deep=p.Light?Mix(panel,p.Accent,.12):Mix(Mix(panel,Colors.Black,.45),p.Accent,.05);
            return p;
        }

        internal static Json Setting(Json layout){object v;return layout.TryGetValue("dynamicWallpaper",out v)?v as Json:null;}
        internal static void Validate(Json layout)
        {
            object raw;
            if(!layout.TryGetValue("dynamicWallpaper",out raw))return;
            var d=raw as Json;
            if(d==null || !Names.Contains(Format.S(d,"name")))throw new FormatException("Choose one of the dynamic wallpapers.");
            if(d.ContainsKey("follow") && !(d["follow"] is bool))throw new FormatException("Follow theme colours must be on or off.");
        }

        // A smooth curve through x = 0…width, sampled finely enough to look continuous at 4K.
        static StreamGeometry Wave(double width,Func<double,double> y,bool closedToBottom,double bottom)
        {
            var g=new StreamGeometry();
            using(var s=g.Open()){
                const int steps=240;
                s.BeginFigure(new Point(-20,y(-20)),closedToBottom,closedToBottom);
                var points=new List<Point>();
                for(int i=1;i<=steps;i++){double x=-20+(width+40)*i/steps;points.Add(new Point(x,y(x)));}
                s.PolyLineTo(points,true,true);
                if(closedToBottom){s.LineTo(new Point(width+20,bottom+20),false,false);s.LineTo(new Point(-20,bottom+20),false,false);}
            }
            g.Freeze();return g;
        }
        static Brush Vertical(Color top,Color bottom)
        {
            var b=new LinearGradientBrush(top,bottom,new Point(0,0),new Point(0,1));b.Freeze();return b;
        }
        static Pen Line(Color c,double width){var p=new Pen(new SolidColorBrush(c),width){LineJoin=PenLineJoin.Round};p.Freeze();return p;}

        // Draws the named design into a w × h scene.
        internal static DrawingGroup Draw(string name,Palette p,double w,double h)
        {
            var scene=new DrawingGroup();
            using(var g=scene.Open()){
                var bounds=new Rect(0,0,w,h);
                g.PushClip(new RectangleGeometry(bounds));
                var wash=new LinearGradientBrush{StartPoint=new Point(0,0),EndPoint=new Point(1,1)};
                wash.GradientStops.Add(new GradientStop(Mix(p.Back,p.Accent,p.Light?.05:.07),0));
                wash.GradientStops.Add(new GradientStop(p.Back,.55));
                wash.GradientStops.Add(new GradientStop(Mix(p.Back,p.Light?Colors.White:Colors.Black,.35),1));
                wash.Freeze();
                g.DrawRectangle(wash,null,bounds);
                double u=h/600; // Designs are tuned on a 600-unit-high canvas.
                switch(name){
                    case "Silk":Silk(g,p,w,h,u);break;
                    case "Dunes":Dunes(g,p,w,h,u);break;
                    case "Aurora":Aurora(g,p,w,h,u);break;
                    case "Strata":Strata(g,p,w,h,u);break;
                    case "Halo":Halo(g,p,w,h,u);break;
                    default:Contours(g,p,w,h,u);break;
                }
                g.Pop();
            }
            scene.Freeze();
            return scene;
        }

        static void Contours(DrawingContext g,Palette p,double w,double h,double u)
        {
            double sx=w/1000;
            Action<double,int,int,Color,int> ridge=(dy,step,lines,tint,layer)=>{
                double a=layer==1?100:0;
                Func<double,double,double> shapeY=(x,off)=>{
                    double t=x/sx;
                    // A gentle S-curve: high on the right, a valley left of centre.
                    return (350+off-200*SmoothStep(0,1050,t)+90*Math.Exp(-Math.Pow((t-300-a*.4)/170,2)))*u;
                };
                var body=Wave(w,x=>shapeY(x,dy),true,h);
                var dark=Mix(p.Deep,p.Back,layer*.35);
                g.DrawGeometry(Vertical(Mix(dark,tint,layer==0?.17:.12),Mix(dark,tint,.04)),null,body);
                g.PushClip(body);
                for(int i=0;i<lines;i++){
                    double n=i*i*.10+i*3.6,warp=Math.Sin(i/14.0)*step;
                    var contour=Wave(w,x=>shapeY(x,dy+n)+warp*.3*u*Math.Sin(x/w*Math.PI),false,h);
                    double alpha=i==0?.38:Math.Max(.04,.22-i*.0045);
                    g.DrawGeometry(null,Line(Alpha(tint,alpha),(i==0?1.65:i%5==0?1.15:.75)*Math.Max(1,u)),contour);
                }
                g.Pop();
            };
            ridge(-95,45,49,p.Accent,0);
            ridge(92,47,40,p.Second,1);
            ridge(198,31,27,p.Accent,2);
        }
        static double SmoothStep(double a,double b,double x){double t=Math.Max(0,Math.Min(1,(x-a)/(b-a)));return t*t*(3-2*t);}

        static void Silk(DrawingContext g,Palette p,double w,double h,double u)
        {
            for(int k=0;k<6;k++){
                double baseY=h*(.18+.13*k),amp=(42+k*9)*u,f=(1.6+k*.23)*Math.PI/w,phase=k*1.3;
                double thick=(70+k*14)*u;
                Func<double,double> top=x=>baseY+amp*Math.Sin(x*f+phase)+amp*.35*Math.Sin(x*f*2.7-phase);
                var ribbon=new StreamGeometry();
                using(var s=ribbon.Open()){
                    const int steps=200;
                    s.BeginFigure(new Point(-20,top(-20)),true,true);
                    var upper=new List<Point>();var lower=new List<Point>();
                    for(int i=1;i<=steps;i++){double x=-20+(w+40)*i/steps;upper.Add(new Point(x,top(x)));}
                    for(int i=steps;i>=0;i--){double x=-20+(w+40)*i/steps;lower.Add(new Point(x,top(x)+thick*(.55+.45*Math.Sin(x*f*.8+k))));}
                    s.PolyLineTo(upper,true,true);s.PolyLineTo(lower,true,true);
                }
                ribbon.Freeze();
                var tint=k%2==0?p.Accent:p.Second;
                var fill=new LinearGradientBrush{StartPoint=new Point(0,0),EndPoint=new Point(1,0)};
                fill.GradientStops.Add(new GradientStop(Alpha(tint,.02),0));
                fill.GradientStops.Add(new GradientStop(Alpha(tint,p.Light?.10:.13),.45));
                fill.GradientStops.Add(new GradientStop(Alpha(Mix(tint,p.Ink,.3),.03),1));
                fill.Freeze();
                g.DrawGeometry(fill,null,ribbon);
                g.DrawGeometry(null,Line(Alpha(Mix(tint,p.Ink,.25),.22),1.1*Math.Max(1,u)),Wave(w,top,false,h));
            }
        }

        static void Dunes(DrawingContext g,Palette p,double w,double h,double u)
        {
            for(int k=0;k<7;k++){
                double baseY=h*(.38+.085*k),amp=(30+k*6)*u,f=(1.1+k*.37)*Math.PI/w,phase=k*2.1;
                Func<double,double> y=x=>baseY+amp*Math.Sin(x*f+phase)+amp*.45*Math.Sin(x*f*2.3+phase*.7);
                var hill=Wave(w,y,true,h);
                var near=Mix(p.Deep,p.Light?Colors.White:Colors.Black,.12*k);
                var tone=Mix(near,k%2==0?p.Accent:p.Second,.10-.008*k);
                g.DrawGeometry(Vertical(tone,Mix(tone,p.Back,.6)),null,hill);
                g.DrawGeometry(null,Line(Alpha(Mix(tone,p.Ink,.5),.18),1.2*Math.Max(1,u)),Wave(w,y,false,h));
            }
        }

        static void Aurora(DrawingContext g,Palette p,double w,double h,double u)
        {
            Action<double,double,double,Color,double> glow=(cx,cy,r,c,a)=>{
                var b=new RadialGradientBrush(Alpha(c,a),Alpha(c,0)){Center=new Point(.5,.5),GradientOrigin=new Point(.5,.5)};
                b.Freeze();g.DrawEllipse(b,null,new Point(cx,cy),r*1.5,r);
            };
            glow(w*.28,h*.35,h*.55,p.Accent,p.Light?.22:.30);
            glow(w*.72,h*.55,h*.6,p.Second,p.Light?.20:.26);
            glow(w*.55,h*.15,h*.35,Mix(p.Accent,p.Ink,.4),.14);
            for(int i=0;i<36;i++){
                double baseY=h*(.30+.012*i),f=1.4*Math.PI/w,phase=i*.08;
                var line=Wave(w,x=>baseY+70*u*Math.Sin(x*f+phase)*Math.Sin(x/w*Math.PI)+18*u*Math.Sin(x*f*3.1-i*.2),false,h);
                g.DrawGeometry(null,Line(Alpha(Mix(p.Accent,p.Second,i/35.0),.05+.12*Math.Pow(Math.Sin(i/35.0*Math.PI),2)),.8*Math.Max(1,u)),line);
            }
        }

        static void Strata(DrawingContext g,Palette p,double w,double h,double u)
        {
            const int count=72;
            for(int i=0;i<count;i++){
                double t=i/(double)(count-1),baseY=h*(-.05+1.1*t);
                double f1=1.2*Math.PI/w,f2=3.4*Math.PI/w;
                var line=Wave(w,x=>baseY+38*u*Math.Sin(x*f1+i*.15)+12*u*Math.Sin(x*f2-i*.07)+26*u*Math.Sin(t*6+x/w*2),false,h);
                double alpha=.05+.20*Math.Pow(.5+.5*Math.Sin(t*Math.PI*3.2),2);
                g.DrawGeometry(null,Line(Alpha(Mix(p.Accent,p.Second,t),alpha),(i%6==0?1.3:.8)*Math.Max(1,u)),line);
            }
        }

        static void Halo(DrawingContext g,Palette p,double w,double h,double u)
        {
            var center=new Point(w*.78,h*1.08);
            var bloom=new RadialGradientBrush(Alpha(p.Accent,p.Light?.18:.22),Alpha(p.Accent,0)){Center=new Point(.5,.5),GradientOrigin=new Point(.5,.5)};
            bloom.Freeze();g.DrawEllipse(bloom,null,center,h*.9,h*.9);
            for(int i=0;i<46;i++){
                double r=h*(.12+.034*i+.0004*i*i);
                var ring=new StreamGeometry();
                using(var s=ring.Open()){
                    const int steps=240;var pts=new List<Point>();
                    for(int j=0;j<=steps;j++){
                        double a=Math.PI*2*j/steps,rr=r*(1+.012*Math.Sin(5*a+i*.3)+.006*Math.Sin(9*a-i*.2));
                        pts.Add(new Point(center.X+rr*Math.Cos(a),center.Y+rr*Math.Sin(a)));
                    }
                    s.BeginFigure(pts[0],false,true);s.PolyLineTo(pts.Skip(1).ToList(),true,true);
                }
                ring.Freeze();
                double t=i/45.0;
                g.DrawGeometry(null,Line(Alpha(Mix(p.Accent,p.Second,t),Math.Max(.03,.30-.0055*i)),(i%4==0?1.3:.8)*Math.Max(1,u)),ring);
            }
        }

        internal static BitmapSource Render(string name,Palette p,int width,int height)
        {
            var scene=Draw(name,p,width,height);
            var visual=new DrawingVisual();
            using(var dc=visual.RenderOpen())dc.DrawDrawing(scene);
            var bitmap=new RenderTargetBitmap(width,height,96,96,PixelFormats.Pbgra32);
            bitmap.Render(visual);bitmap.Freeze();
            return bitmap;
        }

        internal static string Folder{get{return Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData),"DesktopStudio","Wallpapers");}}

        // Renders the design for the primary display and saves it as a PNG. A fresh file name per
        // palette makes Windows reload the image even though the design name is the same.
        internal static string Save(string name,Palette p,int width,int height)
        {
            Directory.CreateDirectory(Folder);
            string hash=((uint)(name+"|"+p.Key+"|"+width+"x"+height).GetHashCode()).ToString("x8");
            string file=Path.Combine(Folder,"dynamic-"+name.ToLowerInvariant()+"-"+hash+".png");
            if(!File.Exists(file)){
                var encoder=new PngBitmapEncoder();
                encoder.Frames.Add(BitmapFrame.Create(Render(name,p,width,height)));
                string temp=file+".tmp";
                using(var stream=File.Create(temp))encoder.Save(stream);
                File.Copy(temp,file,true);File.Delete(temp);
            }
            // A reused image counts as the newest, so the cleanup below never ages it out.
            else try{File.SetLastWriteTimeUtc(file,DateTime.UtcNow);}catch(IOException){}catch(UnauthorizedAccessException){}
            // Keep only the newest few generated images, and never the one about to be applied.
            foreach(var old in new DirectoryInfo(Folder).GetFiles("dynamic-*.png")
                         .Where(f=>!f.FullName.Equals(file,StringComparison.OrdinalIgnoreCase))
                         .OrderByDescending(f=>f.LastWriteTimeUtc).Skip(5))
                try{old.Delete();}catch(IOException){}catch(UnauthorizedAccessException){}
            return file;
        }

        static string AppliedFile{get{return Path.Combine(Folder,"applied.txt");}}
        internal static string AppliedKey()
        {
            try{return File.Exists(AppliedFile)?File.ReadAllText(AppliedFile):"";}catch(IOException){return "";}catch(UnauthorizedAccessException){return "";}
        }
        internal static void Remember(string key)
        {
            try{Directory.CreateDirectory(Folder);File.WriteAllText(AppliedFile,key);}catch(IOException){}catch(UnauthorizedAccessException){}
        }
        internal static string KeyFor(string name,Palette p,int width,int height){return name+"|"+p.Key+"|"+width+"x"+height;}

        internal static void Test()
        {
            var dark=From(new Json{{"background","#161616"},{"panel","#202020"},{"accent","#7FB3FF"},{"accent2","#C38DFF"},{"text","#F2F2F2"}});
            var light=From(new Json{{"background","#F4F1EA"},{"panel","#FFFFFF"},{"accent","#B5651D"},{"accent2","#2E6F95"},{"text","#202020"}});
            if(dark.Light || !light.Light || dark.Key==light.Key)throw new Exception("Dynamic wallpaper palettes must follow the appearance colours.");
            foreach(var name in Names){
                var image=Render(name,dark,160,100);
                var pixels=new byte[160*100*4];image.CopyPixels(pixels,160*4,0);
                var distinct=new HashSet<int>();
                for(int i=0;i<pixels.Length;i+=4)distinct.Add(pixels[i]|pixels[i+1]<<8|pixels[i+2]<<16);
                if(distinct.Count<40)throw new Exception("The "+name+" wallpaper rendered too flat ("+distinct.Count+" colours).");
                if(pixels.Where((b,i)=>i%4==3).Any(a=>a!=255))throw new Exception("The "+name+" wallpaper must be opaque.");
            }
            var darkSilk=Render("Silk",dark,64,40);var lightSilk=Render("Silk",light,64,40);
            var pa=new byte[64*40*4];var pb=new byte[64*40*4];darkSilk.CopyPixels(pa,64*4,0);lightSilk.CopyPixels(pb,64*4,0);
            if(pa.SequenceEqual(pb))throw new Exception("A dynamic wallpaper must change with the palette.");
            var layout=new Json{{"dynamicWallpaper",new Json{{"name","Strata"},{"follow",true}}}};Validate(layout);
            bool refused=false;try{Validate(new Json{{"dynamicWallpaper",new Json{{"name","Nope"}}}});}catch(FormatException){refused=true;}
            if(!refused)throw new Exception("An unknown dynamic wallpaper was accepted.");
        }
    }

    internal sealed partial class Editor
    {
        static System.Drawing.Size PrimaryPixels()
        {
            var screen=System.Windows.Forms.Screen.PrimaryScreen;
            return screen==null?new System.Drawing.Size(1920,1080):screen.Bounds.Size;
        }

        // Renders and applies the chosen dynamic wallpaper when the design, palette or display size changed.
        void SyncDynamicWallpaper(bool force=false)
        {
            if(test)return;
            var setting=DynamicWallpapers.Setting(layout);
            if(setting==null)return;
            if(!force && !Format.B(setting,"follow",true))return;
            string name=Format.S(setting,"name","Silk");
            var palette=DynamicWallpapers.From(Format.EffectiveTheme(layout,null));
            var size=PrimaryPixels();
            string key=DynamicWallpapers.KeyFor(name,palette,size.Width,size.Height);
            if(!force && key==DynamicWallpapers.AppliedKey())return;
            window.Dispatcher.BeginInvoke((Action)delegate{
                try{
                    string file=DynamicWallpapers.Save(name,palette,size.Width,size.Height);
                    WallpaperSettings.SetWindowsImage(file,"fill");
                    DynamicWallpapers.Remember(key);
                    Note("Drew the "+name+" wallpaper in your appearance colours.");
                }catch(Exception e){Note("Could not apply the dynamic wallpaper. "+e.GetBaseException().Message);}
            },System.Windows.Threading.DispatcherPriority.Background);
        }

        void DynamicWallpaperGallery()
        {
            Section("Dynamic Wallpapers");
            Explain("Generated wallpapers drawn in your theme colours. They are redrawn when you change the style or palette.");
            RelatedLink("Theme colours","desktop");
            var setting=DynamicWallpapers.Setting(layout);
            string chosen=setting==null?"":Format.S(setting,"name");
            var palette=DynamicWallpapers.From(Format.EffectiveTheme(layout,null));
            var grid=new System.Windows.Controls.Primitives.UniformGrid{Columns=2,Margin=new Thickness(0,4,0,4)};
            for(int i=0;i<DynamicWallpapers.Names.Length;i++){
                string name=DynamicWallpapers.Names[i];
                var art=new DrawingBrush(DynamicWallpapers.Draw(name,palette,320,200)){Stretch=Stretch.UniformToFill};art.Freeze();
                var swatch=new System.Windows.Controls.Border{Height=62,CornerRadius=new CornerRadius(8),Background=art};
                var label=Text(name,12,name==chosen);label.Margin=new Thickness(2,5,0,0);
                var content=new System.Windows.Controls.StackPanel();content.Children.Add(swatch);content.Children.Add(label);
                var accent=Format.S(Format.EffectiveTheme(layout,null),"accent");
                var button=new System.Windows.Controls.Button{Content=content,Padding=new Thickness(5),Margin=new Thickness(0,0,5,6),
                    HorizontalContentAlignment=HorizontalAlignment.Stretch,ToolTip=DynamicWallpapers.Descriptions[i],
                    BorderBrush=Brush(name==chosen?accent:"#404040")};
                System.Windows.Automation.AutomationProperties.SetName(button,name+" dynamic wallpaper"+(name==chosen?", selected":""));
                System.Windows.Automation.AutomationProperties.SetHelpText(button,DynamicWallpapers.Descriptions[i]);
                button.Click+=delegate{
                    // Forget the last applied design so the edit below always draws and applies it once.
                    if(!test)DynamicWallpapers.Remember("");
                    Change(()=>{layout.Remove("wallpaper");layout["dynamicWallpaper"]=new Json{{"name",name},{"follow",true}};},"Chose the "+name+" wallpaper.");
                };
                grid.Children.Add(button);
            }
            Side.Children.Add(grid);
            if(setting!=null){
                Check("Follow theme colours",Format.B(setting,"follow",true),v=>{
                    Change(()=>DynamicWallpapers.Setting(layout)["follow"]=v,v?"The wallpaper follows your colours.":"The wallpaper keeps its current colours.");
                    if(v)SyncDynamicWallpaper();
                });
                Button("Draw again now",()=>SyncDynamicWallpaper(true));
                Button("Stop using a dynamic wallpaper",()=>Change(()=>layout.Remove("dynamicWallpaper"),"The current wallpaper stays; it is no longer redrawn."));
            }
        }
    }
}
