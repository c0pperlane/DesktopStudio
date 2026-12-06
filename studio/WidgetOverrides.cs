using System;
using System.Collections.Generic;
using System.Linq;
using System.Windows;
using System.Windows.Automation;
using System.Windows.Controls;
using System.Windows.Input;
using Json=System.Collections.Generic.Dictionary<string,object>;
using Forms=System.Windows.Forms;

namespace DesktopStudio
{
    // One generic appearance value a widget can set for itself instead of inheriting it.
    internal sealed class OverrideProperty
    {
        internal readonly string Key,Title,Kind;
        internal readonly int Min,Max;
        internal OverrideProperty(string key,string title,string kind,int min=0,int max=0){Key=key;Title=title;Kind=kind;Min=min;Max=max;}
    }

    internal sealed partial class Format
    {
        // Every value the runtime reads per widget (Widget.theme and the widget's own "finish").
        internal static readonly OverrideProperty[] WidgetOverrides={
            new OverrideProperty("radius","Corner radius","number",0,64),
            new OverrideProperty("finish","Surface finish","finish"),
            new OverrideProperty("backgroundOpacity","Background opacity (%)","number",0,100),
            new OverrideProperty("backdropBlur","Blur behind surface","flag"),
            new OverrideProperty("background","Background","color"),
            new OverrideProperty("panel","Card color","color"),
            new OverrideProperty("text","Text","color"),
            new OverrideProperty("muted","Secondary text","color"),
            new OverrideProperty("border","Border","color"),
            new OverrideProperty("accent","Accent","color"),
            new OverrideProperty("accent2","Secondary accent","color"),
            new OverrideProperty("iconColor","Icon color","color"),
            new OverrideProperty("font","Font family","font")
        };
        static Json LocalTheme(Json widget)
        {
            object raw;
            return widget.TryGetValue("theme",out raw)?raw as Json:null;
        }
        internal static bool IsOverridden(Json widget,string key)
        {
            if(key=="finish")return widget.ContainsKey("finish");
            var local=LocalTheme(widget);
            return local!=null && local.ContainsKey(key);
        }
        // The number of values this widget sets for itself.
        internal static int OverrideCount(Json widget)
        {
            var local=LocalTheme(widget);
            return (local==null?0:local.Count)+(widget.ContainsKey("finish")?1:0);
        }
        internal static void SetOverride(Json widget,string key,object value)
        {
            if(key=="finish")widget["finish"]=value;
            else SetThemeValue(widget,key,value);
        }
        // Removes the widget's own value so it inherits again; an empty theme is removed entirely.
        internal static void ClearOverride(Json widget,string key)
        {
            if(key=="finish")widget.Remove("finish");
            else ResetThemeValue(widget,key);
        }
        internal static void ClearOverrides(Json widget)
        {
            widget.Remove("theme");
            widget.Remove("finish");
        }
        // True when the widget's bar sets this value for every item on it, as the runtime's
        // tileTheme (radius) and tileFaceMaterial (opacity, blur) do.
        internal static bool BarOwns(Json layout,Json widget,string key)
        {
            string surface=S(widget,"surface");
            if(!IsBar(surface))return false;
            if(key=="radius")return BarRadius(layout,surface)>=0;
            if(key=="backgroundOpacity")return layout.ContainsKey(BarMaterialOpacityKey(surface));
            if(key=="backdropBlur")return layout.ContainsKey(BarBlurKey(surface));
            return false;
        }
        // Where an inherited value comes from.
        internal static string OverrideSource(Json layout,Json widget,string key)
        {
            if(BarOwns(layout,widget,key))return S(widget,"surface")=="top"?"Top bar":"Dock";
            var local=LocalTheme(widget);
            if(key=="finish" && local!=null && local.ContainsKey("finish"))return "Widget style preset";
            return "Desktop style";
        }
        // The value the widget would show without its own setting for this key.
        internal static object InheritedValue(Json layout,Json widget,string key)
        {
            string surface=S(widget,"surface");
            if(key=="backgroundOpacity" && BarOwns(layout,widget,key))return BarMaterialOpacity(layout,surface);
            if(key=="backdropBlur" && BarOwns(layout,widget,key))return B(layout,BarBlurKey(surface),false);
            var copy=new Json(widget);
            if(key=="finish")copy.Remove("finish");
            else{
                var local=LocalTheme(copy);
                if(local!=null){
                    var trimmed=new Json(local);trimmed.Remove(key);
                    if(trimmed.Count==0)copy.Remove("theme");else copy["theme"]=trimmed;
                }
            }
            return ThemeValue(layout,copy,key);
        }
        internal static string OverrideText(OverrideProperty p,object value)
        {
            if(value==null)return "—";
            if(p.Kind=="flag")return value is bool && (bool)value?"On":"Off";
            if(p.Kind=="finish"){int i=Array.IndexOf(Finishes,Convert.ToString(value));return i<0?Convert.ToString(value):FinishNames[i];}
            return Convert.ToString(value,System.Globalization.CultureInfo.InvariantCulture);
        }

