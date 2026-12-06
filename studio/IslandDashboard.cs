using System;
using System.Collections;
using System.Collections.Generic;
using System.Globalization;
using System.Linq;
using System.Windows;
using System.Windows.Automation;
using System.Windows.Controls;
using System.Windows.Controls.Primitives;
using System.Windows.Input;
using System.Windows.Media;
using Json=System.Collections.Generic.Dictionary<string,object>;

// Shared by Studio (settings page and static preview) and Panels.exe (the live island).
namespace DesktopStudio
{
    // The island's hover dashboard, stored beside the other island switches:
    //   "dynamicIsland": {"expandOnHover": true,
    //     "dashboard": {"zone": "pill"|"radius", "radius": 48, "openDelay": 150, "closeDelay": 300,
    //                   "size": "compact"|"medium"|"large",
    //                   "sections": [{"id": "media", "show": true}, ...]}}
    // Sections are listed in the order they are shown; ids missing from the list are appended with
    // their default visibility, so a profile written before a section existed keeps working.
    internal static class IslandDashboardSettings
    {
        internal static readonly string[] Ids={"media","clock","toggles","system","notifications","storage"};
        internal static readonly string[] Labels={"Media","Clock and calendar","Quick toggles","System","Notifications","Storage"};
        static readonly bool[] ShownByDefault={true,true,true,true,false,false};
        internal static readonly string[] Sizes={"compact","medium","large"};
        internal static readonly string[] SizeLabels={"Compact","Medium","Large"};
        internal const int DefaultReach=48,DefaultOpenDelay=150,DefaultCloseDelay=300,MaxReach=400,MaxOpenDelay=2000,MaxCloseDelay=5000;

        internal sealed class Choice
        {
            internal bool Enabled,Radius;
            internal int Reach,OpenDelay,CloseDelay;
            internal string Size;
            internal List<KeyValuePair<string,bool>> Sections;
            internal List<string> Visible{get{return Sections.Where(s=>s.Value).Select(s=>s.Key).ToList();}}
        }

        internal static string Label(string id){int i=Array.IndexOf(Ids,id);return i<0?id:Labels[i];}
        internal static Json Island(Json layout,bool create=false){return PanelPreferences.Child(layout,"dynamicIsland",create);}
        internal static Json Options(Json layout,bool create=false){return PanelPreferences.Child(Island(layout,create),"dashboard",create);}

        static bool Number(object v,out double d)
        {
            d=0;
            if(v is int || v is long || v is double || v is decimal || v is float){d=Convert.ToDouble(v,CultureInfo.InvariantCulture);return !Double.IsNaN(d);}
            return false;
        }
        static int Int(Json o,string key,int fallback,int min,int max)
        {
            object v;double d;
            if(!o.TryGetValue(key,out v) || !Number(v,out d))return fallback;
            return (int)Math.Max(min,Math.Min(max,Math.Round(d)));
        }
        static string Text(Json o,string key,string fallback)
        {
            object v;return o.TryGetValue(key,out v) && v is string?(string)v:fallback;
        }

        internal static Choice Read(Json layout)
        {
            var o=Options(layout);
            object v;var island=Island(layout);
            string size=Text(o,"size","medium");if(Array.IndexOf(Sizes,size)<0)size="medium";
            return new Choice{
                Enabled=island.TryGetValue("expandOnHover",out v) && v is bool && (bool)v,
                Radius=Text(o,"zone","pill")=="radius",
                Reach=Int(o,"radius",DefaultReach,0,MaxReach),
                OpenDelay=Int(o,"openDelay",DefaultOpenDelay,0,MaxOpenDelay),
                CloseDelay=Int(o,"closeDelay",DefaultCloseDelay,0,MaxCloseDelay),
                Size=size,Sections=Sections(layout)};
        }

        internal static List<KeyValuePair<string,bool>> Sections(Json layout)
        {
            var list=new List<KeyValuePair<string,bool>>();
            var seen=new HashSet<string>();
            object raw;
            if(Options(layout).TryGetValue("sections",out raw) && raw is IEnumerable && !(raw is string))
                foreach(var item in (IEnumerable)raw){
                    var entry=item as Json;object id,show;
                    if(entry==null || !entry.TryGetValue("id",out id))continue;
                    var name=id as string;
                    if(name==null || Array.IndexOf(Ids,name)<0 || !seen.Add(name))continue;
                    list.Add(new KeyValuePair<string,bool>(name,!entry.TryGetValue("show",out show) || !(show is bool) || (bool)show));
                }
            for(int i=0;i<Ids.Length;i++)
                if(!seen.Contains(Ids[i]))list.Add(new KeyValuePair<string,bool>(Ids[i],ShownByDefault[i]));
            return list;
        }

        internal static void StoreSections(Json layout,IList<KeyValuePair<string,bool>> sections)
        {
            var array=new ArrayList();
            foreach(var s in sections)array.Add(new Json{{"id",s.Key},{"show",s.Value}});
            Options(layout,true)["sections"]=array;
        }

        // Moves a section one place earlier (-1) or later (+1). Returns false at either end.
        internal static bool Move(Json layout,string id,int delta)
        {
            var list=Sections(layout);
            int from=list.FindIndex(s=>s.Key==id),to=from+delta;
            if(from<0 || to<0 || to>=list.Count)return false;
            var item=list[from];list.RemoveAt(from);list.Insert(to,item);
            StoreSections(layout,list);return true;
        }

        internal static void Show(Json layout,string id,bool show)
        {
            var list=Sections(layout);
            int at=list.FindIndex(s=>s.Key==id);
            if(at<0)return;
            list[at]=new KeyValuePair<string,bool>(id,show);
            StoreSections(layout,list);
        }

        internal static void Set(Json layout,string key,object value){Options(layout,true)[key]=value;}

