using System;
using System.Collections;
using System.Collections.Generic;
using System.Globalization;
using System.Linq;
using System.Windows;
using System.Windows.Automation;
using System.Windows.Controls;
using System.Windows.Documents;
using System.Windows.Media;
using System.Windows.Media.Effects;
using System.Windows.Shapes;
using Json=System.Collections.Generic.Dictionary<string,object>;

namespace DesktopStudio
{
    // Appearance > Panels: a static picture of the chosen shell panel in the detail card, drawn from the
    // same values Panels.exe reads (panels\PanelWindow.cs): the panel's own colours, radius, padding,
    // opacity and blur first, then the profile theme. Performance: each preview widget is labelled with
    // the redraw and sample counts from the last runtime snapshot.
    internal sealed class PanelLook
    {
        internal Brush Surface,Ink,Muted,Accent,Border;
        internal int Radius,Padding,Width,Opacity,Columns;
        internal bool Blur,Header;
        internal string Font;

        static string Str(Json map,string key,string fallback){object v;return map.TryGetValue(key,out v) && v is string?(string)v:fallback;}
        static int Num(Json map,string key,int fallback,int low,int high){object v;return map.TryGetValue(key,out v) && v is int?Math.Max(low,Math.Min(high,(int)v)):fallback;}
        static Brush Solid(string hex,string fallback)
        {
            Color color;
            try{color=(Color)ColorConverter.ConvertFromString(hex);}
            catch(FormatException){color=(Color)ColorConverter.ConvertFromString(fallback);}
            catch(NotSupportedException){color=(Color)ColorConverter.ConvertFromString(fallback);}
            var brush=new SolidColorBrush(color);brush.Freeze();return brush;
        }

        // transparencyEffects: Windows' Transparency effects switch (off makes panels opaque and unblurred).
        internal static PanelLook For(Json layout,string name,bool transparencyEffects)
        {
            var options=PanelPreferences.Get(layout,name);
            var theme=PanelPreferences.Child(layout,"theme");
            Func<string,string,Brush> color=(k,f)=>Solid(Str(options,k,Str(theme,k,f)),f);
            bool hc=SystemParameters.HighContrast;
            var look=new PanelLook();
            look.Surface=hc?SystemColors.WindowBrush:color("panel","#212121");
            look.Ink=hc?SystemColors.WindowTextBrush:color("text","#F4F4F4");
            look.Muted=hc?look.Ink:color("muted","#B8B8B8");
            look.Accent=hc?SystemColors.HighlightBrush:color("accent","#D7D7D7");
            look.Border=hc?look.Ink:color("border","#4A4A4A");
            int themeRadius=Num(theme,"radius",22,0,64);
            look.Radius=Num(options,"radius",name=="tray"?Math.Min(12,themeRadius):themeRadius,0,64);
            look.Padding=Num(options,"spacing",name=="tray"?6:16,name=="tray"?2:8,32);
            look.Width=Num(options,"width",PanelPreferences.DefaultWidth(name),260,880);
            look.Columns=Num(options,"columns",4,2,6);
            look.Font=Str(options,"font",Str(theme,"font","Segoe UI"));
            object v;
            look.Header=options.TryGetValue("showHeader",out v) && v is bool?(bool)v:name!="tray" && name!="control";
            // Material: the panel's opacity and blur, otherwise the desktop style's.
            var material=new Json(theme);
            if(options.TryGetValue("opacity",out v) && v is int)material["backgroundOpacity"]=v;
            if(options.TryGetValue("blur",out v) && v is bool)material["backdropBlur"]=v;
            bool clear=transparencyEffects && !hc;
            look.Opacity=clear?SurfaceMaterial.Opacity(material):100;
            look.Blur=clear && SurfaceMaterial.WantsBlur(material);
            return look;
        }
    }

    internal sealed partial class Editor
    {
        internal const string PanelPreviewTag="panel-preview",PanelFrameTag="panel-frame",CostBadgeTag="cost:";