        internal static void WidgetOverrideTest()
        {
            var layout=Preset(Presets[0]);
            var clock=Widget("clock","desktop","left",340,158);
            Format.Widgets(layout).Add(clock);
            object inherited=InheritedValue(layout,clock,"radius");
            if(OverrideCount(clock)!=0 || IsOverridden(clock,"radius"))throw new InvalidOperationException("A new widget must inherit everything.");
            SetOverride(clock,"radius",7);SetOverride(clock,"finish","outline");SetOverride(clock,"backgroundOpacity",35);
            if(OverrideCount(clock)!=3 || N(EffectiveTheme(layout,clock),"radius",-1)!=7 || S(EffectiveTheme(layout,clock),"finish")!="outline" ||
               !Equals(InheritedValue(layout,clock,"radius"),inherited))
                throw new InvalidOperationException("Overrides must win while the inherited value stays visible.");
            var reloaded=Parse(JsonText(layout));
            var saved=Each(reloaded).First(w=>S(w,"id")==S(clock,"id"));
            if(N(LocalTheme(saved),"radius",-1)!=7 || S(saved,"finish")!="outline" || N(LocalTheme(saved),"backgroundOpacity",-1)!=35)
                throw new InvalidOperationException("Overrides must persist in the profile.");
            ClearOverride(clock,"radius");ClearOverride(clock,"finish");
            if(IsOverridden(clock,"radius") || clock.ContainsKey("finish") || !Equals(ThemeValue(layout,clock,"radius"),inherited))
                throw new InvalidOperationException("Unchecking an override must remove its key so the widget inherits again.");
            ClearOverride(clock,"backgroundOpacity");
            if(clock.ContainsKey("theme"))throw new InvalidOperationException("Removing the last override must remove the theme record.");
            SetOverride(clock,"accent","#123456");SetOverride(clock,"finish","glass");
            ClearOverrides(clock);
            if(OverrideCount(clock)!=0 || clock.ContainsKey("theme") || clock.ContainsKey("finish"))
                throw new InvalidOperationException("Reset all overrides must remove every per-widget value.");
            var bar=Widget("cpu","top","left",120,36);Format.Widgets(layout).Add(bar);
            layout[BarRadiusKey("top")]=5;layout[BarMaterialOpacityKey("top")]=60;
            if(!BarOwns(layout,bar,"radius") || OverrideSource(layout,bar,"radius")!="Top bar" ||
               !Equals(InheritedValue(layout,bar,"backgroundOpacity"),60) || BarOwns(layout,bar,"accent") ||
               OverrideSource(layout,bar,"accent")!="Desktop style")
                throw new InvalidOperationException("Bar-wide values must be reported as inherited from the bar.");
        }
    }

    internal sealed partial class Editor
    {
        string collapsedOverrides="";

        // Options that only this kind of widget has, under their own heading.
        void WidgetOptions(Json w)
        {
            string type=Format.S(w,"type");
            Section(Format.Label(type)+" options");
            bool any=false;
            if(type=="clock"){
                string[] faces={"digital","analog","minimal"};
                int chosen=Array.IndexOf(faces,Format.S(w,"style","digital"));
                Select("Clock face",new[]{"Digital dial","Analog","Minimal"},Math.Max(0,chosen),i=>Change(()=>w["style"]=faces[i],"Changed the clock face."));
                any=true;
            }
            if(type=="launcher"){
                Field("Launcher label",Format.S(w,"label"),v=>Change(()=>{if(v.Length==0)w.Remove("label");else w["label"]=v;},"Updated launcher label."));
                Field("Application or file",Format.S(w,"path"),v=>Change(()=>w["path"]=v,"Updated launcher."));
                any=true;
            }
            any|=WidgetContentSettings(new[]{w},null);
            if(type=="addon"){Explain("Addon: "+Format.S(w,"addonId"));any=true;}
            bool elsewhere=type=="tasks" || type=="combo" || type=="nowPlaying" || type=="lyrics" || type=="visualizer";
            if(!any && !elsewhere)Explain("This widget has no options of its own at its current size. Its look can still be changed under Appearance.");
        }

