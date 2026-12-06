using System;
using System.Collections;
using System.Collections.Generic;
using System.Linq;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Input;
using Json=System.Collections.Generic.Dictionary<string,object>;

namespace DesktopStudio
{
    // A Combined widget ("combo") shows two to four short readouts as one bar item with a single
    // icon, for example "45% · −26.6 W" for Battery and Battery drain.
    internal sealed partial class Format
    {
        internal static readonly string[] CombinableTypes={"battery","batteryRate","cpu","memory","network","disk","volume","brightness",
            "clock","date","uptime","wifi","bluetooth","microphone","gpu"};
        internal static readonly string[] IconPlacements={"left","right","middle","none"};
        internal static readonly string[] IconPlacementNames={"Left","Right","Between the values","No icon"};
        internal const string DefaultSeparator=" · ";

        internal static List<string> Parts(Json w)
        {
            if(S(w,"type")!="combo")return new List<string>{S(w,"type")};
            object raw;
            var list=w.TryGetValue("parts",out raw)?raw as IEnumerable:null;
            return list==null || raw is string?new List<string>():list.OfType<string>().ToList();
        }
        internal static bool Combinable(Json w)
        {
            if(!IsBar(S(w,"surface")))return false;
            if(S(w,"type")=="combo")return Parts(w).Count<4;
            return CombinableTypes.Contains(S(w,"type"));
        }
        // Merges the widgets into the first one, which keeps its place, id and style.
        internal static Json Combine(Json layout,IList<Json> items)
        {
            var target=items[0];
            var parts=new List<string>();
            foreach(var w in items)foreach(var p in Parts(w))if(!parts.Contains(p))parts.Add(p);
            if(parts.Count<2 || parts.Count>4)throw new FormatException("A combined widget holds two to four readouts.");
            // Content options of the absorbed widgets (date format, network reading, …) carry over.
            foreach(var w in items.Skip(1))
                foreach(var setting in WidgetContentOptions)
                    if(w.ContainsKey(setting.Key) && !target.ContainsKey(setting.Key))target[setting.Key]=w[setting.Key];
            if(S(target,"type")!="combo"){target["iconPart"]=0;target["iconPlacement"]="left";}
            target["type"]="combo";
            target["parts"]=parts.ToArray();
            target["barWidthMode"]="content";
            var list=Widgets(layout);
            foreach(var w in items.Skip(1))list.Remove(w);
            return target;
        }
        // Turns a Combined widget back into one widget per part, in the same place and order.
        internal static List<Json> Split(Json layout,Json combo)
        {
            var parts=Parts(combo);
            var result=new List<Json>();
            if(parts.Count==0)return result;
            var list=Widgets(layout);
            int at=list.IndexOf(combo);
            foreach(var key in new[]{"parts","iconPart","iconPlacement","separator"})combo.Remove(key);
            combo["type"]=parts[0];
            result.Add(combo);
            for(int i=1;i<parts.Count;i++){
                var w=Widget(parts[i],S(combo,"surface"),S(combo,"group","left"),96,N(combo,"height",36));
                foreach(var key in new[]{"monitor","monitorDevice","barHeightMode","theme","finish"})
                    if(combo.ContainsKey(key))w[key]=combo[key];
                w["barWidthMode"]="content";
                list.Insert(at+i,w);
                result.Add(w);
            }
            return result;
        }
        internal static void ValidateCombined(Json w)
        {
            if(S(w,"type")!="combo")return;
            object raw;
            if(!w.TryGetValue("parts",out raw) || !(raw is IEnumerable) || raw is string)throw new FormatException("A combined widget needs its parts.");
            var items=((IEnumerable)raw).Cast<object>().ToList();
            if(items.Count<2 || items.Count>4 || items.Any(p=>!(p is string) || !CombinableTypes.Contains((string)p)) || items.Distinct().Count()!=items.Count)
                throw new FormatException("A combined widget holds two to four different simple readouts.");
            if(w.ContainsKey("iconPlacement") && !IconPlacements.Contains(S(w,"iconPlacement")))throw new FormatException("Invalid icon position.");
            if(w.ContainsKey("iconPart") && (!(w["iconPart"] is int) || (int)w["iconPart"]<0 || (int)w["iconPart"]>=items.Count))
                throw new FormatException("Invalid icon part.");
            if(w.ContainsKey("separator") && (!(w["separator"] is string) || S(w,"separator").Length>8))
                throw new FormatException("The separator is at most 8 characters.");
        }
        // The preview's caption: each part's sample joined by the separator.
        internal static string CombinedCaption(Json w,DateTime time)
        {
            string separator=w.ContainsKey("separator")?S(w,"separator"):DefaultSeparator;
            return String.Join(separator,Parts(w).Select(p=>{var part=new Json(w);part["type"]=p;return BarPreviewSizing.Caption(part,time);}));
        }
        internal static string IconPart(Json w)
        {
            var parts=Parts(w);
            if(parts.Count==0)return S(w,"type");
            return parts[Math.Max(0,Math.Min(parts.Count-1,N(w,"iconPart",0)))];
        }
    }