        bool SelectedPanelIsOwn()
        {
            int index=Math.Max(0,Math.Min(selectedPanel,PanelPreferences.Styled.Length-1));
            string name=PanelPreferences.Styled[index];
            return PanelPreferences.StudioOnly(name) || Format.S(PanelPreferences.Get(layout,name),"host","windows")=="studio";
        }
        // The detail card on Appearance > Panels.
        void DrawPanelDetail()
        {
            selectedPanel=Math.Max(0,Math.Min(selectedPanel,PanelPreferences.Styled.Length-1));
            string name=PanelPreferences.Styled[selectedPanel];
            var options=PanelPreferences.Get(layout,name);
            bool own=SelectedPanelIsOwn();
            string label=PanelPreferences.StyledLabels[selectedPanel];
            var title=Get<TextBlock>("DetailTitle");
            if(!own){
                // Windows provides this panel: say so at normal text size and offer the switch right here.
                title.Text=label+" · Provided by Windows";
                var note=new TextBlock{Text="Windows draws this panel, so Desktop Studio can't preview or style it.",TextWrapping=TextWrapping.Wrap,TextTrimming=TextTrimming.None,
                    Foreground=Brush("#BDBDBD"),MaxWidth=420*Math.Max(1,TextScale.Factor),Margin=new Thickness(0,0,0,8)};
                var use=new Button{Content="Use Desktop Studio's "+label,HorizontalAlignment=HorizontalAlignment.Left,Padding=new Thickness(12,5,12,5)};
                use.Click+=delegate{Change(()=>PanelPreferences.Get(layout,name,true)["host"]="studio","Desktop Studio now provides the "+label+".");};
                // Wrap at the card's width (the preview box measures without a width limit).
                double room=Get<Border>("DetailCard").ActualWidth-40;
                if(room>120)note.MaxWidth=Math.Min(note.MaxWidth,room);
                var stack=new StackPanel{Margin=new Thickness(4)};stack.Children.Add(note);stack.Children.Add(use);
                ShowDetail(stack,0,64);
                // Plain text and a button: shown at the reader's text size, never scaled by the preview box.
                var box=Get<Viewbox>("DetailHost");box.Stretch=Stretch.None;box.MaxHeight=Double.PositiveInfinity;
                return;
            }
            var look=PanelLook.For(layout,name,SurfaceMaterial.WindowsBlurEnabled());
            var mock=PanelMock(name,look,WidgetArt.Wallpaper(Format.Theme(layout)));
            mock.Measure(new Size(Double.PositiveInfinity,Double.PositiveInfinity));
            title.Text=label+" · Panel preview · "+(look.Opacity<100?look.Opacity+"% opaque":"Opaque")+(look.Blur?" · Blurred":"");
            ShowDetail(mock,mock.DesiredSize.Width,mock.DesiredSize.Height);
            // Fit the whole panel in the card instead of growing past it.
            var host=Get<Viewbox>("DetailHost");
            host.StretchDirection=StretchDirection.DownOnly;
        }

