using System;
using System.Linq;
using System.Windows;
using System.Windows.Automation;
using System.Windows.Controls;
using System.Windows.Controls.Primitives;
using System.Windows.Media;
using Json=System.Collections.Generic.Dictionary<string,object>;

namespace DesktopStudio
{
    // Named combinations of edge shape, background and opacity for the top bar and dock.
    // They are original looks informed by the tonal edge-blended bars of Caelestia and end-4,
    // Seelen UI's full-width toolbar and the floating DockLike-style Windhawk taskbars.
    internal static class BarLooks
    {
        internal sealed class Look
        {
            internal string Name, Hint, Edge, Backdrop;
            internal int Opacity;
        }
        // Rows: separate islands, one solid bar, one translucent bar. Columns: floating, flush, melt.
        internal static readonly Look[] All = {
            new Look{Name="Islands",Edge="floating",Backdrop="islands",Opacity=100,Hint="Separate rounded islands with space around each group"},
            new Look{Name="Seated",Edge="flush",Backdrop="islands",Opacity=100,Hint="Separate islands seated on the screen edge"},
            new Look{Name="Tabs",Edge="melt",Backdrop="islands",Opacity=100,Hint="Separate islands that each curve into the edge"},
            new Look{Name="Pill",Edge="floating",Backdrop="continuous",Opacity=92,Hint="One rounded bar that floats clear of the screen edge"},
            new Look{Name="Strip",Edge="flush",Backdrop="continuous",Opacity=100,Hint="A full-length bar seated on the screen edge"},
            new Look{Name="Melt",Edge="melt",Backdrop="continuous",Opacity=96,Hint="One bar whose ends curve into the screen edge"},
            new Look{Name="Frost",Edge="floating",Backdrop="continuous",Opacity=62,Hint="A translucent floating bar"},
            new Look{Name="Glass",Edge="flush",Backdrop="continuous",Opacity=62,Hint="A translucent full-length bar"},
            new Look{Name="Haze",Edge="melt",Backdrop="continuous",Opacity=62,Hint="A translucent bar that melts into the edge"}
        };
        static string EdgeKey(string surface){return surface=="dock"?"dockEdgeStyle":"topBarEdgeStyle";}
        internal static int Match(Json layout,string surface)
        {
            string edge=Format.EdgeStyle(layout,surface),backdrop=Format.S(layout,Format.BarBackdropKey(surface),"islands");
            int opacity=Format.N(layout,Format.BarOpacityKey(surface),100);
            for(int i=0;i<All.Length;i++)
                if(All[i].Edge==edge && All[i].Backdrop==backdrop && (backdrop=="islands" || All[i].Opacity==opacity))return i;
            return -1;
        }
        internal static void Apply(Json layout,string surface,Look look)
        {
            string material=Format.BarMaterialOpacityKey(surface),preset=Format.BarOpacityKey(surface);
            // Older editors stored hand-entered percentages in the preset slot.
            // Preserve an unlisted value when first switching to a named look.
            if(!layout.ContainsKey(material) && layout.ContainsKey(preset) && Format.OneBar(layout,surface) && Match(layout,surface)<0)
                layout[material]=layout[preset];
            layout[EdgeKey(surface)]=look.Edge;
            layout[Format.BarBackdropKey(surface)]=look.Backdrop;
            if(look.Backdrop=="continuous")layout[preset]=look.Opacity;
        }
        internal static void SelfTest()
        {
            foreach(string key in new[]{"topBarBlur","dockBlur","topBarMaterialOpacity","dockMaterialOpacity"}){
                var bad=Format.Preset(Format.Presets[0]);bad[key]="yes";
                bool rejected=false;try{Format.Parse(Format.JsonText(bad));}catch(FormatException){rejected=true;}
                if(!rejected)throw new InvalidOperationException("Invalid bar material accepted: "+key);
            }
            foreach(string surface in new[]{"top","dock"})
                for(int i=0;i<All.Length;i++){
                    var layout=Format.Preset(Format.Presets[0]);
                    layout["topBarEdgeStyle"]="floating";layout["dockEdgeStyle"]="floating";
                    layout["topBarBackdrop"]="islands";layout["dockBackdrop"]="islands";
                    Apply(layout,surface,All[i]);
                    var loaded=Format.Parse(Format.JsonText(layout));
                    if(Match(loaded,surface)!=i)throw new InvalidOperationException("Bar look "+All[i].Name+" did not round trip on the "+surface+" surface.");
                    string other=surface=="top"?"dock":"top";
                    if(Format.EdgeStyle(loaded,other)!="floating" || Format.OneBar(loaded,other))throw new InvalidOperationException("Bar look changed the other bar.");
                }
            var custom=Format.Preset(Format.Presets[0]);custom.Remove("topBarMaterialOpacity");custom["topBarBackdrop"]="continuous";custom["topBarOpacity"]=40;
            if(Match(custom,"top")!=-1)throw new InvalidOperationException("An unlisted shared-bar opacity is a custom bar look.");
            Apply(custom,"top",All[0]);
            if(Format.BarMaterialOpacity(custom,"top")!=40)throw new InvalidOperationException("Switching looks lost the legacy custom bar opacity.");
            for(int i=0;i<All.Length;i++)for(int j=0;j<i;j++)
                if(All[i].Edge==All[j].Edge && All[i].Backdrop==All[j].Backdrop && (All[i].Backdrop=="islands" || All[i].Opacity==All[j].Opacity))
                    throw new InvalidOperationException("Bar looks "+All[i].Name+" and "+All[j].Name+" are identical.");
        }
    }

