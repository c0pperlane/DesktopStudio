using System;
using System.Collections.Generic;
using System.Globalization;
using System.Linq;
using System.Text.RegularExpressions;
using System.Windows;
using System.Windows.Automation;
using System.Windows.Controls;
using System.Windows.Input;
using System.Windows.Media;
using System.Windows.Threading;
using Forms=System.Windows.Forms;
using Json=System.Collections.Generic.Dictionary<string,object>;

namespace DesktopStudio
{
    internal sealed partial class Editor
    {
        static bool MixedValue<T>(Json[] items,Func<Json,T> read,out T first)
        {
            first=read(items[0]);
            var equality=EqualityComparer<T>.Default;
            for(int i=1;i<items.Length;i++)if(!equality.Equals(first,read(items[i])))return true;
            return false;
        }

        static string TargetNames(IEnumerable<Json> items)
        {
            return String.Join(", ",items.GroupBy(w=>Format.Label(Format.S(w,"type")))
                .Select(group=>group.Key+(group.Count()>1?" × "+group.Count():"")));
        }

        void MergedLabel(string title,Json[] targets,int total)
        {
            MergedLabel(title,targets,total,null);
        }

        void MergedLabel(string title,Json[] targets,int total,Button reset,string detail=null)
        {
            if(targets.Length==0)return;
            var line=new DockPanel{Margin=new Thickness(0,8,0,3),Tag="label"};
            if(reset!=null){DockPanel.SetDock(reset,Dock.Right);line.Children.Add(reset);}
            if(targets.Length<total){
                var scope=Text(targets.Length+" of "+total,11,false);
                scope.Foreground=SystemParameters.HighContrast?SystemColors.WindowTextBrush:Brush("#BBBBBB");
                scope.Margin=new Thickness(5,0,2,0);scope.ToolTip=TargetNames(targets);
                DockPanel.SetDock(scope,Dock.Right);line.Children.Add(scope);
            }
            var name=Text(title,12,false);name.Foreground=SystemParameters.HighContrast?SystemColors.WindowTextBrush:Brush("#D2D2D2");
            name.ToolTip=title+" · "+TargetNames(targets)+(detail==null?"":"\n"+detail);
            line.Children.Add(name);Side.Children.Add(line);
        }

        void ApplyMerged<T>(string title,Json[] targets,T value,Func<Json,T> read,Action<Json,T> write,Func<Json,bool> needsOverride=null)
        {
            // The inspector captures records when it is built. A deferred text edit belongs
            // to those records even if keyboard focus has since moved to another selection.
            var live=new HashSet<Json>(Format.Each(layout));
            var changed=targets.Where(w=>live.Contains(w) && (!EqualityComparer<T>.Default.Equals(read(w),value) ||
                needsOverride!=null && needsOverride(w))).ToArray();
            if(changed.Length==0)return;
            Change(delegate{foreach(var w in changed)write(w,value);},"Updated "+title.ToLowerInvariant()+".");
        }

        void MergedChoice(string title,Json[] targets,int total,string[] labels,Func<Json,int> read,Action<Json,int> write,int displayOnly=-1)
        {
            if(targets.Length==0)return;
            MergedLabel(title,targets,total);
            int first;bool mixed=MixedValue(targets,read,out first);
            var list=new ComboBox();
            if(mixed)list.Items.Add(new ComboBoxItem{Content="Mixed",IsEnabled=false});
            for(int i=0;i<labels.Length;i++){
                if(i==displayOnly)list.Items.Add(new ComboBoxItem{Content=labels[i],IsEnabled=false});
                else list.Items.Add(labels[i]);
            }
            list.SelectedIndex=mixed?0:first;
            AutomationProperties.SetName(list,title);
            list.SelectionChanged+=delegate{
                int value=list.SelectedIndex-(mixed?1:0);
                if(!building && value>=0 && value<labels.Length && value!=displayOnly)ApplyMerged(title,targets,value,read,write);
            };
            Side.Children.Add(list);
        }