        // A non-interactive picture of the panel over the wallpaper. Text sizes are inherited from
        // containers, so Windows text scaling (which scales local sizes) keeps the panel's proportions.
        internal static FrameworkElement PanelMock(string name,PanelLook look,Brush wallpaper)
        {
            const double margin=28;
            var family=new FontFamily(look.Font+", Segoe UI");
            var column=new StackPanel();
            Func<string,double,Brush,bool,FrameworkElement> text=(s,size,ink,bold)=>{
                var box=new Border{Child=new TextBlock{Text=s,Foreground=ink,FontWeight=bold?FontWeights.SemiBold:FontWeights.Normal,
                    TextTrimming=TextTrimming.CharacterEllipsis,VerticalAlignment=VerticalAlignment.Center}};
                TextElement.SetFontSize(box,size);TextElement.SetFontFamily(box,family);
                return box;
            };
            Func<double,double,double,Brush,FrameworkElement> block=(w,h,r,fill)=>new Border{Width=w,Height=h,CornerRadius=new CornerRadius(r),Background=fill};
            var soft=SurfaceMaterial.Tint(look.Ink,10);
            int label=Array.IndexOf(PanelPreferences.Styled,name);
            string heading=name=="tray"?"System tray":label>=0?PanelPreferences.StyledLabels[label]:name;
            if(look.Header){
                var head=new DockPanel{Margin=new Thickness(0,0,0,12)};
                var close=text("",12,look.Muted,false);((TextBlock)((Border)close).Child).FontFamily=new FontFamily("Segoe Fluent Icons, Segoe MDL2 Assets");
                DockPanel.SetDock(close,Dock.Right);head.Children.Add(close);
                head.Children.Add(text(heading,21,look.Ink,true));
                column.Children.Add(head);
            }
            double inner=look.Width-2*look.Padding-3;
            switch(name){
                case "start":{
                    var search=new Border{Height=36,CornerRadius=new CornerRadius(Math.Min(12,look.Radius)),Background=soft,BorderBrush=look.Border,BorderThickness=new Thickness(1),
                        Padding=new Thickness(12,0,12,0),Margin=new Thickness(0,0,0,14),Child=text("Search apps and files",14,look.Muted,false)};
                    column.Children.Add(search);
                    column.Children.Add(text("Pinned",14,look.Ink,true));
                    int columns=look.Columns;
                    var grid=new WrapPanel{Margin=new Thickness(0,8,0,12)};
                    for(int i=0;i<columns*2;i++){
                        var tile=new StackPanel{Width=Math.Max(40,inner/columns),Margin=new Thickness(0,0,0,10)};
                        tile.Children.Add(block(28,28,7,i%3==0?look.Accent:SurfaceMaterial.Tint(look.Ink,30)));
                        var caption=text("App",11,look.Muted,false);caption.HorizontalAlignment=HorizontalAlignment.Center;caption.Margin=new Thickness(0,4,0,0);
                        tile.Children.Add(caption);
                        grid.Children.Add(tile);
                    }
                    column.Children.Add(grid);
                    column.Children.Add(text("Recent",14,look.Ink,true));
                    for(int i=0;i<3;i++){
                        var row=new DockPanel{Margin=new Thickness(0,8,0,0)};
                        var icon=block(24,24,6,SurfaceMaterial.Tint(look.Ink,30));icon.Margin=new Thickness(0,0,10,0);
                        row.Children.Add(icon);row.Children.Add(text(new[]{"Project notes","Budget 2026","Holiday photos"}[i],13,look.Ink,false));
                        column.Children.Add(row);
                    }
                    var power=text("",14,look.Muted,false);((TextBlock)((Border)power).Child).FontFamily=new FontFamily("Segoe Fluent Icons, Segoe MDL2 Assets");
                    power.HorizontalAlignment=HorizontalAlignment.Right;power.Margin=new Thickness(0,14,0,0);
                    column.Children.Add(power);
                    break;
                }
                case "notifications":
                    foreach(var item in new[]{new[]{"Mail","Lunch on Friday?","9:41"},new[]{"Calendar","Design review in 15 minutes","9:30"},new[]{"Downloads","report.pdf finished downloading","8:02"}}){
                        var card=new Border{CornerRadius=new CornerRadius(Math.Min(12,look.Radius)),Background=soft,Padding=new Thickness(12,10,12,10),Margin=new Thickness(0,0,0,8)};
                        var stack=new StackPanel();
                        var top=new DockPanel();var time=text(item[2],11,look.Muted,false);DockPanel.SetDock(time,Dock.Right);top.Children.Add(time);top.Children.Add(text(item[0],13,look.Ink,true));
                        stack.Children.Add(top);stack.Children.Add(text(item[1],12,look.Muted,false));
                        card.Child=stack;column.Children.Add(card);
                    }
                    break;
                case "volume":case "brightness":{
                    var row=new DockPanel();
                    var glyph=text(name=="volume"?"":"",18,look.Ink,false);((TextBlock)((Border)glyph).Child).FontFamily=new FontFamily("Segoe Fluent Icons, Segoe MDL2 Assets");
                    glyph.Margin=new Thickness(0,0,12,0);row.Children.Add(glyph);
                    var value=text("64%",13,look.Muted,false);value.Margin=new Thickness(12,0,0,0);DockPanel.SetDock(value,Dock.Right);row.Children.Add(value);
                    row.Children.Add(Meter(look,6,.64));
                    column.Children.Add(row);
                    break;
                }
                case "tray":{
                    var grid=new WrapPanel{Width=Math.Max(120,inner)};
                    for(int i=0;i<8;i++){var icon=block(20,20,5,i%4==0?look.Accent:SurfaceMaterial.Tint(look.Ink,40));icon.Margin=new Thickness(7);grid.Children.Add(icon);}
                    column.Children.Add(grid);
                    break;
                }
                default:{
                    var grid=new System.Windows.Controls.Primitives.UniformGrid{Columns=3,Margin=new Thickness(0,0,0,12)};
                    foreach(var item in new[]{"Wi-Fi","Bluetooth","Airplane","Microphone","Focus","Saver"}){
                        bool on=item=="Wi-Fi" || item=="Bluetooth";
                        var tile=new Border{CornerRadius=new CornerRadius(Math.Min(10,look.Radius)),Background=on?look.Accent:soft,Padding=new Thickness(8,10,8,10),Margin=new Thickness(0,0,6,6),
                            Child=text(item,12,on?Palette.InkOn(AccentHex(look.Accent)):look.Ink,false)};
                        grid.Children.Add(tile);
                    }
                    column.Children.Add(grid);
                    column.Children.Add(Meter(look,6,.5));
                    break;
                }
            }
            var frame=new Border{Width=look.Width,Background=SurfaceMaterial.Tint(look.Surface,look.Opacity),BorderBrush=SurfaceMaterial.Tint(look.Border,look.Opacity),
                BorderThickness=new Thickness(1.5),Padding=new Thickness(look.Padding),CornerRadius=new CornerRadius(look.Radius),Child=column,Tag=PanelFrameTag};
            AutomationProperties.SetName(frame,heading+" panel preview");
            var panel=new Grid{Width=look.Width};
            if(look.Blur){
                // The wallpaper behind the panel, blurred and clipped to its corners.
                var frosted=new Border{Background=wallpaper,Effect=new BlurEffect{Radius=28,KernelType=KernelType.Gaussian}};
                var holder=new Grid{Children={frosted}};
                panel.SizeChanged+=delegate{holder.Clip=new RectangleGeometry(new Rect(0,0,panel.ActualWidth,panel.ActualHeight),look.Radius,look.Radius);};
                panel.Children.Add(holder);
            }
            panel.Children.Add(frame);
            var scene=new Border{Background=wallpaper,Padding=new Thickness(margin*1.6,margin,margin*1.6,margin),Child=panel,Tag=PanelPreviewTag,ClipToBounds=true};
            AutomationProperties.SetName(scene,heading+" panel preview");
            return scene;
        }
        static string AccentHex(Brush brush)
        {
            var solid=brush as SolidColorBrush;
            var c=solid==null?Colors.Gray:solid.Color;
            return String.Format(CultureInfo.InvariantCulture,"#{0:X2}{1:X2}{2:X2}",c.R,c.G,c.B);
        }
        static FrameworkElement Meter(PanelLook look,double thickness,double value)
        {
            var track=new Grid{Height=Math.Max(14,thickness+8),VerticalAlignment=VerticalAlignment.Center};
            track.ColumnDefinitions.Add(new ColumnDefinition{Width=new GridLength(value,GridUnitType.Star)});
            track.ColumnDefinitions.Add(new ColumnDefinition{Width=new GridLength(1-value,GridUnitType.Star)});
            var rail=new Border{Height=thickness,CornerRadius=new CornerRadius(thickness/2),Background=SurfaceMaterial.Tint(look.Ink,25)};
            Grid.SetColumnSpan(rail,2);track.Children.Add(rail);
            var fill=new Border{Height=thickness,CornerRadius=new CornerRadius(thickness/2),Background=look.Accent};
            track.Children.Add(fill);
            return track;
        }