        internal static void Validate(Json island)
        {
            object raw,v;double d;
            if(!island.TryGetValue("dashboard",out raw))return;
            var o=raw as Json;
            if(o==null)throw new FormatException("The island dashboard settings must be an object.");
            if(o.TryGetValue("zone",out v) && !(v is string && ((string)v=="pill" || (string)v=="radius")))
                throw new FormatException("The island hover zone must be \"pill\" or \"radius\".");
            if(o.TryGetValue("size",out v) && !(v is string && Array.IndexOf(Sizes,(string)v)>=0))
                throw new FormatException("The island dashboard size must be compact, medium or large.");
            foreach(var range in new[]{new object[]{"radius",MaxReach},new object[]{"openDelay",MaxOpenDelay},new object[]{"closeDelay",MaxCloseDelay}}){
                string key=(string)range[0];int max=(int)range[1];
                if(o.TryGetValue(key,out v) && (!Number(v,out d) || d<0 || d>max || d!=Math.Floor(d)))
                    throw new FormatException("The island dashboard "+key+" must be a whole number from 0 to "+max+".");
            }
            if(!o.TryGetValue("sections",out v))return;
            if(!(v is IEnumerable) || v is string || v is Json)throw new FormatException("The island dashboard sections must be a list.");
            var seen=new HashSet<string>();
            foreach(var item in (IEnumerable)v){
                var entry=item as Json;object id,show;
                if(entry==null || !entry.TryGetValue("id",out id) || !(id is string) || Array.IndexOf(Ids,(string)id)<0)
                    throw new FormatException("Each island dashboard section needs a known id.");
                if(!seen.Add((string)id))throw new FormatException("The island dashboard lists "+id+" twice.");
                if(entry.TryGetValue("show",out show) && !(show is bool))throw new FormatException("The island dashboard section show setting must be true or false.");
            }
        }

        // Column width (DIP), the most columns, and the tallest the panel may grow.
        internal static void Metrics(string size,out double column,out int columns,out double maxHeight)
        {
            if(size=="compact"){column=212;columns=2;maxHeight=360;}
            else if(size=="large"){column=268;columns=3;maxHeight=540;}
            else {column=268;columns=2;maxHeight=480;}
        }
        internal static double PanelRadius(double baseRadius){return Math.Min(34,baseRadius+6);}
    }

    // One snapshot of what the dashboard shows. NaN meters and empty lists mean "not available".
    internal sealed class IslandDashboardData
    {
        internal bool HasMedia,Playing;
        internal string Title,Artist,Source;
        internal double Position=-1,Duration=-1;
        internal ImageSource Art;
        internal DateTime Now=DateTime.Now;
        internal sealed class Tile{internal string Id,Name,Glyph,State;internal bool On,Action,Available=true;}
        internal readonly List<Tile> Toggles=new List<Tile>();
        internal double Cpu=Double.NaN,Ram=Double.NaN,Gpu=Double.NaN,Battery=Double.NaN;
        internal bool Charging;
        internal sealed class Note{internal string App,Title,Body;internal DateTimeOffset When;}
        internal readonly List<Note> Notes=new List<Note>();
        internal string NotesProblem;
        internal sealed class Drive{internal string Name;internal double Used,Total;}
        internal readonly List<Drive> Drives=new List<Drive>();

        internal static IslandDashboardData Sample(DateTime now)
        {
            var d=new IslandDashboardData{HasMedia=true,Playing=true,Title="Midnight City",Artist="M83",Source="Spotify",
                Position=146,Duration=243,Now=now,Cpu=.23,Ram=.58,Gpu=.12,Battery=.81,Charging=true};
            d.Toggles.Add(new Tile{Id="wifi",Name="Wi-Fi",Glyph="",On=true,State="Home"});
            d.Toggles.Add(new Tile{Id="bluetooth",Name="Bluetooth",Glyph="",On=true,State="Headphones"});
            d.Toggles.Add(new Tile{Id="dnd",Name="Focus",Glyph="",Action=true,State="Do not disturb"});
            d.Toggles.Add(new Tile{Id="vpn",Name="VPN",Glyph="",On=false,State="Off"});
            d.Notes.Add(new Note{App="Calendar",Title="Design review",Body="Starts in 5 minutes · Studio 2",When=new DateTimeOffset(now.AddMinutes(-2))});
            d.Notes.Add(new Note{App="Mail",Title="Weekly report",Body="The numbers are in. Have a look before Monday.",When=new DateTimeOffset(now.AddMinutes(-26))});
            d.Drives.Add(new Drive{Name="Windows (C:)",Used=312e9,Total=476e9});
            // Stand-in artwork: a dusk gradient, like a typical album cover.
            var cover=new DrawingGroup();
            using(var dc=cover.Open()){
                dc.DrawRectangle(new LinearGradientBrush(Color.FromRgb(0x2B,0x1E,0x5C),Color.FromRgb(0xE0,0x5D,0x7B),new Point(0,0),new Point(1,1)),null,new Rect(0,0,100,100));
                dc.DrawEllipse(new RadialGradientBrush(Color.FromArgb(0xD0,0xFF,0xC8,0x7A),Color.FromArgb(0,0xFF,0xC8,0x7A)),null,new Point(64,62),34,34);
                dc.DrawRectangle(new SolidColorBrush(Color.FromArgb(0x66,0x10,0x0C,0x24)),null,new Rect(0,70,100,30));
            }
            cover.Freeze();
            var image=new DrawingImage(cover);image.Freeze();d.Art=image;
            d.Drives.Add(new Drive{Name="Data (D:)",Used=1.21e12,Total=1.82e12});
            return d;
        }
    }

    // The expanded island: cards laid out in columns (each section goes to the shortest column, in
    // the user's order). Built from real controls so media keys and toggles can be clicked; the
    // island window draws the shape behind it and clips it while the shape morphs.
    internal sealed class IslandDashboardView : Grid
    {
        internal const double Pad=14,Gap=10;
        static readonly FontFamily Icons=new FontFamily("Segoe Fluent Icons, Segoe MDL2 Assets");
        readonly Brush ink,muted,accent,onAccent,card,track,hover,press;
        readonly FontFamily font;
        readonly double cardRadius,column,maxHeight;
        readonly List<FrameworkElement> cards=new List<FrameworkElement>();
        readonly List<StackPanel> stacks=new List<StackPanel>();
        readonly Dictionary<string,FrameworkElement> sections=new Dictionary<string,FrameworkElement>();
        internal Action<string> Command;
        internal double PanelWidth{get;private set;}
        internal double PanelHeight{get;private set;}
        internal double MaxPanelHeight{get{return maxHeight;}}
        internal IList<string> Order{get;private set;}
        internal IEnumerable<FrameworkElement> Cards{get{return cards;}}

