using System;
using System.Collections.Generic;
using System.Windows;
using System.Windows.Media;
using System.Windows.Media.Imaging;
using Json=System.Collections.Generic.Dictionary<string,object>;

namespace DesktopStudio
{
    internal sealed partial class Format
    {
        // Dynamic bar dimensions can switch between icon and text-only layouts as space changes.
        // A capability describes artwork the widget can display with its current settings.
        sealed class WidgetPresentation
        {
            internal readonly string Type,Face,Finish;
            internal readonly bool Bar,Row,Card,Icon,SecondaryIcon,Text,CardText;
            internal readonly int Height;

            internal WidgetPresentation(Json layout,Json widget,Json theme)
            {
                Type=S(widget,"type");
                Face=S(widget,"style",S(widget,"clockFace","digital"));
                Finish=S(theme,"finish","soft");
                Bar=IsBar(S(widget,"surface"));
                bool fit=Bar && S(widget,"barHeightMode")=="content";
                bool percent=DynamicHeight(widget);
                bool flexibleWidth=FlexibleWidth(widget);
                int width=N(widget,"width",160);
                Height=N(widget,"height",32);
                bool fittedLabel=fit && Type!="spacer" && Type!="visualizer" && Type!="tasks";
                Row=fittedLabel || percent || Height<=46 || fit;
                Card=!fit && (percent || Height>46);
                bool rowIcon=Row && (flexibleWidth || width>=(fittedLabel?52:Type=="clock"?80:60));
                bool smallButton=(Type=="notifications" || Type=="brightness" && !B(widget,"brightnessShowPercent",true)) && Row && !flexibleWidth && width<74;
                rowIcon|=smallButton;
                // "Show icon" off: the bar readout's row has no icon to colour.
                if(Bar && !ReadoutIcon(widget))rowIcon=false;
                bool cardIcon=Card && (flexibleWidth || width>=126);
                if(Type=="clock")cardIcon=Card && Face!="analog" && Face!="minimal" && (percent || Height>=100);
                if(Type=="cores")cardIcon=false;
                if(Type=="visualizer")rowIcon=false;
                bool app=AppContent(widget);
                bool symbol=S(widget,"appIconMode","app")=="symbol" || (Type=="launcher" && !TaskPreviewIcons.LocalExecutable(S(widget,"path")));
                Icon=app ? DrawAppIcon(widget) && symbol && (flexibleWidth || width>=45) :
                    Type!="tasks" && Type!="spacer" && (rowIcon || cardIcon);
                bool compactSecondary=Type=="memory" || Type=="volume" || Type=="network";
                bool cardSecondary=Type=="memory" || Type=="network" || Type=="battery" || Type=="batteryRate" || Type=="system";
                SecondaryIcon=Row && !fittedLabel ? compactSecondary : Card && cardSecondary;
                bool smallAnalog=Type=="clock" && Face=="analog" && !flexibleWidth && !percent &&
                    (width<200 || width<Height*1.28);
                CardText=Card && !smallAnalog;
                Text=Type!="spacer" && (Type=="visualizer"?Card:(Row && !smallButton) || CardText);
                string surface=S(widget,"surface");
                if(!Bar || OneBar(layout,surface) || EdgeStyle(layout,surface)!="melt")return;
                string edge=Edge(layout,surface);
                double depth=fit?AppMinHeight(widget):Height;
                double shoulder=EdgeShape.Shoulder(edge,"melt",width,depth,N(theme,"radius",22),true);
                double bodyWidth=width-(Vertical(edge)?0:2*shoulder),bodyHeight=depth-(Vertical(edge)?2*shoulder:0);
                if(!BarPreviewSizing.MeltRow.Applies(Type,bodyWidth,bodyHeight,fit))return;
                var melt=new BarPreviewSizing.MeltRow(widget,bodyWidth,bodyHeight,fit);
                if(flexibleWidth || percent){
                    // Dynamic dimensions can cross the row or icon-only breakpoint.
                    Icon|=!app || (DrawAppIcon(widget) && symbol);
                    Text=true;Row=true;
                }else{
                    Row=true;Card=CardText=false;
                    Icon=melt.Icon>0 && (!app || symbol);
                    Text=!melt.IconOnly;
                }
                SecondaryIcon=compactSecondary;
            }
        }