    // A whole bar's thickness: height for the top bar and a bottom dock, width for a side dock.
    // Stored on the profile so items added later adopt it; each item keeps an ordinary fixed size.
    internal static class BarThickness
    {
        internal const int Min=24,Max=160;
        internal static string Key(string surface){return surface=="top"?"topBarThickness":"dockThickness";}
        internal static bool Side(Json layout,string surface){return surface=="dock" && Format.Vertical(Format.Edge(layout,"dock"));}
        internal static void Validate(Json layout)
        {
            foreach(var surface in new[]{"top","dock"}){
                object v;
                if(layout.TryGetValue(Key(surface),out v) && (!(v is int) || (int)v<Min || (int)v>Max))
                    throw new FormatException("Bar thickness must be a whole number from "+Min+" to "+Max+" DIP.");
            }
        }
        internal static void Apply(Json widget,Json layout)
        {
            string surface=Format.S(widget,"surface");
            if(!Format.IsBar(surface) || !layout.ContainsKey(Key(surface)))return;
            bool side=Side(layout,surface);
            widget[side?"barWidthMode":"barHeightMode"]="fixed";
            widget[side?"width":"height"]=Format.N(layout,Key(surface),40);
        }
        internal static void Set(Json layout,string surface,int? value)
        {
            if(value.HasValue)layout[Key(surface)]=value.Value;else layout.Remove(Key(surface));
            bool side=Side(layout,surface);
            foreach(var w in Format.Each(layout).Where(w=>Format.S(w,"surface")==surface)){
                if(value.HasValue)Apply(w,layout);
                else w[side?"barWidthMode":"barHeightMode"]="content";
            }
        }
        internal static void SelfTest()
        {
            var layout=Format.Preset(Format.Presets[0]);
            Set(layout,"dock",56);
            var dock=Format.Each(layout).Where(w=>Format.S(w,"surface")=="dock").ToArray();
            if(dock.Length==0 || dock.Any(w=>Format.S(w,"barHeightMode")!="fixed" || Format.N(w,"height",0)!=56))
                throw new InvalidOperationException("Dock height must reach every dock item.");
            if(Format.Each(layout).Any(w=>Format.S(w,"surface")=="top" && Format.S(w,"barHeightMode")=="fixed" && Format.N(w,"height",0)==56))
                throw new InvalidOperationException("Dock height changed the top bar.");
            var loaded=Format.Parse(Format.JsonText(layout));
            if(Format.N(loaded,"dockThickness",0)!=56)throw new InvalidOperationException("Dock height must survive a reload.");
            var added=Format.Widget("volume","dock","right",100,40);Apply(added,layout);
            if(Format.N(added,"height",0)!=56)throw new InvalidOperationException("A new dock item must adopt the dock height.");
            Set(layout,"dock",null);
            if(layout.ContainsKey("dockThickness") || dock.Any(w=>Format.S(w,"barHeightMode")!="content"))
                throw new InvalidOperationException("Auto must return dock items to fitted heights.");
            layout["topBarThickness"]=12;bool refused=false;
            try{Format.Parse(Format.JsonText(layout));}catch(FormatException){refused=true;}
            if(!refused)throw new InvalidOperationException("A bar thinner than 24 DIP was accepted.");
        }
    }