        void MergedCheck(string title,Json[] targets,int total,Func<Json,bool> read,Action<Json,bool> write,Button reset=null,Func<Json,bool> inherited=null)
        {
            if(targets.Length==0)return;
            bool first;bool mixed=MixedValue(targets,read,out first);
            var row=new DockPanel{Margin=new Thickness(0,7,0,1)};
            if(reset!=null){DockPanel.SetDock(reset,Dock.Right);row.Children.Add(reset);}
            if(targets.Length<total){
                var scope=Text(targets.Length+" of "+total,11,false);scope.ToolTip=TargetNames(targets);
                scope.Foreground=SystemParameters.HighContrast?SystemColors.WindowTextBrush:Brush("#BBBBBB");
                DockPanel.SetDock(scope,Dock.Right);row.Children.Add(scope);
            }
            var check=new CheckBox{Content=mixed?title+" · Mixed":title,IsChecked=mixed?(bool?)null:first};
            AutomationProperties.SetName(check,title);
            check.ToolTip=(mixed?"Mixed · ":"")+TargetNames(targets);
            check.Click+=delegate{if(!building)ApplyMerged(title,targets,mixed || check.IsChecked==true,read,write,inherited);};
            row.Children.Add(check);Side.Children.Add(row);
        }

        Grid MergedInput(string title,Json[] targets,Func<Json,string> read,Action<Json,string> write,Func<string,string> error,Func<Json,bool> needsOverride=null)
        {
            string first;bool mixed=MixedValue(targets,read,out first);
            var row=new Grid();
            var input=new TextBox{Text=mixed?"":first};
            AutomationProperties.SetName(input,title);
            row.Children.Add(input);
            if(mixed){
                AutomationProperties.SetHelpText(input,"Mixed values. Enter a value to apply to "+TargetNames(targets)+".");
                var hint=Text("Mixed",12,false);hint.Margin=new Thickness(11,0,7,0);hint.IsHitTestVisible=false;
                hint.Foreground=SystemParameters.HighContrast?SystemColors.GrayTextBrush:Brush("#ACACAC");
                row.Children.Add(hint);
                input.TextChanged+=delegate{hint.Visibility=input.Text.Length==0?Visibility.Visible:Visibility.Collapsed;};
            }
            bool touched=false,committed=false;
            var owner=layout;
            input.TextChanged+=delegate{touched=true;};
            Action apply=delegate{
                if(building || committed || !touched)return;
                string value=input.Text;
                string invalid=error==null?null:error(value);
                if(!String.IsNullOrEmpty(invalid)){input.Text=mixed?"":first;touched=false;Note(invalid);return;}
                committed=true;
                window.Dispatcher.BeginInvoke((Action)delegate{
                    if(Object.ReferenceEquals(layout,owner))ApplyMerged(title,targets,value,read,write,needsOverride);
                    committed=false;touched=false;
                },DispatcherPriority.Input);
            };
            input.LostKeyboardFocus+=delegate{apply();};
            input.KeyDown+=delegate(object sender,KeyEventArgs e){
                if(e.Key==Key.Enter){e.Handled=true;apply();}
                if(e.Key==Key.Escape){e.Handled=true;input.Text=mixed?"":first;touched=false;}
            };
            return row;
        }

        void MergedText(string title,Json[] targets,int total,Func<Json,string> read,Action<Json,string> write,Func<string,string> error=null)
        {
            if(targets.Length==0)return;
            MergedLabel(title,targets,total);Side.Children.Add(MergedInput(title,targets,read,write,error));
        }

        static string IntegerError(string title,string value,int min,int max)
        {
            int n;return Int32.TryParse(value,NumberStyles.Integer,CultureInfo.InvariantCulture,out n) && n>=min && n<=max
                ? null : title+" must be between "+min+" and "+max+".";
        }

        void MergedNumber(string title,string key,Json[] targets,int total,int min,int max,int fallback)
        {
            MergedText(title,targets,total,w=>Format.N(w,key,fallback).ToString(CultureInfo.InvariantCulture),
                (w,v)=>w[key]=Int32.Parse(v,CultureInfo.InvariantCulture),v=>IntegerError(title,v,min,max));
        }

        static Json LocalStyle(Json w)
        {
            object theme;return w.TryGetValue("theme",out theme)?theme as Json:null;
        }