    internal sealed partial class Editor
    {
        void CombinedSettings(Json w)
        {
            Section("Combined widget");
            var parts=Format.Parts(w);
            Explain("Shows "+String.Join(", ",parts.Select(Format.Label))+" as one item. Ctrl-drop another bar widget onto it in the preview to add it.");
            var labels=parts.Select(Format.Label).ToArray();
            Select("Icon from",labels,Math.Max(0,Math.Min(parts.Count-1,Format.N(w,"iconPart",0))),
                i=>Change(()=>w["iconPart"]=i,"Changed the combined widget's icon."));
            Select("Icon position",Format.IconPlacementNames,Math.Max(0,Array.IndexOf(Format.IconPlacements,Format.S(w,"iconPlacement","left"))),
                i=>Change(()=>w["iconPlacement"]=Format.IconPlacements[i],"Moved the combined widget's icon."));
            Field("Separator",w.ContainsKey("separator")?Format.S(w,"separator"):Format.DefaultSeparator,v=>{
                if(v.Length>8){Refresh();Note("Use at most 8 characters.");return;}
                Change(()=>{if(v==Format.DefaultSeparator)w.Remove("separator");else w["separator"]=v;},"Changed the separator.");
            });
            Button("Split into separate widgets",()=>Change(()=>Format.Split(layout,w),"Split the combined widget."));
        }
        // The bar widget under the pointer that the dragged one could combine with, if any.
        Json ComboTargetAt(Json dragged,Point point)
        {
            if(dragged==null || !Format.Combinable(dragged))return null;
            foreach(var pair in artwork){
                if(pair.Key==Format.S(dragged,"id"))continue;
                var art=pair.Value;
                if(art.Visibility!=Visibility.Visible)continue;
                double left=Canvas.GetLeft(art),top=Canvas.GetTop(art),width=art.ActualWidth>0?art.ActualWidth:art.Width,height=art.ActualHeight>0?art.ActualHeight:art.Height;
                if(Double.IsNaN(left) || Double.IsNaN(top) || !(width>0) || !(height>0))continue;
                if(!new Rect(left,top,width,height).Contains(point))continue;
                var target=Format.Each(layout).FirstOrDefault(w=>Format.S(w,"id")==pair.Key);
                if(target==null || !Format.Combinable(target) || Format.S(target,"surface")!=Format.S(dragged,"surface"))return null;
                return target;
            }
            return null;
        }
        // While a bar widget is dragged over another it can join, the status line says how.
        bool comboHint;
        void ShowComboHint(Json dragged,Point point,ModifierKeys modifiers)
        {
            var target=ComboTargetAt(dragged,point);
            if(target==null){if(comboHint){comboHint=false;Note("");}return;}
            comboHint=true;
            string names=Format.Label(Format.S(dragged,"type"))+" and "+Format.Label(Format.S(target,"type"));
            if(Format.Parts(target).Union(Format.Parts(dragged)).Count()>4)Note("A combined widget holds up to four readouts.");
            else Note((modifiers&ModifierKeys.Control)!=0?"Release to combine "+names+" into one widget.":
                "Hold Ctrl and release to combine "+names+" into one widget.");
        }
        // Ctrl while dropping a bar widget onto another one combines them.
        bool CombineOnDrop(Json dragged,Json target)
        {
            comboHint=false;
            if(target==null || !Format.Combinable(dragged))return false;
            var parts=Format.Parts(target).Union(Format.Parts(dragged)).ToList();
            if(parts.Count>4){Note("A combined widget holds up to four readouts.");return true;}
            string id=Format.S(target,"id");
            Change(()=>Format.Combine(layout,new[]{target,dragged}),"Combined "+Format.Label(Format.S(dragged,"type"))+" into one widget.");
            selected=id;Refresh();
            return true;
        }
        void CombineSelectedButton(Json[] selection)
        {
            if(selection.Length<2 || selection.Length>4 || !selection.All(Format.Combinable))return;
            if(selection.Select(w=>Format.S(w,"surface")).Distinct().Count()!=1)return;
            if(selection.SelectMany(Format.Parts).Distinct().Count()>4)return;
            Button("Combine into one widget",()=>{
                string id=Format.S(selection[0],"id");
                Change(()=>Format.Combine(layout,selection),"Combined "+selection.Length+" widgets into one.");
                selected=id;Refresh();
            });
        }