        internal static bool SupportsTheme(Json layout,Json widget,string key)
        {
            Json theme=EffectiveTheme(layout,widget);
            if(SupportsPresentation(layout,widget,theme,key))return true;
            var expanded=ExpandedPresentation(widget);
            return expanded!=null && SupportsPresentation(layout,expanded,theme,key);
        }

        static bool SupportsPresentation(Json layout,Json widget,Json theme,string key)
        {
            var p=new WidgetPresentation(layout,widget,theme);
            string type=p.Type;
            bool glyphAccent=p.Icon && !theme.ContainsKey("iconColor");
            switch(key){
                case "backgroundOpacity":case "backdropBlur":return !OneBar(layout,S(widget,"surface"));
                case "finish":case "radius":return true;
                case "border":return p.Finish!="tonal";
                case "font":return p.Text;
                case "iconColor":return p.Icon;
                case "background":return p.Bar || p.Finish=="outline" || p.Finish=="glass" || (type=="clock" && p.Card);
                case "panel":return type=="tasks" || !p.Bar && (p.Finish!="outline" ||
                    p.Card && (type=="clock" || type=="system" || type=="cores" || type=="nowPlaying" ||
                    type=="cpu" || type=="volume" || type=="network" || type=="memory" || type=="battery" || type=="batteryRate"));
                case "text":return type!="spacer" && type!="visualizer" || p.Finish=="glass";
                case "muted":return type=="tasks" || p.Card && type!="spacer";
                case "accent":
                    return p.Finish=="outline" || p.Finish=="tonal" || type=="tasks" || type=="visualizer" ||
                        glyphAccent && !p.SecondaryIcon || p.Card && (type=="clock" || type=="cores" || type=="system" ||
                        type=="cpu" || type=="gpu" || type=="volume" || type=="nowPlaying");
                case "accent2":return UsesSecondary(p,glyphAccent) || HasAuthoredSecondary(widget);
                default:return false;
            }
        }
        static bool UsesSecondary(WidgetPresentation p,bool inheritsIconAccent)
        {
            string type=p.Type;
            return p.Finish=="glass" || type=="tasks" || type=="visualizer" || inheritsIconAccent && p.SecondaryIcon ||
                p.Card && (type=="cores" || type=="system" || type=="memory" || type=="network" || type=="battery" || type=="batteryRate");
        }
        static bool HasAuthoredSecondary(Json widget)
        {
            object record;
            if(!widget.TryGetValue("theme",out record))return false;
            var local=record as Json;
            if(local==null || !local.ContainsKey("accent2"))return false;
            foreach(string key in ColorKeys)if(!local.ContainsKey(key))return true;
            // Older profiles store named palettes as a full set of fields. Recover the
            // nearest palette from the other colors, so changing just its radius or font
            // does not start advertising an unused secondary accent on every widget.
            int best=0;bool original=false;
            foreach(var palette in palettes.Values){
                int matches=0;
                foreach(string key in ColorKeys)
                    if(key!="accent2" && String.Equals(S(local,key),S(palette,key),StringComparison.OrdinalIgnoreCase))matches++;
                if(matches==0 || matches<best)continue;
                bool same=String.Equals(S(local,"accent2"),S(palette,"accent2"),StringComparison.OrdinalIgnoreCase);
                original=matches>best?same:original || same;
                best=matches;
            }
            return !original;
        }
        internal static bool DormantSecondary(Json layout,Json widget)
        {
            if(!HasAuthoredSecondary(widget))return false;
            var theme=EffectiveTheme(layout,widget);
            var presentation=new WidgetPresentation(layout,widget,theme);
            bool inherits=!theme.ContainsKey("iconColor");
            if(UsesSecondary(presentation,presentation.Icon && inherits))return false;
            var expanded=ExpandedPresentation(widget);
            if(expanded==null)return true;
            var hover=new WidgetPresentation(layout,expanded,theme);
            return !UsesSecondary(hover,hover.Icon && inherits);
        }