        Button OverrideReset(string title,string key,Json[] targets)
        {
            if(!targets.Any(w=>LocalStyle(w)!=null && LocalStyle(w).ContainsKey(key)))return null;
            var reset=new Button{Content="Reset",FontSize=11,Padding=new Thickness(5,1,5,1),Margin=new Thickness(5,0,0,0),
                ToolTip="Use inherited "+title.ToLowerInvariant()+" on the selected widgets"};
            AutomationProperties.SetName(reset,"Reset "+title);
            reset.Click+=delegate{
                var live=new HashSet<Json>(Format.Each(layout));
                Change(delegate{foreach(var w in targets)if(live.Contains(w))Format.ResetThemeValue(w,key);},"Restored inherited "+title.ToLowerInvariant()+".");
            };
            return reset;
        }

        void MergedThemeField(string title,string key,Json[] items)
        {
            var targets=items.Where(w=>Format.SupportsTheme(layout,w,key)).ToArray();
            if(targets.Length==0)return;
            bool isFont=key=="font",isNumber=key=="radius" || key=="backgroundOpacity",color=!isFont && !isNumber;
            Func<Json,string> read=w=>{
                string value=Convert.ToString(Format.ThemeValue(layout,w,key),CultureInfo.InvariantCulture);
                return color?value.ToUpperInvariant():value;
            };
            Action<Json,string> write=(w,v)=>Format.SetThemeValue(w,key,isNumber?(object)Int32.Parse(v,CultureInfo.InvariantCulture):
                color?v.ToUpperInvariant():v.Trim());
            Func<string,string> error=v=>{
                if(isNumber)return IntegerError(title,v,0,key=="radius"?64:100);
                if(isFont)return String.IsNullOrWhiteSpace(v)?"Enter a font family.":null;
                return Regex.IsMatch(v,@"\A#[0-9a-fA-F]{6}\z")?null:"Enter a six-digit color such as #787878.";
            };
            string detail=null;
            if(key=="accent2"){
                var dormant=targets.Where(w=>Format.DormantSecondary(layout,w)).ToArray();
                if(dormant.Length>0)detail="Saved for another style on "+TargetNames(dormant)+".";
            }
            MergedLabel(title,targets,items.Length,OverrideReset(title,key,targets),detail);
            Func<Json,bool> inherited=w=>LocalStyle(w)==null || !LocalStyle(w).ContainsKey(key);
            var input=MergedInput(title,targets,read,write,error,inherited);
            if(detail!=null)input.ToolTip=detail;
            if(!color){Side.Children.Add(input);return;}
            string first;bool mixed=MixedValue(targets,read,out first);
            var line=new DockPanel();var swatch=new Grid{Width=18,Height=18,ClipToBounds=true};
            if(mixed){
                swatch.Background=Brush("#BEBEBE");
                var half=new System.Windows.Shapes.Polygon{Fill=Brush("#535353"),Points=new PointCollection{new Point(0,18),new Point(18,0),new Point(18,18)}};
                swatch.Children.Add(half);
            }else swatch.Background=Brush(first);
            var picker=new Button{Content=swatch,Width=36,Padding=new Thickness(2),Margin=new Thickness(0,0,5,0),ToolTip="Choose "+title.ToLowerInvariant()};
            AutomationProperties.SetName(picker,"Choose "+title);
            picker.Click+=delegate{
                using(var dialog=new Forms.ColorDialog{FullOpen=true,Color=System.Drawing.ColorTranslator.FromHtml(first)}){
                    var owner=new Forms.NativeWindow();owner.AssignHandle(ActiveWindowHandle);
                    try{
                        if(dialog.ShowDialog(owner)!=Forms.DialogResult.OK)return;
                        var c=dialog.Color;var v=String.Format("#{0:X2}{1:X2}{2:X2}",c.R,c.G,c.B);
                        ApplyMerged(title,targets,v,read,write,inherited);
                    }finally{owner.ReleaseHandle();}
                }
            };
            DockPanel.SetDock(picker,Dock.Left);line.Children.Add(picker);line.Children.Add(input);Side.Children.Add(line);
        }

