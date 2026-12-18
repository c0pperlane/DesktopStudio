using System;
using System.IO;
using System.Linq;
using System.Windows;
using System.Windows.Controls;
using Json=System.Collections.Generic.Dictionary<string,object>;

namespace DesktopStudio
{
    internal sealed partial class Editor
    {
        internal void TestIsland()
        {
            string saved=Format.JsonText(layout),oldMode=mode;
            var oldHistory=history.ToArray();
            double oldCenter=islandCenterOffset,oldTop=islandTopOffset;
            try{
                layout.Remove("dynamicIsland");layout.Remove("topBarEdgeGap");layout.Remove("topBarThickness");mode="theme";Refresh();
                if(IslandPreferences.Enabled(layout) || layout.ContainsKey("dynamicIsland") ||
                   !IslandPreferences.Flag(layout,"volume") || !IslandPreferences.Flag(layout,"brightness") ||
                   IslandPreferences.Flag(layout,"notifications"))
                    throw new Exception("Island settings changed the defaults of an older profile.");
                Func<string,CheckBox> toggle=label=>MergedElements(Side).OfType<CheckBox>().Single(c=>Equals(c.Content,label));
                Action<string,bool> set=(label,value)=>{
                    var c=toggle(label);c.IsChecked=value;c.RaiseEvent(new RoutedEventArgs(CheckBox.ClickEvent));
                };
                set("Enable dynamic island",true);set("Volume and mute",false);set("Windows notifications",true);
                var parsed=Format.Parse(File.ReadAllText(path));
                if(!IslandPreferences.Enabled(parsed) || IslandPreferences.Flag(parsed,"volume") ||
                   !IslandPreferences.Flag(parsed,"brightness") || !IslandPreferences.Flag(parsed,"notifications"))
                    throw new Exception("Island settings did not persist independently.");
                var consent=MergedElements(Side).OfType<Button>().SingleOrDefault(b=>Equals(b.Content,"Notification access…"));
                if(consent==null)throw new Exception("The island notification source needs a permission entry point.");
                string beforePreview=File.ReadAllText(path);
                MergedControl<ComboBox>("Island preview").SelectedIndex=3;
                if(!MergedElements(Side).OfType<IslandFace>().Any(f=>f.FaceHeight==IslandFace.NoticeHeight) ||
                   File.ReadAllText(path)!=beforePreview)throw new Exception("Previewing a notification must leave the profile intact.");
                set("Enable dynamic island",false);
                if(!IslandPreferences.Flag(layout,"notifications"))throw new Exception("Disabling the island erased a source preference.");
                Undo();
                if(!IslandPreferences.Enabled(layout))throw new Exception("Undo must restore the island.");
                foreach(var invalid in new object[]{false,new Json{{"volume",1}},new Json{{"notifications","true"}}}){
                    parsed["dynamicIsland"]=invalid;
                    bool rejected=false;try{Format.Parse(Format.JsonText(parsed));}catch(FormatException){rejected=true;}
                    if(!rejected)throw new Exception("Invalid island settings were accepted.");
                }
                var left=Format.Widget("launcher","top","left",80,36);
                var center=Format.Widget("date","top","center",160,36);
                var other=Format.Widget("clock","top","center",120,36);other["monitor"]=1;
                var widgets=Format.Widgets(layout);widgets.Clear();widgets.Add(left);widgets.Add(center);widgets.Add(other);Refresh();
                var displays=Get<ComboBox>("Displays");displays.SelectedIndex=0;
                islandCenterOffset=0;islandTopOffset=0;
                foreach(double zoom in new[]{.5,1d,1.5}){
                    foreach(string style in Format.EdgeStyles){
                        var slots=BarPlacements(new[]{left,center},"top",1000*zoom,540*zoom,zoom,style).ToDictionary(s=>s.Key,s=>s.Value);
                        if(slots[center].Top!=12*zoom || slots[left].Top!=(style=="floating"?6:0)*zoom)
                            throw new Exception("Only top-bar widgets that cross the island should move.");
                    }
                }
                islandCenterOffset=-25;islandTopOffset=-40;
                var edge=IdleIslandBounds(1000,1);
                if(edge.Left!=423 || edge.Top!=-40 || ClearIsland(new Rect(420,0,80,32),edge,1,540).Top!=0)
                    throw new Exception("An inset working area must preserve the island’s physical screen position.");
                Paint();
                if(!Get<Canvas>("PreviewCanvas").Children.OfType<IslandFace>().Any())
                    throw new Exception("The primary monitor preview omitted the island.");
                displays.SelectedIndex=1;
                if(Get<Canvas>("PreviewCanvas").Children.OfType<IslandFace>().Any() ||
                   BarPlacements(new[]{other},"top",1000,540,1,"melt").Single().Value.Top!=0)
                    throw new Exception("The island moved a secondary monitor’s top bar.");
                displays.SelectedIndex=0;
            }finally{
                islandCenterOffset=oldCenter;islandTopOffset=oldTop;
                layout=Format.Parse(saved);history.Clear();history.AddRange(oldHistory);
                islandSample=1;mode=oldMode;Save();Refresh();
            }
        }
    }
}