        void WidgetAppearance(Json w)
        {
            string surface=Format.S(w,"surface");
            if(Format.IsBar(surface)){
                BarBackgroundSelector(surface);
                BarMaterialControls(surface);
            }
            var options=new List<string>{"None (inherit desktop style)"};options.AddRange(Format.SkinNames);
            Json local=w.ContainsKey("theme")?w["theme"] as Json:null;
            int index=local==null?0:Format.MatchSkin(local)+1;
            if(local!=null && index==0){options.Add("Custom overrides");index=options.Count-1;}
            Select("Style preset",options.ToArray(),index,i=>{
                if(i>Format.SkinNames.Length)return;
                Change(()=>{if(i==0)w.Remove("theme");else w["theme"]=Format.SkinWithMaterial(Format.SkinNames[i-1],local);w.Remove("finish");},"Updated this widget’s style.");
            });
            OverrideInspector(w);
        }

        void OverrideInspector(Json w)
        {
            string id=Format.S(w,"id"),surface=Format.S(w,"surface");
            int count=Format.OverrideCount(w);
            var details=new StackPanel{Margin=new Thickness(0,4,0,0)};
            string header="Override inherited values"+(count==0?"":" ("+count+")");
            var expander=new Expander{Header=header,Content=details,Foreground=Brush("#E0E0E0"),Margin=new Thickness(0,10,0,3),
                IsExpanded=expandedWidget==id || (count>0 && collapsedOverrides!=id)};
            AutomationProperties.SetName(expander,"Override inherited values");
            expander.ToolTip=count==0?"This widget inherits every appearance value.":count==1?"This widget overrides one inherited value.":"This widget overrides "+count+" inherited values.";
            expander.Expanded+=delegate{expandedWidget=id;if(collapsedOverrides==id)collapsedOverrides="";};
            expander.Collapsed+=delegate{if(expandedWidget==id)expandedWidget="";collapsedOverrides=id;};
            Side.Children.Add(expander);
            string barName=surface=="top"?"Top bar":"Dock";
            Hint(details,"Unchecked values follow the "+(Format.IsBar(surface)?"desktop style and the "+barName.ToLowerInvariant()+"’s settings":"desktop style")+
                " (Appearance). Check a value to set it for this widget only; uncheck it to inherit again.");
            var local=w.ContainsKey("theme")?w["theme"] as Json:null;
            if(local!=null && Format.MatchSkin(local)>=0)
                Hint(details,"The "+Format.SkinNames[Format.MatchSkin(local)]+" preset sets every color below. Uncheck a color to use the desktop style’s instead.");
            int hidden=0;
            foreach(var property in Format.WidgetOverrides){
                bool on=Format.IsOverridden(w,property.Key);
                bool supported=property.Key=="finish" || Format.SupportsTheme(layout,w,property.Key);
                if(!supported && !on){hidden++;continue;}
                OverrideRow(details,w,property,on,supported);
            }
            if(hidden>0)Hint(details,hidden==1?"One value this widget does not draw at its current size is hidden.":hidden+" values this widget does not draw at its current size are hidden.");
            var effective=Format.EffectiveTheme(layout,w);
            if(Format.B(effective,"backdropBlur",false) && Format.N(effective,"backgroundOpacity",100)==100 && !Format.BarOwns(layout,w,"backgroundOpacity"))MaterialHint(details);
            var reset=new Button{Content="Reset all overrides",HorizontalAlignment=HorizontalAlignment.Stretch,HorizontalContentAlignment=HorizontalAlignment.Left,
                Margin=new Thickness(0,8,0,2),IsEnabled=count>0};
            reset.ToolTip=count>0?"Remove this widget’s own values so it follows the desktop style again":"This widget already inherits every value";
            AutomationProperties.SetName(reset,"Reset all overrides");
            reset.Click+=delegate{Change(()=>Format.ClearOverrides(w),"This widget now inherits every appearance value.");};
            details.Children.Add(reset);
        }

        void Hint(Panel container,string text)
        {
            var t=Text(text,11.5,false);t.Foreground=Brush("#BDBDBD");t.TextWrapping=TextWrapping.Wrap;t.TextTrimming=TextTrimming.None;
            t.Margin=new Thickness(0,2,0,6);container.Children.Add(t);
        }