        void MergedAppearance(Json[] items)
        {
            Section("Appearance");
            MergedThemeField("Font family","font",items);
            MergedThemeField("Corner radius","radius",items);
            MergedThemeField("Background opacity (%)","backgroundOpacity",items);
            var surfaces=items.Where(w=>Format.SupportsTheme(layout,w,"backdropBlur")).ToArray();
            const string blurTitle="Blur behind surface";
            MergedCheck(blurTitle,surfaces,items.Length,w=>Format.B(Format.EffectiveTheme(layout,w),"backdropBlur",false),
                (w,b)=>Format.SetThemeValue(w,"backdropBlur",b),OverrideReset(blurTitle,"backdropBlur",surfaces),
                w=>LocalStyle(w)==null || !LocalStyle(w).ContainsKey("backdropBlur"));
            if(surfaces.Length>0 && surfaces.All(w=>Equals(Format.ThemeValue(layout,w,"backdropBlur"),true) &&
                Equals(Format.ThemeValue(layout,w,"backgroundOpacity"),100)))MaterialHint(Side);
            MergedThemeField("Icon color","iconColor",items);
            for(int i=0;i<Format.ColorKeys.Length;i++){
                string key=Format.ColorKeys[i];
                MergedThemeField(key=="background"?"Background":key=="panel"?"Panel color":Format.ColorNames[i],key,items);
            }
            var names=new[]{"Use desktop style"}.Concat(Format.SkinNames).Concat(new[]{"Custom"}).ToArray();
            MergedChoice("Widget style",items,items.Length,names,w=>{
                Json local=LocalStyle(w);if(local==null)return 0;
                int index=Format.MatchSkin(local);return index>=0?index+1:names.Length-1;
            },(w,i)=>{
                if(i==0)w.Remove("theme");else w["theme"]=Format.SkinWithMaterial(Format.SkinNames[i-1],LocalStyle(w));
                w.Remove("finish");
            },names.Length-1);
            MergedChoice("Widget finish",items,items.Length,new[]{"Use style finish"}.Concat(Format.FinishNames).ToArray(),
                w=>Array.IndexOf(Format.Finishes,Format.S(w,"finish"))+1,(w,i)=>{
                    if(i==0)w.Remove("finish");else w["finish"]=Format.Finishes[i-1];
                });
            var clocks=items.Where(w=>Format.S(w,"type")=="clock").ToArray();
            string[] faces={"digital","analog","minimal"};
            MergedChoice("Clock face",clocks,items.Length,new[]{"Digital dial","Analog","Minimal"},
                w=>Math.Max(0,Array.IndexOf(faces,Format.S(w,"style","digital"))),(w,i)=>w["style"]=faces[i]);
        }

        void MergedDimension(string name,Json[] items)
        {
            string key=name.ToLowerInvariant(),modeKey="bar"+name+"Mode",percentKey="bar"+name+"Percent";
            Func<Json,string> modeFor=w=>Format.IsBar(Format.S(w,"surface"))?modeKey:key+"Mode";
            MergedChoice(name+" sizing",items,items.Length,new[]{"Fixed","Fit content","Percent"},
                w=>Array.IndexOf(Format.SizeModes,Format.S(w,modeFor(w),"fixed")),(w,i)=>w[modeFor(w)]=Format.SizeModes[i]);
            var fixedSize=items.Where(w=>Format.S(w,modeFor(w),"fixed")=="fixed").ToArray();
            MergedNumber(name+" (DIP)",key,fixedSize,items.Length,1,32768,name=="Width"?160:32);
            var percent=items.Where(w=>Format.S(w,modeFor(w))=="percent").ToArray();
            Func<Json,string> percentFor=w=>Format.IsBar(Format.S(w,"surface"))?percentKey:key+"Percent";
            string title=name+" (%)";
            MergedText(title,percent,items.Length,w=>Format.N(w,percentFor(w),name=="Width"?25:5).ToString(CultureInfo.InvariantCulture),
                (w,v)=>w[percentFor(w)]=Int32.Parse(v,CultureInfo.InvariantCulture),v=>IntegerError(title,v,1,100));
        }