        // Media
        Border art;TextBlock artGlyph,mediaTitle,mediaArtist,mediaSource,elapsed,remaining,playGlyph;
        Border progressFill;Grid progressTrack;Button play;
        double progress;
        // Clock
        TextBlock time,date,monthCaption;UniformGrid month;DateTime monthShown;
        // Toggles
        sealed class TileParts{internal Button Button;internal TextBlock Glyph,Name,State;}
        readonly Dictionary<string,TileParts> tiles=new Dictionary<string,TileParts>();
        UniformGrid tileGrid;
        // System
        readonly Dictionary<string,Meter> meters=new Dictionary<string,Meter>();
        UniformGrid meterGrid;
        // Notifications, storage
        StackPanel notes,drives;
        string notesKey,drivesKey,tilesKey;

        internal IslandDashboardView(Json layout,IList<string> order,string size,string barFill=null)
        {
            var theme=PanelPreferences.Child(layout,"theme");
            bool hc=SystemParameters.HighContrast;
            Color text=Pick(theme,"text","#F2F2F2"),soft=Pick(theme,"muted","#BABABA"),tint=Pick(theme,"accent","#CECECE");
            ink=hc?SystemColors.WindowTextBrush:Frozen(text);
            muted=hc?SystemColors.GrayTextBrush:Frozen(soft);
            accent=hc?SystemColors.HighlightBrush:Frozen(tint);
            onAccent=hc?SystemColors.HighlightTextBrush:Frozen(Luma(tint)>.55?Color.FromRgb(0x14,0x14,0x14):Color.FromRgb(0xFA,0xFA,0xFA));
            card=hc?Brushes.Transparent:Frozen(Color.FromArgb(0x14,text.R,text.G,text.B));
            track=Frozen(Color.FromArgb(0x38,soft.R,soft.G,soft.B));
            hover=Frozen(Color.FromArgb(0x1E,text.R,text.G,text.B));
            press=Frozen(Color.FromArgb(0x30,text.R,text.G,text.B));
            object v;
            font=new FontFamily((theme.TryGetValue("font",out v)?v as string:null)??"Segoe UI");
            double baseRadius=theme.TryGetValue("radius",out v) && v is int?Math.Max(12,Math.Min(32,(int)v)):22;
            cardRadius=Math.Max(8,IslandDashboardSettings.PanelRadius(baseRadius)-Pad+2);
            int columns;
            IslandDashboardSettings.Metrics(size,out column,out columns,out maxHeight);
            System.Windows.Documents.TextElement.SetFontFamily(this,font);
            System.Windows.Documents.TextElement.SetForeground(this,ink);
            AutomationProperties.SetName(this,"Island dashboard");
            Order=order.Where(id=>Array.IndexOf(IslandDashboardSettings.Ids,id)>=0).Distinct().ToList();
            foreach(var id in Order){
                var element=Build(id);
                var shell=new Border{Background=card,CornerRadius=new CornerRadius(cardRadius),Padding=new Thickness(12,11,12,12),
                    Margin=new Thickness(0,0,0,Gap),Child=element,RenderTransform=new TranslateTransform()};
                if(hc){shell.BorderBrush=ink;shell.BorderThickness=new Thickness(1);}
                AutomationProperties.SetName(shell,IslandDashboardSettings.Label(id));
                shell.Tag=id;sections[id]=shell;cards.Add(shell);
            }
            if(cards.Count==0){
                var empty=Caption("Choose dashboard sections in Desktop Studio › Appearance › Island.",12.5,false,muted);
                empty.TextWrapping=TextWrapping.Wrap;
                var shell=new Border{Background=card,CornerRadius=new CornerRadius(cardRadius),Padding=new Thickness(14),Child=empty,
                    Margin=new Thickness(0,0,0,Gap),RenderTransform=new TranslateTransform()};
                cards.Add(shell);
            }
            int used=Math.Max(1,Math.Min(columns,cards.Count));
            PanelWidth=2*Pad+used*column+(used-1)*Gap;
            Margin=new Thickness(0);
            // Columns: padding, column, gap, column, ..., padding. Cards start one padding below the top.
            ColumnDefinitions.Add(new ColumnDefinition{Width=new GridLength(Pad)});
            for(int i=0;i<used;i++){
                ColumnDefinitions.Add(new ColumnDefinition{Width=new GridLength(column)});
                ColumnDefinitions.Add(new ColumnDefinition{Width=new GridLength(i<used-1?Gap:Pad)});
                var stack=new StackPanel{VerticalAlignment=VerticalAlignment.Top,Margin=new Thickness(0,Pad,0,0)};
                SetColumn(stack,1+2*i);stacks.Add(stack);Children.Add(stack);
            }
            Width=PanelWidth;
            HorizontalAlignment=HorizontalAlignment.Left;VerticalAlignment=VerticalAlignment.Top;
            Background=Brushes.Transparent; // the panel catches the pointer between cards
            Margin=new Thickness(0);
            Reveal(1);
            Update(new IslandDashboardData());
        }