        void OverrideRow(Panel container,Json w,OverrideProperty p,bool on,bool supported)
        {
            bool owned=Format.BarOwns(layout,w,p.Key);
            string source=Format.OverrideSource(layout,w,p.Key);
            object inherited=Format.InheritedValue(layout,w,p.Key);
            object value=on?(p.Key=="finish"?w["finish"]:((Json)w["theme"])[p.Key]):inherited;
            // Two lines per value: the override checkbox, then the editor (greyed while inherited)
            // with where the value comes from beside it.
            var block=new StackPanel{Margin=new Thickness(0,3,0,4)};
            var box=new CheckBox{Content=p.Title,IsChecked=on};
            AutomationProperties.SetName(box,"Override "+p.Title.ToLowerInvariant());
            block.Children.Add(box);
            string caption=!on?"from "+source.ToLowerInvariant():owned?"ignored":supported?"own value":"not drawn";
            var note=Text(caption,10.5,false);note.Foreground=Brush(on && !owned?"#9FC3FF":"#9A9A9A");
            note.Margin=new Thickness(6,0,0,0);note.VerticalAlignment=VerticalAlignment.Center;
            note.ToolTip=!on?"Inherited from "+source.ToLowerInvariant()+(owned?" (Appearance › Bars)":" (Appearance)"):
                owned?"The "+source.ToLowerInvariant()+" sets this for every item on it, so this widget’s value has no effect.":
                supported?"This widget’s own value":"This widget does not draw this value at its current size.";
            if(owned){
                box.IsEnabled=on;
                box.ToolTip="The "+source.ToLowerInvariant()+" sets "+p.Title.ToLowerInvariant()+" for every item on it. Change it under Appearance › Bars.";
            }else box.ToolTip=on?"Uncheck to inherit "+Format.OverrideText(p,inherited)+" from "+source.ToLowerInvariant():
                "Inherits "+Format.OverrideText(p,inherited)+" from "+source.ToLowerInvariant()+". Check to set it for this widget only.";
            box.Click+=delegate{
                if(building)return;
                if(box.IsChecked==true)Change(()=>Format.SetOverride(w,p.Key,inherited),"This widget now sets its own "+p.Title.ToLowerInvariant()+".");
                else Change(()=>Format.ClearOverride(w,p.Key),"This widget inherits "+p.Title.ToLowerInvariant()+" again.");
            };
            var line=new DockPanel{Margin=new Thickness(22,2,0,0)};
            DockPanel.SetDock(note,Dock.Right);line.Children.Add(note);
            var editor=OverrideEditor(w,p,value);
            editor.IsEnabled=on && !owned;
            if(!editor.IsEnabled)editor.Opacity=.55;
            line.Children.Add(editor);
            block.Children.Add(line);
            container.Children.Add(block);
        }

        FrameworkElement OverrideEditor(Json w,OverrideProperty p,object value)
        {
            string name="Widget "+p.Title.ToLowerInvariant();
            Action<object> commit=v=>Change(()=>Format.SetOverride(w,p.Key,v),"Updated this widget’s "+p.Title.ToLowerInvariant()+".");
            switch(p.Kind){
                case "flag":{
                    var toggle=new CheckBox{Content="On",IsChecked=value is bool && (bool)value};
                    AutomationProperties.SetName(toggle,name);
                    toggle.Click+=delegate{if(!building)commit(toggle.IsChecked==true);};
                    return toggle;
                }
                case "finish":{
                    int chosen=Math.Max(0,Array.IndexOf(Format.Finishes,Convert.ToString(value)));
                    return ChoiceBox(name,Format.FinishNames,chosen,i=>commit(Format.Finishes[i]));
                }
                case "number":
                    return TextField(name,Convert.ToString(value,System.Globalization.CultureInfo.InvariantCulture),text=>{
                        int n;
                        if(!Int32.TryParse(text,out n)||n<p.Min||n>p.Max){Refresh();Note(p.Title+" must be between "+p.Min+" and "+p.Max+".");return;}
                        commit(n);
                    });
                case "font":
                    return TextField(name,Convert.ToString(value),text=>{
                        if(String.IsNullOrWhiteSpace(text)){Refresh();Note("Choose a font family.");return;}
                        commit(text.Trim());
                    });
                default:{
                    string hex=Convert.ToString(value);
                    if(hex==null || hex.Length!=7 || hex[0]!='#')hex="#808080";
                    var content=new DockPanel();
                    var swatch=new Border{Width=14,Height=14,CornerRadius=new CornerRadius(4),Background=Brush(hex),BorderThickness=new Thickness(1),
                        BorderBrush=Brush("#666666"),Margin=new Thickness(0,0,6,0)};
                    content.Children.Add(swatch);content.Children.Add(Text(hex.ToUpperInvariant(),11,false));
                    var button=new Button{Content=content,Padding=new Thickness(6,3,6,3),HorizontalContentAlignment=HorizontalAlignment.Left};
                    AutomationProperties.SetName(button,name+" "+hex);
                    button.ToolTip="Change "+p.Title.ToLowerInvariant()+" for this widget";
                    button.Click+=delegate{
                        using(var dialog=new Forms.ColorDialog{FullOpen=true,Color=System.Drawing.ColorTranslator.FromHtml(hex)}){
                            var owner=new Forms.NativeWindow();
                            owner.AssignHandle(new System.Windows.Interop.WindowInteropHelper(window).Handle);
                            try{
                                if(dialog.ShowDialog(owner)!=Forms.DialogResult.OK)return;
                                var c=dialog.Color;
                                commit(String.Format("#{0:X2}{1:X2}{2:X2}",c.R,c.G,c.B));
                            }finally{owner.ReleaseHandle();}
                        }
                    };
                    return button;
                }
            }
        }