        void ReorderMerged(Json[] bars,int step)
        {
            var selection=new HashSet<Json>(bars);
            Change(delegate{
                var list=Format.Widgets(layout);
                var groups=Format.Each(layout).Where(w=>Format.IsBar(Format.S(w,"surface")))
                    .GroupBy(w=>new{Surface=Format.S(w,"surface"),Group=Format.S(w,"group"),Display=DisplayOf(w)});
                foreach(var group in groups){
                    var members=group.ToArray();
                    if(!members.Any(selection.Contains))continue;
                    int[] slots=members.Select(w=>list.IndexOf(w)).ToArray();
                    int start=step<0?1:members.Length-2,end=step<0?members.Length:-1;
                    for(int i=start;i!=end;i-=step){
                        int neighbor=i+step;
                        if(!selection.Contains(members[i]) || selection.Contains(members[neighbor]))continue;
                        var other=members[neighbor];members[neighbor]=members[i];members[i]=other;
                    }
                    for(int i=0;i<members.Length;i++)list[slots[i]]=members[i];
                }
            },"Reordered selected bar widgets.");
        }

        void MergedInspector(Json[] items)
        {
            int total=items.Length;
            Heading(total+" widgets selected");
            Explain(TargetNames(items));
            CombineSelectedButton(items);
            MergedAppearance(items);
            WidgetContentSettings(items);
            TaskButtonSettings(items.Where(w=>Format.S(w,"type")=="tasks").ToArray(),total);
            Section("Placement");
            InteractionSettings(items);
            MergedCheck("Enabled",items,total,w=>Format.B(w,"enabled",true),(w,v)=>w["enabled"]=v);
            MergedChoice("Surface",items,total,Format.SurfaceNames,w=>Array.IndexOf(Format.Surfaces,Format.S(w,"surface")),
                (w,i)=>Format.MoveToSurface(w,Format.Surfaces[i]));
            var monitorsList=Get<ComboBox>("Displays").Items.Cast<string>().Concat(new[]{"All displays"}).ToArray();
            int allIndex=monitorsList.Length-1;
            MergedChoice("Display",items,total,monitorsList,DisplayChoiceOf,(w,i)=>{
                if(i==allIndex){SetDisplayAll(w);return;}
                SetDisplay(w,i);
                SelectPreviewDisplay(i);
            });
            var bars=items.Where(w=>Format.IsBar(Format.S(w,"surface"))).ToArray();
            var free=items.Except(bars).ToArray();
            bool vertical=bars.Any(w=>Format.Vertical(Format.Edge(layout,Format.S(w,"surface"))));
            bool horizontal=bars.Any(w=>!Format.Vertical(Format.Edge(layout,Format.S(w,"surface"))));
            string[] groups=vertical && horizontal?new[]{"Start","Center","End"}:
                vertical?new[]{"Top","Center","Bottom"}:new[]{"Left","Center","Right"};
            MergedChoice("Group",bars,total,groups,w=>Array.IndexOf(Format.Groups,Format.S(w,"group")),(w,i)=>w["group"]=Format.Groups[i]);
            if(bars.Length>0){
                MergedLabel("Order in group",bars,total);
                var order=new System.Windows.Controls.Primitives.UniformGrid{Columns=2};
                foreach(int step in new[]{-1,1}){
                    var move=new Button{Content=step<0?"Earlier":"Later",Padding=new Thickness(6,5,6,5),Margin=new Thickness(0,0,3,0)};
                    AutomationProperties.SetName(move,step<0?"Move earlier in group":"Move later in group");
                    move.Click+=delegate{ReorderMerged(bars,step);};order.Children.Add(move);
                }
                Side.Children.Add(order);
            }
            MergedCheck("Pass clicks through",free,total,w=>Format.B(w,"clickThrough",false),(w,v)=>w["clickThrough"]=v);
            MergedNumber("Horizontal position (DIP)","x",free,total,-32768,32768,0);
            MergedNumber("Vertical position (DIP)","y",free,total,-32768,32768,0);
            MergedDimension("Width",items);
            MergedDimension("Height",items);
            var launchers=items.Where(w=>Format.S(w,"type")=="launcher").ToArray();
            if(launchers.Length>0){
                Section("Launcher");
                MergedText("Launcher label",launchers,total,w=>Format.S(w,"label"),(w,v)=>{if(v.Length==0)w.Remove("label");else w["label"]=v;});
                MergedText("Application or file",launchers,total,w=>Format.S(w,"path"),(w,v)=>w["path"]=v);
            }
            MergedMedia(items);
        }
    }
}