        // While the dashboard is on screen its cards keep their columns, so new content never makes a
        // card jump; the window sets this while open and clears it once collapsed.
        internal bool Settled;
        // Masonry: in order, each card joins the shortest column (measured with the current content).
        void Place()
        {
            foreach(var s in stacks)s.Children.Clear();
            var heights=new double[stacks.Count];
            foreach(var c in cards){
                c.InvalidateMeasure();
                c.Measure(new Size(column,Double.PositiveInfinity));
                int target=0;for(int i=1;i<stacks.Count;i++)if(heights[i]<heights[target]-.5)target=i;
                stacks[target].Children.Add(c);heights[target]+=c.DesiredSize.Height;
            }
        }
        // Re-measures after content changes, so the window can size the shape to it.
        internal void Relayout()
        {
            double tallest=0;
            foreach(var s in stacks){s.Measure(new Size(column,Double.PositiveInfinity));tallest=Math.Max(tallest,s.DesiredSize.Height);}
            // Each column's desired height already includes its top padding and a trailing card gap.
            PanelHeight=Math.Min(maxHeight,Math.Ceiling(Math.Max(2*Pad,tallest-Gap+Pad)));
            Height=PanelHeight;
        }

        static Color Pick(Json theme,string key,string fallback)
        {
            object v;string s=theme.TryGetValue(key,out v)?v as string:null;
            try{return (Color)ColorConverter.ConvertFromString(s??fallback);}
            catch(FormatException){return (Color)ColorConverter.ConvertFromString(fallback);}
        }
        static double Luma(Color c){return (.2126*c.R+.7152*c.G+.0722*c.B)/255;}
        static Brush Frozen(Color c){var b=new SolidColorBrush(c);b.Freeze();return b;}

        TextBlock Caption(string text,double size,bool strong,Brush brush)
        {
            return new TextBlock{Text=text,FontSize=size,FontWeight=strong?FontWeights.SemiBold:FontWeights.Normal,Foreground=brush,
                TextTrimming=TextTrimming.CharacterEllipsis,FontFamily=font};
        }
        TextBlock Glyph(string glyph,double size,Brush brush)
        {
            return new TextBlock{Text=glyph,FontFamily=Icons,FontSize=size,Foreground=brush,HorizontalAlignment=HorizontalAlignment.Center,VerticalAlignment=VerticalAlignment.Center};
        }
        TextBlock Heading(string text)
        {
            var t=Caption(text,11.5,true,muted);t.Margin=new Thickness(0,0,0,8);return t;
        }

        // A flat, rounded button: transparent at rest, tinted on hover and press, with a focus ring.
        Button Flat(object content,string name,string command,CornerRadius corner,Brush rest)
        {
            var face=new FrameworkElementFactory(typeof(Border),"face");
            face.SetValue(Border.CornerRadiusProperty,corner);
            face.SetValue(Border.BackgroundProperty,new TemplateBindingExtension(Control.BackgroundProperty));
            face.SetValue(Border.BorderBrushProperty,new TemplateBindingExtension(Control.BorderBrushProperty));
            face.SetValue(Border.BorderThicknessProperty,new TemplateBindingExtension(Control.BorderThicknessProperty));
            face.SetValue(Border.PaddingProperty,new TemplateBindingExtension(Control.PaddingProperty));
            var overlay=new FrameworkElementFactory(typeof(Border),"tint");
            overlay.SetValue(Border.CornerRadiusProperty,corner);
            overlay.SetValue(Border.MarginProperty,new Thickness(-1));
            var presenter=new FrameworkElementFactory(typeof(ContentPresenter));
            presenter.SetValue(ContentPresenter.HorizontalAlignmentProperty,new TemplateBindingExtension(Control.HorizontalContentAlignmentProperty));
            presenter.SetValue(ContentPresenter.VerticalAlignmentProperty,new TemplateBindingExtension(Control.VerticalContentAlignmentProperty));
            var root=new FrameworkElementFactory(typeof(Grid));
            face.AppendChild(presenter);
            root.AppendChild(face);root.AppendChild(overlay);
            overlay.SetValue(UIElement.IsHitTestVisibleProperty,false);
            var template=new ControlTemplate(typeof(Button)){VisualTree=root};
            var over=new Trigger{Property=UIElement.IsMouseOverProperty,Value=true};
            over.Setters.Add(new Setter(Border.BackgroundProperty,hover,"tint"));
            var down=new Trigger{Property=ButtonBase.IsPressedProperty,Value=true};
            down.Setters.Add(new Setter(Border.BackgroundProperty,press,"tint"));
            var focus=new Trigger{Property=UIElement.IsKeyboardFocusedProperty,Value=true};
            focus.Setters.Add(new Setter(Border.BorderBrushProperty,ink,"tint"));
            focus.Setters.Add(new Setter(Border.BorderThicknessProperty,new Thickness(2),"tint"));
            template.Triggers.Add(over);template.Triggers.Add(down);template.Triggers.Add(focus);
            var b=new Button{Template=template,Content=content,Background=rest??Brushes.Transparent,BorderThickness=new Thickness(0),
                Padding=new Thickness(0),Cursor=Cursors.Hand,FocusVisualStyle=null,ToolTip=name,
                HorizontalContentAlignment=HorizontalAlignment.Center,VerticalContentAlignment=VerticalAlignment.Center};
            AutomationProperties.SetName(b,name);
            b.Click+=delegate{if(Command!=null)Command(command);};
            return b;
        }

        FrameworkElement Build(string id)
        {
            switch(id){
                case "media":return BuildMedia();
                case "clock":return BuildClock();
                case "toggles":return BuildToggles();
                case "system":return BuildSystem();
                case "notifications":return BuildNotes();
                default:return BuildDrives();
            }
        }

