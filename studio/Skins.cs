using System;
using System.Collections;
using System.Collections.Generic;
using System.IO;
using System.Linq;
using System.Text.RegularExpressions;
using System.Web.Script.Serialization;
using Json = System.Collections.Generic.Dictionary<string, object>;

namespace DesktopStudio
{
    internal sealed partial class Format
    {
        internal static readonly string[] SkinNames = {
            "Midnight", "Aether", "Orbit", "Inkline", "Smoke", "Newsprint", "Walnut", "Loden", "Oxblood",
            "Cinder", "Blueprint", "Ochre", "Porcelain", "Mulberry", "Graphite", "Onyx", "Sandstone"
        };
        internal static readonly string[] Finishes = { "soft", "tonal", "outline", "glass" };
        internal static readonly string[] FinishNames = { "Soft matte", "Tonal", "Outline", "Smoked glass" };
        internal static readonly string[] ColorKeys = { "background", "panel", "text", "muted", "border", "accent", "accent2" };
        internal static readonly string[] ColorNames = { "Bars", "Cards", "Text", "Secondary text", "Border", "Accent", "Secondary accent" };

        static readonly Dictionary<string,Json> palettes=LoadPalettes();
        static Dictionary<string,Json> LoadPalettes()
        {
            using(var reader=new StreamReader(typeof(Format).Assembly.GetManifestResourceStream("palettes.json")))
                return new JavaScriptSerializer().Deserialize<Dictionary<string,Json>>(reader.ReadToEnd());
        }