        internal void TestCombinedWidgets()
        {
            string saved=Format.JsonText(layout);var oldHistory=history.ToArray();string oldSelected=selected,oldMode=mode;
            try{
                var battery=Format.Widget("battery","top","right",90,36);
                var rate=Format.Widget("batteryRate","top","right",90,36);
                var clock=Format.Widget("clock","desktop","left",200,90);
                Format.Widgets(layout).Add(battery);Format.Widgets(layout).Add(rate);Format.Widgets(layout).Add(clock);
                if(!Format.Combinable(battery) || Format.Combinable(clock))throw new Exception("Only bar readouts can be combined.");
                string id=Format.S(battery,"id");
                // Dragging one bar readout over another names the combination in the status line.
                mode="layout";selected="";Refresh();
                WidgetArt rateArt;
                if(!artwork.TryGetValue(Format.S(rate,"id"),out rateArt))throw new Exception("The dragged-over readout was not painted.");
                {
                    var centre=new Point(Canvas.GetLeft(rateArt)+rateArt.ActualWidth/2,Canvas.GetTop(rateArt)+rateArt.ActualHeight/2);
                    if(ComboTargetAt(battery,centre)!=rate || ComboTargetAt(clock,centre)!=null)throw new Exception("The combine target under the pointer was not found.");
                    ShowComboHint(battery,centre,ModifierKeys.None);
                    if(!status.StartsWith("Hold Ctrl and release to combine",StringComparison.Ordinal))throw new Exception("Dragging over a readout must explain how to combine: "+status);
                    ShowComboHint(battery,centre,ModifierKeys.Control);
                    if(!status.StartsWith("Release to combine",StringComparison.Ordinal))throw new Exception("Holding Ctrl must confirm the combination.");
                    ShowComboHint(battery,new Point(-50,-50),ModifierKeys.None);
                    if(comboHint)throw new Exception("Leaving the target must clear the hint.");
                }
                Format.Combine(layout,new[]{battery,rate});
                var combo=Format.Each(layout).Single(w=>Format.S(w,"id")==id);
                if(Format.S(combo,"type")!="combo" || !Format.Parts(combo).SequenceEqual(new[]{"battery","batteryRate"}) ||
                   Format.Each(layout).Contains(rate))throw new Exception("Combining must merge the second widget into the first.");
                Format.Parse(Format.JsonText(layout));
                if(Format.CombinedCaption(combo,new DateTime(2026,1,1,12,0,0))!="84% · −9.8 W")
                    throw new Exception("A combined caption must join with a middle dot: "+Format.CombinedCaption(combo,DateTime.Now));
                combo["iconPlacement"]="sideways";bool refused=false;
                try{Format.Parse(Format.JsonText(layout));}catch(FormatException){refused=true;}
                if(!refused)throw new Exception("An invalid icon position was accepted.");
                combo["iconPlacement"]="middle";
                mode="layout";selected=id;Refresh();
                MergedControl<ComboBox>("Icon position").SelectedIndex=1;
                if(Format.S(Format.Each(Format.Parse(System.IO.File.ReadAllText(path))).Single(w=>Format.S(w,"id")==id),"iconPlacement")!="right")
                    throw new Exception("The icon position did not reach disk.");
                var split=Format.Split(layout,Format.Each(layout).Single(w=>Format.S(w,"id")==id));
                if(split.Count!=2 || Format.S(split[0],"type")!="battery" || Format.S(split[1],"type")!="batteryRate" || split[0].ContainsKey("parts"))
                    throw new Exception("Splitting must restore one widget per part.");
            }finally{layout=Format.Parse(saved);history.Clear();history.AddRange(oldHistory);selected=oldSelected;mode=oldMode;Save();Refresh();}
        }
    }
}