        FrameworkElement BuildMedia()
        {
            var panel=new StackPanel();
            var head=new DockPanel();
            double size=column<240?52:60;
            artGlyph=Glyph("",22,muted);
            art=new Border{Width=size,Height=size,CornerRadius=new CornerRadius(Math.Max(6,cardRadius-4)),Background=track,
                Child=artGlyph,Margin=new Thickness(0,0,12,0),ClipToBounds=true};
            AutomationProperties.SetName(art,"Album art");
            DockPanel.SetDock(art,Dock.Left);head.Children.Add(art);
            var words=new StackPanel{VerticalAlignment=VerticalAlignment.Center};
            mediaSource=Caption("",11,false,muted);
            mediaTitle=Caption("",14.5,true,ink);mediaTitle.Margin=new Thickness(0,1,0,1);
            mediaArtist=Caption("",12.5,false,muted);
            words.Children.Add(mediaSource);words.Children.Add(mediaTitle);words.Children.Add(mediaArtist);
            head.Children.Add(words);
            panel.Children.Add(head);
            progressTrack=new Grid{Height=4,Margin=new Thickness(0,12,0,4)};
            progressTrack.Children.Add(new Border{Background=track,CornerRadius=new CornerRadius(2)});
            progressFill=new Border{Background=accent,CornerRadius=new CornerRadius(2),HorizontalAlignment=HorizontalAlignment.Left,Width=0};
            progressTrack.Children.Add(progressFill);
            progressTrack.SizeChanged+=delegate{PaintProgress();};
            AutomationProperties.SetName(progressTrack,"Playback position");
            panel.Children.Add(progressTrack);
            var times=new DockPanel();
            elapsed=Caption("",11,false,muted);remaining=Caption("",11,false,muted);
            DockPanel.SetDock(remaining,Dock.Right);times.Children.Add(remaining);times.Children.Add(elapsed);
            panel.Children.Add(times);
            var keys=new StackPanel{Orientation=Orientation.Horizontal,HorizontalAlignment=HorizontalAlignment.Center,Margin=new Thickness(0,4,0,0)};
            var previous=Flat(Glyph("",15,ink),"Previous track","media:previous",new CornerRadius(18),null);
            previous.Width=previous.Height=36;
            playGlyph=Glyph("",16,onAccent);
            play=Flat(playGlyph,"Pause","media:playpause",new CornerRadius(20),accent);
            play.Width=play.Height=40;play.Margin=new Thickness(14,0,14,0);
            var next=Flat(Glyph("",15,ink),"Next track","media:next",new CornerRadius(18),null);
            next.Width=next.Height=36;
            keys.Children.Add(previous);keys.Children.Add(play);keys.Children.Add(next);
            panel.Children.Add(keys);
            return panel;
        }

        FrameworkElement BuildClock()
        {
            var panel=new StackPanel();
            time=Caption("",30,true,ink);time.Margin=new Thickness(0,-4,0,0);
            date=Caption("",12.5,false,muted);date.Margin=new Thickness(0,0,0,10);
            AutomationProperties.SetLiveSetting(time,AutomationLiveSetting.Off);
            panel.Children.Add(time);panel.Children.Add(date);
            monthCaption=Caption("",12,true,ink);monthCaption.Margin=new Thickness(2,0,0,6);
            panel.Children.Add(monthCaption);
            month=new UniformGrid{Columns=7};
            AutomationProperties.SetName(month,"Calendar");
            panel.Children.Add(month);
            return panel;
        }

        void FillMonth(DateTime now)
        {
            if(monthShown.Year==now.Year && monthShown.Month==now.Month && monthShown.Day==now.Day && month.Children.Count>0)return;
            monthShown=now.Date;month.Children.Clear();
            var culture=CultureInfo.CurrentCulture;
            var first=(int)culture.DateTimeFormat.FirstDayOfWeek;
            monthCaption.Text=now.ToString("MMMM yyyy",culture);
            for(int i=0;i<7;i++){
                var day=(DayOfWeek)((first+i)%7);
                var name=culture.DateTimeFormat.GetShortestDayName(day);
                var t=Caption(name.Length>2?name.Substring(0,2):name,10.5,true,muted);
                t.HorizontalAlignment=HorizontalAlignment.Center;t.Margin=new Thickness(0,0,0,3);
                month.Children.Add(t);
            }
            var start=new DateTime(now.Year,now.Month,1);
            int lead=((int)start.DayOfWeek-first+7)%7;
            int days=DateTime.DaysInMonth(now.Year,now.Month);
            int cells=(int)Math.Ceiling((lead+days)/7.0)*7;
            double cell=Math.Min(22,Math.Floor((column-24)/7)-2);
            for(int i=0;i<cells;i++){
                int day=i-lead+1;
                var holder=new Border{Height=cell,Width=cell,CornerRadius=new CornerRadius(cell/2),HorizontalAlignment=HorizontalAlignment.Center,Margin=new Thickness(0,.5,0,.5)};
                if(day>=1 && day<=days){
                    bool today=day==now.Day;
                    var t=Caption(day.ToString(culture),11.5,today,today?onAccent:ink);
                    t.HorizontalAlignment=HorizontalAlignment.Center;t.VerticalAlignment=VerticalAlignment.Center;
                    var weekend=new DateTime(now.Year,now.Month,day).DayOfWeek;
                    if(!today && (weekend==DayOfWeek.Saturday || weekend==DayOfWeek.Sunday))t.Foreground=muted;
                    holder.Child=t;
                    if(today){holder.Background=accent;AutomationProperties.SetName(holder,"Today, "+now.ToString("D",culture));}
                }
                month.Children.Add(holder);
            }
        }

        FrameworkElement BuildToggles()
        {
            var panel=new StackPanel();
            tileGrid=new UniformGrid{Columns=2,Margin=new Thickness(-3)};
            panel.Children.Add(tileGrid);
            return panel;
        }

