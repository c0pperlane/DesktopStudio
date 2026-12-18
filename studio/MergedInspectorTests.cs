using System;
using System.Collections.Generic;
using System.Linq;
using System.Windows;
using System.Windows.Automation;
using System.Windows.Controls;
using System.Windows.Input;
using System.Windows.Threading;
using Json=System.Collections.Generic.Dictionary<string,object>;

namespace DesktopStudio
{
    internal sealed partial class Editor
    {
        static IEnumerable<FrameworkElement> MergedElements(DependencyObject parent)
        {
            foreach(object child in LogicalTreeHelper.GetChildren(parent)){
                var element=child as FrameworkElement;
                if(element==null)continue;
                yield return element;
                foreach(var nested in MergedElements(element))yield return nested;
            }
        }
        T MergedControl<T>(string name) where T:Control
        {
            return MergedElements(Side).OfType<T>().Single(c=>AutomationProperties.GetName(c)==name);
        }
        void TypeMerged(string field,string value)
        {
            var box=MergedControl<TextBox>(field);
            box.Text=value;
            box.RaiseEvent(new KeyboardFocusChangedEventArgs(Keyboard.PrimaryDevice,0,box,null){RoutedEvent=Keyboard.LostKeyboardFocusEvent});
            window.Dispatcher.Invoke(DispatcherPriority.Background,(Action)delegate{});
        }
        internal void TestMergedInspector()
        {
            string before=Format.JsonText(layout);
            var oldHistory=history.ToArray();
            try{
                layout=Format.Parse(before);
                foreach(string k in new[]{"dockBackdrop","topBarBackdrop","dockRadius","topBarRadius","dockMaterialOpacity","topBarMaterialOpacity","dockBlur","topBarBlur"})layout.Remove(k);
                layout["theme"]=Format.Skin("Midnight");
                var values=Format.Widgets(layout);
                values.Clear();
                var launch=Format.Widget("launcher","dock","left",92,38);
                var spacer=Format.Widget("spacer","dock","left",48,38);
                var running=Format.Widget("tasks","dock","left",180,36);
                var unrelated=Format.Widget("date","top","right",100,32);
                var first=new Json{{"radius",12},{"font","Tahoma"},{"accent","#92774B"}};
                launch["theme"]=first;
                foreach(var widget in new[]{launch,spacer,running,unrelated})values.Add(widget);
                var ids=new[]{launch,spacer,running}.Select(w=>Format.S(w,"id")).ToArray();
                SetSelectedIds(ids);
                Refresh();
                var source=Format.JsonText(layout);
                if(MergedControl<TextBox>("Corner radius").Text.Length!=0)
                    throw new Exception("A mixed radius did not show an empty edit field.");
                if(!MergedElements(Side).OfType<TextBlock>().Any(t=>t.Text=="Mixed"))
                    throw new Exception("Mixed values must be visible without focusing a field.");
                if(Format.JsonText(layout)!=source)throw new Exception("Selecting mixed values wrote a profile change.");
                int historyCount=history.Count;
                TypeMerged("Corner radius","43");
                if(history.Count!=historyCount+1 || new[]{launch,spacer,running}.Any(w=>Format.N((Json)w["theme"],"radius",-1)!=43) || unrelated.ContainsKey("theme"))
                    throw new Exception("Radius did not update exactly the selected widgets in one change.");
                if(Format.S((Json)launch["theme"],"accent")!="#92774B")throw new Exception("A radius edit discarded a separate override.");
                Undo();
                if(Format.JsonText(layout)!=source)throw new Exception("One Undo did not restore original mixed values and inheritance.");
                TypeMerged("Background opacity (%)","43");
                if(SelectedWidgets.Any(w=>!Equals(Format.ThemeValue(layout,w,"backgroundOpacity"),43)))
                    throw new Exception("Background opacity did not apply to all eligible selected surfaces.");
                Undo();
                var blur=MergedControl<CheckBox>("Blur behind surface");blur.IsChecked=true;
                blur.RaiseEvent(new RoutedEventArgs(CheckBox.ClickEvent));
                if(SelectedWidgets.Any(w=>!Equals(Format.ThemeValue(layout,w,"backdropBlur"),true)))
                    throw new Exception("Blur did not apply to all selected surfaces.");
                MergedControl<Button>("Reset Blur behind surface").RaiseEvent(new RoutedEventArgs(System.Windows.Controls.Button.ClickEvent));
                if(Format.JsonText(layout)!=source)throw new Exception("Resetting blur did not restore sparse inherited values.");
                string desktopFont=Format.S(Format.Theme(layout),"font");
                TypeMerged("Font family",desktopFont);
                if(SelectedWidgets.Where(w=>Format.SupportsTheme(layout,w,"font")).Any(w=>!w.ContainsKey("theme") || Format.S((Json)w["theme"],"font")!=desktopFont))
                    throw new Exception("Choosing an inherited value in a mixed field must explicitly unify all eligible widgets.");
                Undo();
                if(Format.JsonText(layout)!=source)throw new Exception("Undo did not restore the original font inheritance.");
                var revised=SelectedWidgets;
                TypeMerged("Icon color","#445566");
                var hasIcon=SelectedWidgets.Where(w=>Format.SupportsTheme(layout,w,"iconColor")).ToArray();
                if(hasIcon.Length!=1 || Format.S((Json)hasIcon[0]["theme"],"iconColor")!="#445566" ||
                   revised.Except(hasIcon).Any(w=>w.ContainsKey("theme") && ((Json)w["theme"]).ContainsKey("iconColor")))
                    throw new Exception("The icon color was not restricted to the selected launcher.");
                MergedControl<Button>("Reset Icon color").RaiseEvent(new RoutedEventArgs(System.Windows.Controls.Button.ClickEvent));
                if(((Json)hasIcon[0]["theme"]).ContainsKey("iconColor"))throw new Exception("Reset did not restore inherited icon color.");
                TypeMerged("Font family","Arial");
                if(SelectedWidgets.Where(w=>Format.SupportsTheme(layout,w,"font")).Any(w=>!Equals(Format.ThemeValue(layout,w,"font"),"Arial")) ||
                   SelectedWidgets.Any(w=>Format.S(w,"type")=="spacer" && w.ContainsKey("theme") && ((Json)w["theme"]).ContainsKey("font")))
                    throw new Exception("A bulk font edit targeted a widget without text.");
                var prior=Format.JsonText(layout);
                TypeMerged("Corner radius","65");
                if(Format.JsonText(layout)!=prior)throw new Exception("Invalid radius changed the selection.");
                TypeMerged("Width (DIP)","156");
                if(SelectedWidgets.Where(w=>Format.S(w,"type")!="tasks").Any(w=>Format.N(w,"width",0)!=156) ||
                    Format.N(SelectedWidgets.Single(w=>Format.S(w,"type")=="tasks"),"width",0)!=180)
                    throw new Exception("Fixed width must only edit widgets using fixed dimensions.");
                var subset=SelectedWidgets.Where(w=>Format.S(w,"type")!="launcher").ToArray();
                SetSelectedIds(subset.Select(w=>Format.S(w,"id")));
                string order=Format.JsonText(layout);
                MergedControl<Button>("Move earlier in group").RaiseEvent(new RoutedEventArgs(System.Windows.Controls.Button.ClickEvent));
                var grouped=Format.Each(layout).Where(w=>Format.S(w,"surface")=="dock").Select(w=>Format.S(w,"type")).ToArray();
                if(!grouped.SequenceEqual(new[]{"spacer","tasks","launcher"}))throw new Exception("Group reorder did not retain selected relative order.");
                Undo();if(Format.JsonText(layout)!=order)throw new Exception("Bulk group reorder did not undo together.");
                var desktop=Format.Widget("cpu","desktop","left",180,90);
                var top=Format.Widget("memory","top","right",100,36);
                desktop["widthMode"]="percent";desktop["widthPercent"]=15;
                top["barWidthMode"]="percent";top["barWidthPercent"]=25;
                Format.Widgets(layout).Add(desktop);Format.Widgets(layout).Add(top);
                SetSelectedIds(new[]{Format.S(desktop,"id"),Format.S(top,"id")});
                string beforePercent=Format.JsonText(layout);
                TypeMerged("Width (%)","33");
                if(Format.N(desktop,"widthPercent",0)!=33 || Format.N(top,"barWidthPercent",0)!=33)
                    throw new Exception("One percentage field should edit both free and bar widgets.");
                Undo();if(Format.JsonText(layout)!=beforePercent)throw new Exception("Mixed-surface size edit needs one Undo.");
            }finally{
                layout=Format.Parse(before);
                history.Clear();history.AddRange(oldHistory);
                SetSelectedIds(new string[0]);
                Save();Refresh();
            }
        }
    }
}