        // ---------------------------------------------------------------- Performance labels
        internal void LoadPerformanceSnapshot(string file)
        {
            var snapshot=new System.Web.Script.Serialization.JavaScriptSerializer().DeserializeObject(System.IO.File.ReadAllText(file)) as Json;
            if(snapshot!=null && snapshot.ContainsKey("widgets")){performance=snapshot;Refresh();}
        }
        // The runtime's measurements for one widget, if the last snapshot has them.
        Json Measurement(string id)
        {
            if(performance==null || !Format.B(performance,"running",true))return null;
            var data=performance.ContainsKey("widgets")?performance["widgets"] as IList:null;
            if(data==null)return null;
            return data.OfType<Json>().FirstOrDefault(item=>Format.S(item,"id")==id);
        }
        internal static string CostText(Json item,bool compact)
        {
            if(!Format.B(item,"visible",false))return "Asleep";
            string redraws=Value(item,"redraws"),samples=Value(item,"samples");
            if(compact)return redraws+" · "+samples;
            return redraws+(redraws=="1"?" redraw":" redraws")+" · "+samples+(samples=="1"?" sample":" samples");
        }
        static string CostDetail(Json item)
        {
            string text=CostText(item,false);
            if(Format.N(item,"intervalMs",0)>0)text+=" · every "+(Format.N(item,"intervalMs",0)>=1000?(Format.N(item,"intervalMs",0)/1000.0).ToString("0.#",CultureInfo.CurrentCulture)+" s":Value(item,"intervalMs")+" ms");
            if(Format.S(item,"causes").Length>0)text+=" · "+Format.S(item,"causes");
            return text;
        }
        // Badges beside each preview widget: redraws · samples. Bar items are small, so their badge
        // sits outside the bar, toward the screen centre; desktop cards carry theirs inside.
        // Labels that would overlap step away from the edge.
        void DrawCostBadges(Canvas canvas,double width,double height)
        {
            if(mode!="performance" || performance==null)return;
            var taken=new List<Rect>();
            foreach(var w in Format.Each(layout)){
                string id=Format.S(w,"id");Rect rect;
                if(!bounds.TryGetValue(id,out rect))continue;
                var item=Measurement(id);if(item==null)continue;
                string surface=Format.S(w,"surface");bool bar=Format.IsBar(surface);
                string edge=bar?Format.Edge(layout,surface):"";
                var caption=new TextBlock{Text=CostText(item,bar),Foreground=Brush("#F2F2F2"),TextTrimming=TextTrimming.None};
                var badge=new Border{Child=caption,Background=Brush("#161616"),BorderBrush=Brush("#8A8A8A"),BorderThickness=new Thickness(1),
                    CornerRadius=new CornerRadius(5),Padding=new Thickness(4,0,4,1),IsHitTestVisible=false,Tag=CostBadgeTag+id,Opacity=.94};
                TextElement.SetFontSize(badge,10);
                string full=Format.Label(Format.S(w,"type"))+": "+CostDetail(item);
                badge.ToolTip=full;AutomationProperties.SetName(badge,full);
                var free=new Size(Double.PositiveInfinity,Double.PositiveInfinity);
                badge.Measure(free);
                // A card narrower than its label gets the short form too.
                if(!bar && badge.DesiredSize.Width>rect.Width-6){caption.Text=CostText(item,true);badge.Measure(free);}
                var size=badge.DesiredSize;
                double x=rect.Left,y=rect.Top+2;
                // Labels that would cover another step away from the edge: (dx,dy) is that direction.
                double dx=0,dy=1;
                // Cards keep their label in the lower right corner, clear of titles and clock faces.
                if(!bar){x=rect.Right-size.Width-3;y=rect.Bottom-size.Height-3;dy=-1;}
                else if(edge=="top"){x=rect.Left+(rect.Width-size.Width)/2;y=rect.Bottom+2;}
                else if(edge=="bottom"){x=rect.Left+(rect.Width-size.Width)/2;y=rect.Top-size.Height-2;dy=-1;}
                else if(edge=="left"){x=rect.Right+2;y=rect.Top+(rect.Height-size.Height)/2;dx=1;dy=0;}
                else if(edge=="right"){x=rect.Left-size.Width-2;y=rect.Top+(rect.Height-size.Height)/2;dx=-1;dy=0;}
                for(int attempt=0;attempt<8;attempt++){
                    var at=new Rect(Math.Max(0,Math.Min(width-size.Width,x)),Math.Max(0,Math.Min(height-size.Height,y)),size.Width,size.Height);
                    if(!taken.Any(r=>r.IntersectsWith(at)))break;
                    x+=dx*(size.Width+2);y+=dy*(size.Height+1);
                }
                x=Math.Max(0,Math.Min(width-size.Width,x));y=Math.Max(0,Math.Min(height-size.Height,y));
                taken.Add(new Rect(x,y,size.Width,size.Height));
                Canvas.SetLeft(badge,x);Canvas.SetTop(badge,y);Panel.SetZIndex(badge,2);
                canvas.Children.Add(badge);
            }
        }
        // The detail card title in Performance adds the shown widget's measurements.
        void AppendCost(TextBlock title,Json item)
        {
            if(mode!="performance" || item==null)return;
            var measured=Measurement(Format.S(item,"id"));
            title.Text+=measured==null?" · Not measured yet":" · "+CostDetail(measured);
        }
    }
}