        void FillTiles(List<IslandDashboardData.Tile> list)
        {
            string key=String.Join("|",list.Where(t=>t.Available).Select(t=>t.Id).ToArray());
            if(key!=tilesKey){
                tilesKey=key;tileGrid.Children.Clear();tiles.Clear();
                foreach(var t in list.Where(t=>t.Available)){
                    var parts=new TileParts();
                    parts.Glyph=Glyph(t.Glyph,15,ink);parts.Glyph.Margin=new Thickness(0,0,9,0);
                    parts.Name=Caption(t.Name,12.5,true,ink);
                    parts.State=Caption("",11,false,muted);
                    var words=new StackPanel{VerticalAlignment=VerticalAlignment.Center};
                    words.Children.Add(parts.Name);words.Children.Add(parts.State);
                    var content=new DockPanel{LastChildFill=true};
                    DockPanel.SetDock(parts.Glyph,Dock.Left);content.Children.Add(parts.Glyph);content.Children.Add(words);
                    parts.Button=Flat(content,t.Name,"toggle:"+t.Id,new CornerRadius(Math.Max(6,cardRadius-4)),track);
                    parts.Button.HorizontalContentAlignment=HorizontalAlignment.Stretch;
                    parts.Button.Padding=new Thickness(10,7,8,7);parts.Button.Margin=new Thickness(3);parts.Button.MinHeight=46;
                    tiles[t.Id]=parts;tileGrid.Children.Add(parts.Button);
                }
            }
            foreach(var t in list){
                TileParts parts;if(!tiles.TryGetValue(t.Id,out parts))continue;
                bool on=t.On && !t.Action;
                parts.Button.Background=on?accent:track;
                parts.Glyph.Foreground=parts.Name.Foreground=on?onAccent:ink;
                parts.State.Foreground=on?onAccent:muted;parts.State.Opacity=on?.85:1;
                parts.State.Text=t.State??(t.Action?"":on?"On":"Off");
                parts.Button.ToolTip=t.Name+(String.IsNullOrEmpty(parts.State.Text)?"":": "+parts.State.Text);
                if(!t.Action)AutomationProperties.SetItemStatus(parts.Button,on?"On":"Off");
                AutomationProperties.SetHelpText(parts.Button,parts.State.Text);
            }
        }

        FrameworkElement BuildSystem()
        {
            var panel=new StackPanel();
            panel.Children.Add(Heading("System"));
            meterGrid=new UniformGrid{Rows=1};
            foreach(var m in new[]{new[]{"cpu","CPU"},new[]{"ram","Memory"},new[]{"gpu","GPU"},new[]{"battery","Battery"}}){
                var meter=new Meter(m[1],accent,track,ink,muted,font,column<240?40:46);
                meters[m[0]]=meter;meterGrid.Children.Add(meter);
            }
            panel.Children.Add(meterGrid);
            return panel;
        }

        FrameworkElement BuildNotes()
        {
            var panel=new StackPanel();
            panel.Children.Add(Heading("Notifications"));
            notes=new StackPanel();panel.Children.Add(notes);
            return panel;
        }

        FrameworkElement BuildDrives()
        {
            var panel=new StackPanel();
            panel.Children.Add(Heading("Storage"));
            drives=new StackPanel();panel.Children.Add(drives);
            return panel;
        }

        static string Clock(double seconds)
        {
            if(seconds<0 || Double.IsNaN(seconds))return "";
            var t=TimeSpan.FromSeconds(Math.Floor(seconds));
            return t.TotalHours>=1?((int)t.TotalHours)+":"+t.Minutes.ToString("00")+":"+t.Seconds.ToString("00"):t.Minutes+":"+t.Seconds.ToString("00");
        }
        static string Ago(DateTimeOffset when,DateTime now)
        {
            if(when==DateTimeOffset.MinValue)return "";
            var span=new DateTimeOffset(now)-when;
            if(span.TotalMinutes<1)return "now";
            if(span.TotalHours<1)return (int)span.TotalMinutes+" min";
            if(span.TotalDays<1)return (int)span.TotalHours+" h";
            return when.LocalDateTime.ToString("d",CultureInfo.CurrentCulture);
        }
        static string Bytes(double b)
        {
            if(b>=1e12)return (b/1e12).ToString(b>=1e13?"0":"0.0",CultureInfo.CurrentCulture)+" TB";
            return Math.Round(b/1e9).ToString(CultureInfo.CurrentCulture)+" GB";
        }

        void PaintProgress()
        {
            if(progressTrack==null)return;
            progressFill.Width=Math.Max(0,Math.Min(1,progress))*Math.Max(0,progressTrack.ActualWidth>0?progressTrack.ActualWidth:column-24);
        }