        internal static Json Skin(string name)
        {
            Json definition;
            if(!palettes.TryGetValue(name,out definition))throw new ArgumentException("Unknown style","name");
            var theme=new Json(definition);
            theme.Remove("previousColors");
            theme["font"]="Segoe UI Variable Text";
            return theme;
        }
        static double Luminance(string hex)
        {
            Func<int,double> channel=i=>{
                double c=Convert.ToInt32(hex.Substring(i,2),16)/255.0;
                return c<=.03928?c/12.92:Math.Pow((c+.055)/1.055,2.4);
            };
            return .2126*channel(1)+.7152*channel(3)+.0722*channel(5);
        }
        internal static double Contrast(string a,string b)
        {
            double x=Luminance(a),y=Luminance(b);
            return (Math.Max(x,y)+.05)/(Math.Min(x,y)+.05);
        }
        // Every stock palette keeps body text at WCAG AAA and secondary text and accents at AA on both surfaces.
        internal static void CheckSkinContrast()
        {
            foreach(string name in SkinNames){
                var skin=Skin(name);
                foreach(string surface in new[]{"panel","background"}){
                    if(Contrast(S(skin,"text"),S(skin,surface))<7)throw new InvalidOperationException(name+" text contrast on "+surface);
                    foreach(string key in new[]{"muted","accent","accent2"})
                        if(Contrast(S(skin,key),S(skin,surface))<4.5)throw new InvalidOperationException(name+" "+key+" contrast on "+surface);
                }
            }
        }
        internal static void UpgradePresetColors(Json theme)
        {
            foreach(var palette in palettes.Values){
                object raw;
                if(!palette.TryGetValue("previousColors",out raw))continue;
                var previous=raw as IList;
                if(previous==null || previous.Count!=ColorKeys.Length)continue;
                bool matches=true;
                for(int i=0;i<ColorKeys.Length;i++)
                    if(!String.Equals(S(theme,ColorKeys[i]),(string)previous[i],StringComparison.OrdinalIgnoreCase)){
                        matches=false;break;
                    }
                if(!matches)continue;
                foreach(string key in ColorKeys)theme[key]=palette[key];
                return;
            }
        }
        internal static Json SkinWithMaterial(string name,Json previousTheme)
        {
            var result=Skin(name);
            object value;
            foreach(string key in new[]{"backgroundOpacity","backdropBlur"})
                if(previousTheme!=null && previousTheme.TryGetValue(key,out value))result[key]=value;
            return result;
        }
        internal static Json EffectiveTheme(Json profile, Json widget)
        {
            var result=Skin("Midnight");
            result["backgroundOpacity"]=100;
            result["backdropBlur"]=false;
            foreach(var item in Theme(profile)) result[item.Key]=item.Value;
            object raw;
            if(widget!=null && widget.TryGetValue("theme",out raw) && raw is Json)
                foreach(var item in (Json)raw) result[item.Key]=item.Value;
            if(widget!=null && widget.ContainsKey("finish")) result["finish"]=widget["finish"];
            // A bar's own corner radius applies to every item on it (as in the runtime).
            int own=widget==null?-1:BarRadius(profile,S(widget,"surface"));
            if(own>=0)result["radius"]=own;
            return result;
        }
        internal static string BarRadiusKey(string surface){return surface=="top"?"topBarRadius":"dockRadius";}
        // A bar's own corner radius, or -1 for Auto (the widget style's radius).
        internal static int BarRadius(Json profile,string surface)
        {
            if(surface!="top" && surface!="dock")return -1;
            object v;return profile.TryGetValue(BarRadiusKey(surface),out v) && v is int?(int)v:-1;
        }
        // The radius of a bar's shared background or the default for its items.
        internal static int SurfaceRadius(Json profile,string surface)
        {
            int own=BarRadius(profile,surface);
            return own>=0?own:N(EffectiveTheme(profile,null),"radius",22);
        }
        internal static int MatchSkin(Json theme)
        {
            if(theme.ContainsKey("iconColor"))return -1;
            for(int i=0;i<SkinNames.Length;i++){
                var expected=Skin(SkinNames[i]);
                if(expected.All(p=>theme.ContainsKey(p.Key) && String.Equals(Convert.ToString(p.Value),Convert.ToString(theme[p.Key]),StringComparison.OrdinalIgnoreCase)))return i;
            }
            return -1;
        }
        static void ValidateOpacity(Json record,string key)
        {
            object amount;
            if(record.TryGetValue(key,out amount)){
                if(!(amount is int || amount is long || amount is decimal || amount is double))
                    throw new FormatException("Background opacity must be a whole percentage from 0 to 100.");
                double n=Convert.ToDouble(amount);
                if(n<0 || n>100 || n!=Math.Floor(n))
                    throw new FormatException("Background opacity must be a whole percentage from 0 to 100.");
            }
        }
        internal static void ValidateStyle(Json theme)
        {
            ValidateOpacity(theme,"backgroundOpacity");
            object blur;
            if(theme.TryGetValue("backdropBlur",out blur) && !(blur is bool))
                throw new FormatException("Blur behind surface must be on or off.");
            foreach(var key in ColorKeys.Concat(new[]{"iconColor"})) if(theme.ContainsKey(key) && !Regex.IsMatch(S(theme,key),@"\A#[0-9a-fA-F]{6}\z"))
                throw new FormatException("Invalid color for "+key+".");
            if(theme.ContainsKey("finish") && !Finishes.Contains(S(theme,"finish"))) throw new FormatException("Unknown surface finish.");
            if(theme.ContainsKey("radius") && (N(theme,"radius",-1)<0 || N(theme,"radius",-1)>64)) throw new FormatException("Corner radius must be between 0 and 64.");
            if(theme.ContainsKey("font") && String.IsNullOrWhiteSpace(S(theme,"font"))) throw new FormatException("Choose a font family.");
        }
        internal static void MoveToSurface(Json widget,string target)
        {
            bool wasBar=IsBar(S(widget,"surface")); bool isBar=IsBar(target);
            if(wasBar!=isBar) {
                string previous=wasBar?"bar":"desktop", next=isBar?"bar":"desktop";
                widget[previous+"Width"]=N(widget,"width",160); widget[previous+"Height"]=N(widget,"height",40);
                bool clock=S(widget,"type")=="clock";
                widget["width"]=N(widget,next+"Width",isBar?(clock?108:176):(clock?352:256));
                widget["height"]=N(widget,next+"Height",isBar?36:(clock?152:112));
            }
            widget["surface"]=target;
        }
    }
}