    // Optional spacing for a bar, matching the runtime: the gap between a floating bar and the
    // screen edge, and one item height shared by every item, centred inside the bar's thickness.
    internal static class BarSpacing
    {
        internal const int GapMin=0,GapMax=64,ItemMin=16,ItemMax=160,DefaultGap=6;
        internal static string GapKey(string surface){return surface=="top"?"topBarEdgeGap":"dockEdgeGap";}
        internal static string ItemKey(string surface){return surface=="top"?"topBarItemHeight":"dockItemHeight";}
        internal static double Gap(Json layout,string surface,string style)
        {
            return style!="floating"?0:Format.N(layout,GapKey(surface),DefaultGap);
        }
        internal static bool CustomGap(Json layout,string surface){return layout.ContainsKey(GapKey(surface));}
        internal static int Item(Json layout,string surface){return Format.N(layout,ItemKey(surface),0);}
        // The thickness items are centred in: the bar thickness when items share a size, else 0.
        internal static double Band(Json layout,string surface)
        {
            return Item(layout,surface)>0?Format.N(layout,BarThickness.Key(surface),0):0;
        }
        internal static void Validate(Json layout)
        {
            foreach(var surface in new[]{"top","dock"}){
                object v;
                if(layout.TryGetValue(GapKey(surface),out v) && (!(v is int) || (int)v<GapMin || (int)v>GapMax))
                    throw new FormatException("A bar's gap from the screen edge must be a whole number from "+GapMin+" to "+GapMax+" DIP.");
                if(layout.TryGetValue(ItemKey(surface),out v) && (!(v is int) || (int)v<ItemMin || (int)v>ItemMax))
                    throw new FormatException("A bar's item height must be a whole number from "+ItemMin+" to "+ItemMax+" DIP.");
                if(layout.TryGetValue(Format.BarRadiusKey(surface),out v) && (!(v is int) || (int)v<0 || (int)v>64))
                    throw new FormatException("A bar's corner radius must be a whole number from 0 to 64 DIP, or Auto.");
            }
            object strength;
            if(layout.TryGetValue("highlightOpacity",out strength) && (!(strength is int) || (int)strength<0 || (int)strength>200))
                throw new FormatException("Hover and selection strength must be a whole percentage from 0 to 200.");
            object frost;
            if(layout.TryGetValue("highlightBlur",out frost) && !(frost is bool))
                throw new FormatException("Frosted hover must be true or false.");
            if(layout.TryGetValue("animations",out frost) && !(frost is bool))
                throw new FormatException("Animations must be on or off.");
            if(layout.TryGetValue("dockOnTaskbarLine",out frost) && !(frost is bool))
                throw new FormatException("The taskbar line setting must be on or off.");
        }
        internal static void SelfTest()
        {
            var layout=Format.Preset(Format.Presets[0]);
            foreach(string k in new[]{"topBarEdgeGap","topBarItemHeight","topBarThickness","topBarRadius","dockRadius"})layout.Remove(k);
            layout["dockEdgeGap"]=20;layout["dockItemHeight"]=32;layout["dockThickness"]=56;
            var loaded=Format.Parse(Format.JsonText(layout));
            if(Gap(loaded,"dock","floating")!=20 || Gap(loaded,"dock","flush")!=0 || Item(loaded,"dock")!=32 || Band(loaded,"dock")!=56)
                throw new InvalidOperationException("Dock spacing must survive a reload.");
            if(Gap(loaded,"top","floating")!=DefaultGap || Item(loaded,"top")!=0 || Band(loaded,"top")!=0)
                throw new InvalidOperationException("Dock spacing changed the top bar.");
            // A bar's own radius reaches its items and background; Auto follows the widget style.
            loaded["dockRadius"]=6;loaded=Format.Parse(Format.JsonText(loaded));
            var dockItem=Format.Widget("volume","dock","right",100,40);var topItem=Format.Widget("clock","top","right",100,40);
            if(Format.N(Format.EffectiveTheme(loaded,dockItem),"radius",-1)!=6 || Format.SurfaceRadius(loaded,"dock")!=6 ||
               Format.N(Format.EffectiveTheme(loaded,topItem),"radius",-1)!=Format.N(Format.EffectiveTheme(loaded,null),"radius",-2))
                throw new InvalidOperationException("Bar corner radius must apply to its own bar only.");
            foreach(var bad in new object[]{-1,65,"8",12.5}){
                var copy=Format.Parse(Format.JsonText(layout));copy["dockEdgeGap"]=bad;
                bool refused=false;try{Format.Parse(Format.JsonText(copy));}catch(FormatException){refused=true;}
                if(!refused)throw new InvalidOperationException("An invalid dock gap was accepted: "+bad);
            }
        }
    }

