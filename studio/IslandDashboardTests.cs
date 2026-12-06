using System;
using System.IO;
using System.Linq;
using System.Windows;
using System.Windows.Automation;
using System.Windows.Controls;
using Json=System.Collections.Generic.Dictionary<string,object>;

namespace DesktopStudio
{
    internal sealed partial class Editor
    {
        // The island page's hover dashboard: options persist, the section list reorders and survives
        // a reload, Undo restores the order, invalid values are refused, and the preview follows.
        internal void TestIslandDashboard()
        {
            string saved=Format.JsonText(layout),oldMode=mode;
            var oldHistory=history.ToArray();
            try{
                layout.Remove("dynamicIsland");IslandPreferences.Set(layout,"enabled",true);Save();
                ShowAppearancePage("extras");
                Func<string,CheckBox> box=label=>MergedElements(Side).OfType<CheckBox>().Single(c=>Equals(c.Content,label));
                Action<CheckBox,bool> click=(c,value)=>{c.IsChecked=value;c.RaiseEvent(new RoutedEventArgs(CheckBox.ClickEvent));};
                Func<string,Button> button=name=>MergedElements(Side).OfType<Button>().Single(b=>AutomationProperties.GetName(b)==name);
                Action<string> press=name=>button(name).RaiseEvent(new RoutedEventArgs(System.Windows.Controls.Primitives.ButtonBase.ClickEvent));
                Func<Json> disk=()=>Format.Parse(File.ReadAllText(path));

                if(box("Expand on hover").IsChecked!=false || MergedElements(Side).Any(e=>AutomationProperties.GetName(e)=="Dashboard preview"))
                    throw new Exception("The hover dashboard must be off by default and show no options.");
                click(box("Expand on hover"),true);
                if(!IslandDashboardSettings.Read(disk()).Enabled)throw new Exception("Expand on hover did not persist.");
                if(!MergedElements(Side).Any(e=>AutomationProperties.GetName(e)=="Dashboard preview") ||
                   !MergedElements(Side).OfType<IslandDashboardView>().Any(v=>v.Order.SequenceEqual(new[]{"media","clock","toggles","system"})))
                    throw new Exception("The island page must preview the expanded dashboard with the default sections.");
                if(button("Move Media up").IsEnabled || button("Move Storage down").IsEnabled)throw new Exception("The ends of the section list cannot move further.");

                // Reorder: Storage up twice, System down once; hide Clock; show Storage.
                press("Move Storage up");press("Move Storage up");press("Move System down");
                click(box("Clock and calendar"),false);click(box("Storage"),true);
                var order=IslandDashboardSettings.Sections(disk()).Select(s=>s.Key).ToArray();
                if(!order.SequenceEqual(new[]{"media","clock","toggles","storage","notifications","system"}))
                    throw new Exception("Section order did not persist: "+String.Join(",",order));
                if(!IslandDashboardSettings.Read(disk()).Visible.SequenceEqual(new[]{"media","toggles","storage","system"}))
                    throw new Exception("Section visibility did not persist.");
                var rows=MergedElements(Side).OfType<CheckBox>().Select(c=>c.Content as string)
                    .Where(t=>IslandDashboardSettings.Labels.Contains(t)).ToArray();
                if(!rows.SequenceEqual(order.Select(IslandDashboardSettings.Label)))throw new Exception("The inspector lists sections in the stored order.");
                if(!MergedElements(Side).OfType<IslandDashboardView>().Single().Order.SequenceEqual(new[]{"media","toggles","storage","system"}))
                    throw new Exception("The preview follows the section order.");

                // Zone, delays and size.
                MergedControl<ComboBox>("Hover zone").SelectedIndex=1;
                MergedControl<ComboBox>("Panel size").SelectedIndex=2;
                TypeMerged("Zone radius (DIP)","96");
                var choice=IslandDashboardSettings.Read(disk());
                if(!choice.Radius || choice.Size!="large" || choice.Reach!=96)
                    throw new Exception("Hover zone, radius and size did not persist ("+choice.Radius+","+choice.Size+","+choice.Reach+").");

                // Undo walks back through the edits, order included.
                // Radius, size, zone, Storage shown, Clock hidden, then the System move.
                for(int i=0;i<6;i++)Undo();
                order=IslandDashboardSettings.Sections(layout).Select(s=>s.Key).ToArray();
                if(!order.SequenceEqual(new[]{"media","clock","toggles","storage","system","notifications"}))
                    throw new Exception("Undo did not restore the section order: "+String.Join(",",order));

                foreach(var bad in new object[]{new Json{{"size","huge"}},new Json{{"openDelay",-5}},new Json{{"sections",new object[]{new Json{{"id","weather"}}}}}}){
                    var parsed=disk();
                    ((Json)parsed["dynamicIsland"])["dashboard"]=bad;
                    bool rejected=false;try{Format.Parse(Format.JsonText(parsed));}catch(FormatException){rejected=true;}
                    if(!rejected)throw new Exception("Invalid dashboard settings were accepted.");
                }
            }finally{
                layout=Format.Parse(saved);history.Clear();history.AddRange(oldHistory);
                mode=oldMode;Save();Refresh();
            }
        }
    }
}