        internal static object ThemeValue(Json layout,Json widget,string key)
        {
            Json theme=EffectiveTheme(layout,widget);
            object value;
            if(theme.TryGetValue(key,out value))return value;
            return key=="iconColor"?theme[new WidgetPresentation(layout,widget,theme).SecondaryIcon?"accent2":"accent"]:null;
        }

        internal static void SetThemeValue(Json widget,string key,object value)
        {
            object record;
            if(!widget.TryGetValue("theme",out record))widget["theme"]=record=new Json();
            ((Json)record)[key]=value;
        }

        internal static void ResetThemeValue(Json widget,string key)
        {
            object record;
            if(!widget.TryGetValue("theme",out record))return;
            var theme=(Json)record;
            theme.Remove(key);
            if(theme.Count==0)widget.Remove("theme");
        }

        internal static void WidgetCapabilityTest()
        {
            var layout=Preset(Presets[0]);
            layout["theme"]=Skin("Midnight");
            layout.Remove("topBarRadius");layout.Remove("dockRadius");
            var launch=Widget("launcher","top","left",120,36);
            var spacer=Widget("spacer","top","left",60,36);
            var grid=Widget("cores","desktop","left",320,180);
            var expanding=Widget("nowPlaying","top","left",160,36);
            expanding["barHeightMode"]="content";expanding["hoverExpansion"]="both";
            var cover=Array.Find(WidgetContentOptions,option=>option.Key=="mediaArtwork");
            if(!SupportsTheme(layout,expanding,"muted") || !cover.Applies(expanding))
                throw new InvalidOperationException("Expanded artwork and subtitle styling must be available in the inspector.");
            var resizable=Widget("cores","desktop","left",42,32);
            resizable["widthMode"]=resizable["heightMode"]="content";
            if(!Array.Find(WidgetContentOptions,option=>option.Key=="logicalThreads").Applies(resizable) ||
               !SupportsTheme(layout,resizable,"muted"))
                throw new InvalidOperationException("The inspector used obsolete fixed dimensions for a fit-content CPU card.");
            var memory=Widget("memory","dock","left",120,36);
            if(!SupportsTheme(layout,launch,"iconColor") || SupportsTheme(layout,spacer,"iconColor") ||
               SupportsTheme(layout,spacer,"font") || SupportsTheme(layout,grid,"iconColor") ||
               !SupportsTheme(layout,grid,"font") || !SupportsTheme(layout,grid,"accent2"))
                throw new InvalidOperationException("Widget selection includes unsupported appearance roles.");
            if(!Equals(ThemeValue(layout,memory,"iconColor"),ThemeValue(layout,memory,"accent2")))
                throw new InvalidOperationException("Memory icon must inherit its secondary accent.");
            SetThemeValue(memory,"iconColor","#112233");
            SetThemeValue(memory,"radius",26);
            ResetThemeValue(memory,"iconColor");
            if(!Equals(ThemeValue(layout,memory,"iconColor"),ThemeValue(layout,memory,"accent2")) ||
                !Equals(ThemeValue(layout,memory,"radius"),26))throw new InvalidOperationException("Per-property inheritance failed.");
            ResetThemeValue(memory,"radius");
            if(memory.ContainsKey("theme"))throw new InvalidOperationException("Empty theme overrides must be removed.");
            launch["theme"]=Skin("Midnight");
            if(SupportsTheme(layout,launch,"accent2"))throw new InvalidOperationException("Unchanged preset exposes a dormant color.");
            SetThemeValue(launch,"accent2","#775544");
            if(!SupportsTheme(layout,launch,"accent2") || !DormantSecondary(layout,launch))
                throw new InvalidOperationException("Existing custom secondary color was excluded from a selection.");
            launch.Remove("theme");
            SetThemeValue(launch,"accent2","#775544");
            if(!DormantSecondary(layout,launch))throw new InvalidOperationException("Sparse secondary color override was lost.");
            launch.Remove("theme");
            if(!SystemParameters.HighContrast){
                byte[] before=IconPreview(layout,launch);
                SetThemeValue(launch,"iconColor","#FF2828");
                byte[] after=IconPreview(layout,launch);int changed=0;
                for(int y=0;y<36;y++)for(int x=0;x<120;x++){
                    int i=(y*120+x)*4;
                    if(before[i]==after[i] && before[i+1]==after[i+1] && before[i+2]==after[i+2])continue;
                    if(x<9 || x>32 || y<8 || y>31)throw new InvalidOperationException("Icon color changed other preview artwork.");
                    changed++;
                }
                if(changed<8)throw new InvalidOperationException("Launcher preview did not draw the authored icon color.");
                var card=Widget("spacer","desktop","left",120,36);
                SetThemeValue(card,"panel","#00CC00");
                SetThemeValue(card,"background","#E40000");
                SetThemeValue(card,"accent","#0000FF");
                card["finish"]="outline";
                int center=(18*120+60)*4;
                byte[] outlined=IconPreview(layout,card);
                if(outlined[center+2]!=0xE4 || outlined[center+1]!=0 || outlined[center]!=0)
                    throw new InvalidOperationException("Outline preview must use the bar/background role for its fill.");
                card["finish"]="tonal";
                var toned=IconPreview(layout,card);
                if(toned[center+1]<159 || toned[center+1]>175 || toned[center]<35 || toned[center]>45)
                    throw new InvalidOperationException("Tonal preview must tint its card fill with the primary accent.");
                SetThemeValue(card,"backgroundOpacity",40);
                var translucent=IconPreview(layout,card);
                if(Math.Abs(translucent[center+3]-102)>2)throw new InvalidOperationException("Surface opacity must apply only once to the card tint.");
                SetThemeValue(launch,"backgroundOpacity",0);
                var clear=IconPreview(layout,launch);
                int foreground=0,empty=0;
                for(int i=3;i<clear.Length;i+=4){
                    if(clear[i]==0)empty++;
                    if(clear[i]==255 && Math.Abs(clear[i-1]-after[i-1])<2 && Math.Abs(clear[i-2]-after[i-2])<2 && Math.Abs(clear[i-3]-after[i-3])<2)foreground++;
                }
                if(empty<120*36/2 || foreground<10)
                    throw new InvalidOperationException("A clear launcher must keep its label and icon visible.");
                TestBackdropPixels(layout,card);
            }
        }
        static void TestBackdropPixels(Json layout,Json widget)
        {
            var size=new Size(120,36);
            var artwork=new DrawingGroup();
            using(var g=artwork.Open()){
                g.DrawRectangle(Brushes.Black,null,new Rect(size));
                g.DrawRectangle(Brushes.White,null,new Rect(60,0,60,36));
            }
            var scene=new PreviewBackdrop(new DrawingBrush(artwork),size);
            SetThemeValue(widget,"backgroundOpacity",0);
            SetThemeValue(widget,"backdropBlur",true);
            var art=new WidgetArt(widget,EffectiveTheme(layout,widget),false,120,36,DateTime.Now);
            art.SetBackdrop(scene,new Rect(size),true,false);
            var sharp=ArtPixels(art,size);
            art.SetBackdrop(scene,new Rect(size),true,true);
            var blur=ArtPixels(art,size);
            int dark=(18*120+57)*4,light=(18*120+62)*4;
            if(sharp[dark]>2 || sharp[light]<253 || blur[dark]<12 || blur[light]>243 || blur[light]<=blur[dark])
                throw new InvalidOperationException("Preview backdrop must sample and blur the wallpaper at the widget coordinates.");
            if(blur[3]!=0 || blur[dark+3]!=255 || blur[light+3]!=255)
                throw new InvalidOperationException("The sampled preview must fit the exact surface contour.");
        }
        static byte[] IconPreview(Json layout,Json widget)
        {
            var size=new Size(120,36);
            var art=new WidgetArt(widget,EffectiveTheme(layout,widget),IsBar(S(widget,"surface")),size.Width,size.Height,new DateTime(2024,1,1,12,0,0));
            return ArtPixels(art,size);
        }
        static byte[] ArtPixels(WidgetArt art,Size size)
        {
            art.Measure(size);art.Arrange(new Rect(size));art.UpdateLayout();
            var image=new RenderTargetBitmap(120,36,96,96,PixelFormats.Pbgra32);image.Render(art);
            var pixels=new byte[120*36*4];image.CopyPixels(pixels,120*4,0);return pixels;
        }
    }
}