    internal sealed partial class Editor
    {
        void BarSpacingFields(string surface)
        {
            bool side=BarThickness.Side(layout,surface);
            string name=surface=="top"?"Top bar":"Dock";
            // Auto keeps the corner radius set for widgets under Style.
            DipField(name+" corner radius (DIP)",Format.BarRadiusKey(surface),0,64,"Auto",name+" corner radius");
            DipField(name+" gap from edge (DIP)",BarSpacing.GapKey(surface),BarSpacing.GapMin,BarSpacing.GapMax,
                     "Default",name+" gap from the screen edge");
            DipField(name+(side?" item width":" item height")+" (DIP)",BarSpacing.ItemKey(surface),BarSpacing.ItemMin,BarSpacing.ItemMax,
                     "Auto",name+(side?" item width":" item height"));
            if(surface=="dock" && !side){
                Check("Sit on the Windows taskbar line",Format.B(layout,"dockOnTaskbarLine",false),v=>Change(()=>{
                    if(v)layout["dockOnTaskbarLine"]=true;else layout.Remove("dockOnTaskbarLine");
                },v?"The dock sits where Windows' taskbar was.":"The dock keeps its gap from the screen edge."));
                Explain("Off: a floating dock keeps the gap above. On: it lines up with Windows' hidden taskbar, close to the screen edge.");
            }
        }
        // Strength of hover and selection fills, as a percentage of the stock highlight.
        void HighlightStrengthField()
        {
            DipField("Hover and selection strength (%)","highlightOpacity",0,200,"Default","Hover and selection strength","%");
            Check("Frosted hover on translucent items",Format.B(layout,"highlightBlur",false),
                  v=>Change(()=>{if(v)layout["highlightBlur"]=true;else layout.Remove("highlightBlur");},
                            v?"Hovered translucent items now show a frosted backdrop.":"Hovered items no longer blur their backdrop."));
        }
        // A whole-number setting stored on the profile; clearing it restores the default.
        void DipField(string label,string key,int min,int max,string empty,string name,string unit="DIP")
        {
            Field(label,layout.ContainsKey(key)?Format.N(layout,key,0).ToString():empty,text=>{
                text=text.Trim();
                if(text.Length==0 || text.Equals(empty,StringComparison.OrdinalIgnoreCase)){
                    if(layout.ContainsKey(key))Change(()=>layout.Remove(key),name+" uses the default.");
                    else Refresh();
                    return;
                }
                int n;
                if(!Int32.TryParse(text,out n) || n<min || n>max){
                    Refresh();Note(name+" must be from "+min+" to "+max+" "+unit+", or "+empty+".");return;
                }
                Change(()=>layout[key]=n,"Set the "+name.ToLowerInvariant()+" to "+n+(unit=="%"?"%.":" "+unit+"."));
            });
        }
        // A floating bottom dock that replaced Explorer's taskbar sits on the taskbar's line.
        internal void TestNativeLine()
        {
            if(displaySizes.Count==0)return;
            int index=MonitorIndex;
            var original=displaySizes[index];string device=original.Item1;
            MonitorContact saved;bool had=displaySides.TryGetValue(device,out saved);
            var keptDock=new[]{"dockEdgeGap","dockThickness","dockItemHeight"}.Where(k=>layout.ContainsKey(k)).ToDictionary(k=>k,k=>layout[k]);
            foreach(string k in keptDock.Keys)layout.Remove(k);
            try{
                displaySizes[index]=Tuple.Create(device,original.Item2,original.Item3,1.0);
                var screen=new System.Drawing.Rectangle(0,0,1200,800);
                var native=MonitorWorkArea.Contact(screen,screen,MonitorSides.None);
                native.NativeTaskbarPixels=48;native.ReplacedNativeEdge=MonitorSides.Bottom;displaySides[device]=native;
                Func<int,Rect> place=height=>{
                    var item=Format.Widget("volume","dock","right",100,height);item["barHeightMode"]="fixed";item["barWidthMode"]="fixed";
                    return BarPlacements(new[]{item},"bottom",1200,800,1,"floating").Single().Value;
                };
                bool wasOnLine=layout.ContainsKey("dockOnTaskbarLine");
                // By default the dock keeps its floating gap even where Windows' taskbar was.
                if(Math.Abs(place(40).Bottom-794)>.001)
                    throw new InvalidOperationException("A floating dock keeps its gap from the screen edge by default.");
                layout["dockOnTaskbarLine"]=true;
                bool onLine=Math.Abs(place(48).Bottom-800)<=.001 && Math.Abs(place(40).Bottom-796)<=.001 && Math.Abs(place(60).Bottom-794)<=.001;
                if(!wasOnLine)layout.Remove("dockOnTaskbarLine");
                if(!onLine)throw new InvalidOperationException("With the option on, a floating dock must sit on Windows' taskbar line.");
                layout["dockOnTaskbarLine"]=true;
                native.ReplacedNativeEdge=MonitorSides.None;displaySides[device]=native;
                bool kept=Math.Abs(place(48).Bottom-794)<=.001;
                if(!wasOnLine)layout.Remove("dockOnTaskbarLine");
                if(!kept)throw new InvalidOperationException("A dock above Explorer's taskbar keeps its floating gap.");
            }finally{
                displaySizes[index]=original;
                if(had)displaySides[device]=saved;else displaySides.Remove(device);
                foreach(var pair in keptDock)layout[pair.Key]=pair.Value;
            }
        }
        void BarThicknessField(string surface)
        {
            bool side=BarThickness.Side(layout,surface);
            string name=(surface=="top"?"Top bar":"Dock")+(side?" width":" height");
            string label=name+" (DIP)";
            string key=BarThickness.Key(surface);
            Field(label,layout.ContainsKey(key)?Format.N(layout,key,40).ToString():"Auto",text=>{
                text=text.Trim();
                if(text.Length==0 || text.Equals("auto",StringComparison.OrdinalIgnoreCase)){
                    if(layout.ContainsKey(key))Change(()=>BarThickness.Set(layout,surface,null),name+" now fits its items.");
                    else Refresh();
                    return;
                }
                int n;
                if(!Int32.TryParse(text,out n) || n<BarThickness.Min || n>BarThickness.Max){
                    Refresh();Note(name+" must be from "+BarThickness.Min+" to "+BarThickness.Max+" DIP, or Auto.");return;
                }
                Change(()=>BarThickness.Set(layout,surface,n),"Set the "+name.ToLowerInvariant()+" to "+n+" DIP.");
            });
        }
        // Render harness: open one widget's inspector with its customization section expanded.
        internal void SelectForRender(string id)
        {
            expandedWidget=id;
            Choose(id);
        }
        void BarLookSelector(string surface)
        {
            string name=surface=="top"?"Top bar":"Dock";
            var theme=Format.EffectiveTheme(layout,null);
            string edge=Format.Edge(layout,surface);
            int chosen=BarLooks.Match(layout,surface);
            Label(name+" look"+(chosen<0?" · Custom":""));
            var grid=new UniformGrid{Columns=3,Margin=new Thickness(0,1,0,4)};
            for(int i=0;i<BarLooks.All.Length;i++){
                var look=BarLooks.All[i];
                bool active=i==chosen,hc=SystemParameters.HighContrast;
                var caption=Text(look.Name,11.5,active);caption.HorizontalAlignment=HorizontalAlignment.Center;
                var content=new StackPanel();content.Children.Add(LookSwatch(edge,look,theme));content.Children.Add(caption);
                var option=new Button{Content=content,Padding=new Thickness(2,4,2,3),Margin=new Thickness(0,0,3,3),
                    Background=hc?SystemColors.WindowBrush:Brush(active?"#303030":"#212121"),
                    BorderBrush=hc?SystemColors.WindowTextBrush:Brush(active?Format.S(theme,"accent"):"#424242"),ToolTip=look.Hint};
                AutomationProperties.SetName(option,name+" look, "+look.Name+(active?", selected":""));
                AutomationProperties.SetHelpText(option,look.Hint);
                option.Click+=delegate{if(!active)Change(()=>BarLooks.Apply(layout,surface,look),"Applied the "+look.Name+" look to the "+name.ToLowerInvariant()+".");};
                grid.Children.Add(option);
            }
            Side.Children.Add(grid);
        }
        static FrameworkElement LookSwatch(string edge,BarLooks.Look look,Json theme)
        {
            const double W=52,H=28;
            bool vertical=Format.Vertical(edge),hc=SystemParameters.HighContrast,shared=look.Backdrop=="continuous";
            double length=vertical?H:W,depth=vertical?10:8,offset=look.Edge=="floating"?3:.6; // Half a pen in, so edge strokes stay inside the frame.
            var line=new Pen(hc?SystemColors.WindowTextBrush:Brush(Format.S(theme,"muted")),1.1);
            var color=((SolidColorBrush)Brush(Format.S(theme,"panel"))).Color;
            Brush fill=hc?SystemColors.WindowBrush:new SolidColorBrush(Color.FromArgb((byte)Math.Round(255*(shared?Math.Max(.18,look.Opacity/100.0):1)),color.R,color.G,color.B));
            var ink=hc?SystemColors.WindowTextBrush:Brush(Format.S(theme,"text"));
            var spans=shared?new[]{new[]{look.Edge=="flush"?0:3,length-(look.Edge=="flush"?0:6)}}:
                new[]{new[]{3,length*.26},new[]{(length-length*.26)/2,length*.26},new[]{length-3-length*.26,length*.26}};
            Func<double,double,double,double,Rect> place=(u,v,along,across)=>edge=="bottom"?new Rect(u,H-v-across,along,across):
                edge=="left"?new Rect(v,u,across,along):edge=="right"?new Rect(W-v-across,u,across,along):new Rect(u,v,along,across);
            var image=new DrawingGroup();
            using(var g=image.Open()){
                g.DrawRectangle(hc?SystemColors.WindowBrush:Brush("#121212"),null,new Rect(0,0,W,H));
                if(!hc){
                    // A suggestion of wallpaper shows how much of the desktop a translucent bar reveals.
                    var wallpaper=new Pen(Brush("#3A3A3A"),2.2);
                    g.PushClip(new RectangleGeometry(new Rect(0,0,W,H)));
                    for(double x=-H;x<W;x+=9)g.DrawLine(wallpaper,new Point(x,H),new Point(x+H,0));
                    g.Pop();
                }
                foreach(var span in spans){
                    var r=place(span[0],offset,span[1],depth);
                    if(look.Edge=="floating")g.DrawRoundedRectangle(fill,line,r,depth/2,depth/2);
                    else{
                        g.PushTransform(new TranslateTransform(r.X,r.Y));
                        g.DrawGeometry(fill,line,EdgeShape.Contour(edge,look.Edge,r.Width,r.Height,4,.55,!shared));
                        g.Pop();
                    }
                    var mark=place(span[0]+span[1]*.3,offset+depth/2-.7,span[1]*.4,1.4);
                    g.DrawRectangle(ink,null,mark);
                }
            }
            image.ClipGeometry=new RectangleGeometry(new Rect(0,0,W,H)); // Exact bounds: nothing shifts or crops the thumbnail.
            image.Freeze();
            double grow=Math.Min(1.6,Math.Max(1,TextScale.Factor));
            return new Image{Source=new DrawingImage(image),Stretch=Stretch.Uniform,Width=W*grow,Height=H*grow,Margin=new Thickness(0,0,0,3)};
        }
    }
}