        // Drives the override section the way a user would: check, edit, uncheck, reset all.
        internal void TestWidgetOverrides()
        {
            var saved=Format.JsonText(layout);var oldHistory=history.ToArray();
            try{
                var clock=Format.Widget("clock","desktop","left",340,158);
                var list=Format.Widgets(layout);list.Add(clock);
                string id=Format.S(clock,"id");
                SetSelectedIds(new[]{id});
                var expander=MergedElements(Side).OfType<Expander>().Single(e=>AutomationProperties.GetName(e)=="Override inherited values");
                if(expander.IsExpanded || !Equals(expander.Header,"Override inherited values"))
                    throw new Exception("A widget that inherits everything must start with its overrides collapsed.");
                var radius=MergedControl<TextBox>("Widget corner radius");
                if(radius.IsEnabled || radius.Text!=Format.N(Format.EffectiveTheme(layout,null),"radius",22).ToString())
                    throw new Exception("An inherited value must show the inherited value, disabled.");
                Func<string,CheckBox> toggle=title=>MergedControl<CheckBox>("Override "+title);
                Action<CheckBox,bool> click=(c,v)=>{c.IsChecked=v;c.RaiseEvent(new RoutedEventArgs(System.Windows.Controls.Primitives.ButtonBase.ClickEvent));};
                click(toggle("corner radius"),true);
                clock=Format.Each(Format.Parse(System.IO.File.ReadAllText(path))).First(w=>Format.S(w,"id")==id);
                if(!Format.IsOverridden(clock,"radius"))throw new Exception("Checking an override must write the widget's own value.");
                TypeMerged("Widget corner radius","9");
                clock=Format.Each(Format.Parse(System.IO.File.ReadAllText(path))).First(w=>Format.S(w,"id")==id);
                if(Format.N((Json)clock["theme"],"radius",-1)!=9)throw new Exception("Editing an override must persist the value.");
                if(!MergedElements(Side).OfType<Expander>().Single(e=>AutomationProperties.GetName(e)=="Override inherited values").IsExpanded)
                    throw new Exception("A widget with overrides must show them.");
                click(toggle("surface finish"),true);
                MergedControl<ComboBox>("Widget surface finish").SelectedIndex=2;
                clock=Format.Each(Format.Parse(System.IO.File.ReadAllText(path))).First(w=>Format.S(w,"id")==id);
                if(Format.S(clock,"finish")!="outline")throw new Exception("Finish override did not persist.");
                click(toggle("corner radius"),false);
                clock=Format.Each(Format.Parse(System.IO.File.ReadAllText(path))).First(w=>Format.S(w,"id")==id);
                if(Format.IsOverridden(clock,"radius") || clock.ContainsKey("theme"))
                    throw new Exception("Unchecking an override must remove its key from the profile.");
                MergedControl<Button>("Reset all overrides").RaiseEvent(new RoutedEventArgs(System.Windows.Controls.Primitives.ButtonBase.ClickEvent));
                clock=Format.Each(Format.Parse(System.IO.File.ReadAllText(path))).First(w=>Format.S(w,"id")==id);
                if(Format.OverrideCount(clock)!=0 || clock.ContainsKey("finish"))throw new Exception("Reset all overrides left values behind.");
                if(MergedControl<Button>("Reset all overrides").IsEnabled)throw new Exception("Reset all must be disabled once nothing is overridden.");
                if(!MergedElements(Side).OfType<TextBlock>().Any(t=>t.Text=="Clock options") || !MergedElements(Side).OfType<CheckBox>().Any(c=>Equals(c.Content,"Show seconds")))
                    throw new Exception("Clock options must be grouped under their own heading.");
            }finally{
                layout=Format.Parse(saved);history.Clear();history.AddRange(oldHistory);
                SetSelectedIds(new string[0]);Save();Refresh();
            }
        }
    }
}