        internal void Update(IslandDashboardData d)
        {
            if(art!=null){
                mediaSource.Text=d.HasMedia?(d.Source??""):"";
                mediaSource.Visibility=String.IsNullOrEmpty(mediaSource.Text)?Visibility.Collapsed:Visibility.Visible;
                mediaTitle.Text=d.HasMedia?(String.IsNullOrWhiteSpace(d.Title)?"Unknown title":d.Title):"Nothing playing";
                mediaArtist.Text=d.HasMedia?(d.Artist??""):"Start music or a video to control it here.";
                mediaArtist.TextWrapping=d.HasMedia?TextWrapping.NoWrap:TextWrapping.Wrap;
                if(d.Art!=null){art.Background=new ImageBrush(d.Art){Stretch=Stretch.UniformToFill};art.Child=null;}
                else {art.Background=track;art.Child=artGlyph;}
                bool timed=d.HasMedia && d.Duration>0 && d.Position>=0;
                progress=timed?d.Position/d.Duration:0;PaintProgress();
                progressTrack.Opacity=timed?1:.45;
                elapsed.Text=timed?Clock(d.Position):"";
                remaining.Text=timed?"-"+Clock(Math.Max(0,d.Duration-d.Position)):"";
                AutomationProperties.SetItemStatus(progressTrack,timed?Clock(d.Position)+" of "+Clock(d.Duration):"");
                playGlyph.Text=d.Playing?"":"";
                AutomationProperties.SetName(play,d.Playing?"Pause":"Play");play.ToolTip=d.Playing?"Pause":"Play";
                play.IsEnabled=d.HasMedia;play.Opacity=d.HasMedia?1:.5;
                AutomationProperties.SetName(sections["media"],d.HasMedia?"Media, "+mediaTitle.Text+(String.IsNullOrEmpty(d.Artist)?"":" by "+d.Artist):"Media, nothing playing");
            }
            if(time!=null){
                var culture=CultureInfo.CurrentCulture;
                time.Text=d.Now.ToString(culture.DateTimeFormat.ShortTimePattern,culture);
                date.Text=d.Now.ToString("dddd, "+culture.DateTimeFormat.MonthDayPattern,culture);
                AutomationProperties.SetName(time,time.Text);
                FillMonth(d.Now);
            }
            if(tileGrid!=null)FillTiles(d.Toggles);
            if(meterGrid!=null){
                meters["cpu"].Set(d.Cpu,null);
                meters["ram"].Set(d.Ram,null);
                meters["gpu"].Set(d.Gpu,null);
                meters["battery"].Set(d.Battery,d.Charging?"":null);
                meters["gpu"].Visibility=Double.IsNaN(d.Gpu)?Visibility.Collapsed:Visibility.Visible;
                meters["battery"].Visibility=Double.IsNaN(d.Battery)?Visibility.Collapsed:Visibility.Visible;
            }
            if(notes!=null){
                string key=d.NotesProblem+"|"+String.Join("|",d.Notes.Take(3).Select(n=>n.App+n.Title+n.Body+Ago(n.When,d.Now)).ToArray());
                if(key!=notesKey){
                    notesKey=key;notes.Children.Clear();
                    if(d.Notes.Count==0)
                        notes.Children.Add(Caption(d.NotesProblem??"No recent notifications",12.5,false,muted));
                    foreach(var n in d.Notes.Take(3)){
                        var row=new StackPanel{Margin=new Thickness(0,0,0,notes.Children.Count<2?9:0)};
                        var top=new DockPanel();
                        var when=Caption(Ago(n.When,d.Now),11,false,muted);
                        DockPanel.SetDock(when,Dock.Right);top.Children.Add(when);
                        top.Children.Add(Caption(n.App??"",11,false,muted));
                        row.Children.Add(top);
                        row.Children.Add(Caption(n.Title??"",13,true,ink));
                        if(!String.IsNullOrWhiteSpace(n.Body))row.Children.Add(Caption(n.Body.Replace("\r","").Replace("\n"," · "),12,false,muted));
                        AutomationProperties.SetName(row,(n.App??"")+": "+(n.Title??"")+". "+(n.Body??""));
                        notes.Children.Add(row);
                    }
                }
            }
            if(drives!=null){
                string key=String.Join("|",d.Drives.Take(3).Select(x=>x.Name+Math.Round(x.Used/1e9)+"/"+Math.Round(x.Total/1e9)).ToArray());
                if(key!=drivesKey){
                    drivesKey=key;drives.Children.Clear();
                    if(d.Drives.Count==0)drives.Children.Add(Caption("No drives to show",12.5,false,muted));
                    foreach(var x in d.Drives.Take(3)){
                        double used=x.Total>0?Math.Max(0,Math.Min(1,x.Used/x.Total)):0;
                        var row=new StackPanel{Margin=new Thickness(0,0,0,drives.Children.Count<2?9:0)};
                        var top=new DockPanel();
                        var amount=Caption(Bytes(x.Total-x.Used)+" free",11.5,false,muted);
                        DockPanel.SetDock(amount,Dock.Right);top.Children.Add(amount);
                        top.Children.Add(Caption(x.Name,12.5,true,ink));
                        row.Children.Add(top);
                        var bar=new Grid{Height=5,Margin=new Thickness(0,5,0,0)};
                        bar.ColumnDefinitions.Add(new ColumnDefinition{Width=new GridLength(Math.Max(.001,used),GridUnitType.Star)});
                        bar.ColumnDefinitions.Add(new ColumnDefinition{Width=new GridLength(Math.Max(.001,1-used),GridUnitType.Star)});
                        var whole=new Border{Background=track,CornerRadius=new CornerRadius(2.5)};SetColumnSpan(whole,2);
                        var fill=new Border{Background=used>.9?Frozen(Color.FromRgb(0xE8,0x6A,0x5C)):accent,CornerRadius=new CornerRadius(2.5)};
                        bar.Children.Add(whole);bar.Children.Add(fill);
                        row.Children.Add(bar);
                        AutomationProperties.SetName(row,x.Name+", "+Bytes(x.Total-x.Used)+" free of "+Bytes(x.Total));
                        drives.Children.Add(row);
                    }
                }
            }
            if(!Settled)Place();
            Relayout();
        }

        // Opening: cards fade and rise in, staggered in section order, once the shape is mostly grown.
        // t is the linear time of the open animation (0..1).
        internal void Reveal(double t)
        {
            int n=cards.Count;
            double step=n>1?Math.Min(.07,.3/(n-1)):0;
            for(int i=0;i<n;i++){
                double local=Math.Max(0,Math.Min(1,(t-.25-i*step)/.45));
                double eased=1-Math.Pow(1-local,3);
                cards[i].Opacity=eased;
                ((TranslateTransform)cards[i].RenderTransform).Y=(1-eased)*8;
            }
        }
        // Closing: all cards fade together, ahead of the shape.
        internal void Fade(double alpha)
        {
            foreach(var c in cards){c.Opacity=Math.Max(0,Math.Min(1,alpha));((TranslateTransform)c.RenderTransform).Y=(1-c.Opacity)*-4;}
        }

        // A small ring meter: the arc fills clockwise from the top, the value sits inside.
        internal sealed class Meter : FrameworkElement
        {
            readonly string label;readonly Brush accent,track,ink,muted;readonly Typeface face,strong;
            readonly double ring;
            double value=Double.NaN;string badge;
            internal Meter(string label,Brush accent,Brush track,Brush ink,Brush muted,FontFamily font,double ring)
            {
                this.label=label;this.accent=accent;this.track=track;this.ink=ink;this.muted=muted;this.ring=ring;
                face=new Typeface(font,FontStyles.Normal,FontWeights.Normal,FontStretches.Normal);
                strong=new Typeface(font,FontStyles.Normal,FontWeights.SemiBold,FontStretches.Normal);
                AutomationProperties.SetName(this,label);
            }
            internal double Value{get{return value;}}
            internal void Set(double v,string glyph)
            {
                if((v==value || (Double.IsNaN(v) && Double.IsNaN(value))) && glyph==badge)return;
                value=v;badge=glyph;
                AutomationProperties.SetItemStatus(this,Double.IsNaN(v)?"Not available":Math.Round(v*100)+"%");
                InvalidateVisual();
            }
            protected override Size MeasureOverride(Size available){return new Size(ring+8,ring+20);}
            protected override System.Windows.Automation.Peers.AutomationPeer OnCreateAutomationPeer(){return new AutomationPeerHolder.Peer(this);}
            protected override void OnRender(DrawingContext dc)
            {
                double dpi=VisualTreeHelper.GetDpi(this).PixelsPerDip;
                double cx=ActualWidth/2,r=ring/2-3,cy=r+3,thick=4;
                dc.DrawEllipse(null,new Pen(track,thick),new Point(cx,cy),r,r);
                if(!Double.IsNaN(value) && value>0.004){
                    double a=Math.Min(.9999,value)*2*Math.PI;
                    var g=new StreamGeometry();
                    using(var c=g.Open()){
                        c.BeginFigure(new Point(cx,cy-r),false,false);
                        c.ArcTo(new Point(cx+r*Math.Sin(a),cy-r*Math.Cos(a)),new Size(r,r),0,a>Math.PI,SweepDirection.Clockwise,true,false);
                    }
                    g.Freeze();
                    dc.DrawGeometry(null,new Pen(accent,thick){StartLineCap=PenLineCap.Round,EndLineCap=PenLineCap.Round},g);
                }
                string text=Double.IsNaN(value)?"–":Math.Round(value*100).ToString(CultureInfo.CurrentCulture);
                var number=new FormattedText(text,CultureInfo.CurrentCulture,FlowDirection.LeftToRight,strong,ring<44?11.5:12.5,ink,dpi);
                dc.DrawText(number,new Point(cx-number.Width/2,cy-number.Height/2));
                var caption=new FormattedText(label,CultureInfo.CurrentCulture,FlowDirection.LeftToRight,face,11,muted,dpi){MaxTextWidth=Math.Max(1,ActualWidth),Trimming=TextTrimming.CharacterEllipsis};
                FormattedText bolt=badge==null?null:new FormattedText(badge,CultureInfo.CurrentCulture,FlowDirection.LeftToRight,new Typeface(Icons,FontStyles.Normal,FontWeights.Normal,FontStretches.Normal),10,accent,dpi);
                double span=caption.Width+(bolt==null?0:bolt.Width+2);
                double x=Math.Max(0,cx-span/2);
                dc.DrawText(caption,new Point(x,ring+3));
                if(bolt!=null)dc.DrawText(bolt,new Point(x+caption.Width+2,ring+3+(caption.Height-bolt.Height)/2+1));
            }
        }

        // The shape is wider than the panel by its Melt shoulders, which flare into the screen edge.
        internal double OuterWidth(IslandFace face)
        {
            double h=PanelHeight+face.NeckExtra;
            if(face.Necked(PanelWidth,h))return PanelWidth;
            return PanelWidth+2*EdgeShape.Shoulder("top","melt",PanelWidth+24,h,IslandDashboardSettings.PanelRadius(face.BaseRadius));
        }
        // Clips the cards to the shape's body while it morphs: w x h is the face's current frame.
        internal void ClipTo(IslandFace face,double w,double h)
        {
            double shoulder=face.Necked(w,h)?0:EdgeShape.Shoulder("top","melt",w,h,face.Radius);
            double body=Math.Max(0,h-face.NeckExtra),inner=Math.Max(0,w-2*shoulder),r=Math.Min(face.Radius,Math.Min(body,inner)/2);
            Margin=new Thickness(0,face.NeckExtra,0,0);
            Clip=new RectangleGeometry(new Rect((PanelWidth-inner)/2,0,inner,body),r*.85,r*.85);
        }

        // Composes the static, fully open dashboard (or a frame of its morph) for previews and renders.
        internal static FrameworkElement Preview(Json layout,IslandDashboardData data,double progress,string barFill=null,int barOpacity=100)
        {
            var choice=IslandDashboardSettings.Read(layout);
            var view=new IslandDashboardView(layout,choice.Visible,choice.Size);
            view.Update(data);
            var face=barFill==null?new IslandFace(layout):new IslandFace(layout,barFill,barOpacity);
            double w=view.OuterWidth(face),h=view.PanelHeight+face.NeckExtra;
            double e=Math.Max(0,Math.Min(1,progress)),eased=Spring(e);
            double fw=IslandFace.IdleWidth+(w-IslandFace.IdleWidth)*eased,fh=face.RestHeight+(h-face.RestHeight)*eased;
            face.SetIdle();face.SetFrame(fw,fh,0,0);
            face.SetRadius(face.BaseRadius+(IslandDashboardSettings.PanelRadius(face.BaseRadius)-face.BaseRadius)*eased);
            var root=new Grid{Width=w,Height=h};
            face.Width=w;face.Height=h;
            root.Children.Add(face);
            view.Reveal(e);
            view.HorizontalAlignment=HorizontalAlignment.Center;
            view.ClipTo(face,fw,fh);
            root.Children.Add(view);
            AutomationProperties.SetName(root,"Island dashboard preview");
            return root;
        }

        // A critically damped spring, normalised to reach exactly 1 at t=1: quick out of the gate,
        // settling without overshoot so the shape never outgrows its window.
        internal static double Spring(double t)
        {
            t=Math.Max(0,Math.Min(1,t));
            const double w=7.5;
            double end=1-(1+w)*Math.Exp(-w);
            return (1-(1+w*t)*Math.Exp(-w*t))/end;
        }
    }

    internal static class AutomationPeerHolder
    {
        internal sealed class Peer : System.Windows.Automation.Peers.FrameworkElementAutomationPeer
        {
            internal Peer(FrameworkElement owner):base(owner){}
            protected override System.Windows.Automation.Peers.AutomationControlType GetAutomationControlTypeCore(){return System.Windows.Automation.Peers.AutomationControlType.ProgressBar;}
            protected override string GetClassNameCore(){return "DesktopStudio.IslandMeter";}
            protected override bool IsContentElementCore(){return true;}
        }
    }
}
