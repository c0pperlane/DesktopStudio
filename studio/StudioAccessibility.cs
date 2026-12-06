using System;
using System.Collections.Generic;
using System.IO;
using System.Linq;
using System.Text;
using System.Text.RegularExpressions;
using System.Windows;
using System.Windows.Automation;
using System.Windows.Automation.Peers;
using System.Windows.Controls;
using System.Windows.Controls.Primitives;
using System.Windows.Documents;
using System.Windows.Input;
using System.Windows.Media;
using System.Windows.Threading;
using Microsoft.Win32;

namespace DesktopStudio
{
    // WCAG 2.x relative luminance and contrast, used to keep accent-coloured Studio chrome and
    // custom palettes readable.
    internal static class Wcag
    {
        internal const double Text=4.5, NonText=3.0;
        internal static bool TryParse(string hex,out Color color)
        {
            color=Colors.Transparent;
            if(String.IsNullOrEmpty(hex) || !Regex.IsMatch(hex,@"\A#([0-9a-fA-F]{6}|[0-9a-fA-F]{8})\z"))return false;
            try{color=(Color)ColorConverter.ConvertFromString(hex);return true;}catch(FormatException){return false;}
        }
        internal static string Hex(Color c){return String.Format("#{0:X2}{1:X2}{2:X2}",c.R,c.G,c.B);}
        static double Channel(byte value)
        {
            double c=value/255.0;
            return c<=.03928?c/12.92:Math.Pow((c+.055)/1.055,2.4);
        }
        internal static double Luminance(Color c){return .2126*Channel(c.R)+.7152*Channel(c.G)+.0722*Channel(c.B);}
        internal static double Ratio(Color a,Color b)
        {
            double x=Luminance(a),y=Luminance(b);
            return (Math.Max(x,y)+.05)/(Math.Min(x,y)+.05);
        }
        internal static double Ratio(string a,string b)
        {
            Color x,y;
            if(!TryParse(a,out x) || !TryParse(b,out y))return 21;
            return Ratio(x,y);
        }
        static Color Mix(Color a,Color b,double weight)
        {
            return Color.FromRgb((byte)Math.Round(a.R+(b.R-a.R)*weight),(byte)Math.Round(a.G+(b.G-a.G)*weight),(byte)Math.Round(a.B+(b.B-a.B)*weight));
        }
        // The closest colour to the foreground (by blending toward white or black) that reaches the
        // minimum contrast on every background. Keeps the hue where it can.
        internal static string Readable(string foreground,double minimum,params string[] backgrounds)
        {
            Color fg;
            if(!TryParse(foreground,out fg))return foreground;
            var bgs=new List<Color>();
            foreach(string b in backgrounds){Color c;if(TryParse(b,out c))bgs.Add(c);}
            if(bgs.Count==0 || bgs.All(b=>Ratio(fg,b)>=minimum))return foreground;
            string best=null;double bestWeight=2;
            foreach(var target in new[]{Colors.White,Colors.Black}){
                for(int step=1;step<=40;step++){
                    double weight=step/40.0;
                    var candidate=Mix(fg,target,weight);
                    if(bgs.All(b=>Ratio(candidate,b)>=minimum)){
                        if(weight<bestWeight){bestWeight=weight;best=Hex(candidate);}
                        break;
                    }
                }
            }
            if(best!=null)return best;
            // Neither direction passes on every background: use the stronger of white and black.
            double white=bgs.Min(b=>Ratio(Colors.White,b)),black=bgs.Min(b=>Ratio(Colors.Black,b));
            return white>=black?"#FFFFFF":"#000000";
        }
        // Near-black or near-white ink, whichever contrasts more with the background.
        internal static string Ink(string background)
        {
            bool dark=Ratio("#000000",background)>=Ratio("#FFFFFF",background);
            string soft=dark?"#191919":"#F2F2F2";
            // Mid-tone backgrounds need pure black or white to reach 4.5:1.
            return Ratio(soft,background)>=Text?soft:dark?"#000000":"#FFFFFF";
        }
        internal static string Describe(double ratio){return ratio.ToString("0.0",System.Globalization.CultureInfo.InvariantCulture)+":1";}
    }

    internal static class StudioIcons
    {
        // Segoe Fluent Icons ships with Windows 11; MDL2 covers Windows 10 with the same code points.
        internal const string FamilyName="Segoe Fluent Icons, Segoe MDL2 Assets";
        static FontFamily font;
        internal static FontFamily Font{get{return font??(font=new FontFamily(FamilyName));}}
        internal const string Error="", Check="";
    }

    // Keeps keyboard focus on the "same" control when the inspector is rebuilt after an edit.
    // Controls are identified by type and accessible name (state suffixes such as ", selected"
    // ignored), the occurrence among equal keys, and as a fallback their position.
    internal static class FocusMemory
    {
        internal sealed class Snapshot
        {
            internal string Key;
            internal int Ordinal,Position;
            internal double Offset;
            internal bool HadFocus;
            internal int CaretIndex=-1;
        }

        internal static IEnumerable<Control> Stops(DependencyObject root)
        {
            foreach(object child in LogicalTreeHelper.GetChildren(root)){
                var element=child as FrameworkElement;
                if(element==null)continue;
                var control=element as Control;
                if(control!=null && control.Focusable && control.IsTabStop)yield return control;
                // A list's items and a text box's parts are not separate stops.
                if(element is ComboBox || element is TextBoxBase)continue;
                foreach(var nested in Stops(element))yield return nested;
            }
        }

        static readonly Regex State=new Regex(@"(, (selected|disabled|mixed|checked))+\z",RegexOptions.IgnoreCase);
        internal static string KeyOf(Control control)
        {
            string name=AutomationProperties.GetName(control);
            if(String.IsNullOrEmpty(name)){
                var content=control as ContentControl;
                if(content!=null){
                    if(content.Content is string)name=(string)content.Content;
                    else if(content.Content is TextBlock)name=((TextBlock)content.Content).Text;
                }
            }
            if(String.IsNullOrEmpty(name) && control.ToolTip is string)name=(string)control.ToolTip;
            return control.GetType().Name+"|"+State.Replace(name??"","");
        }

        // The inspector control that owns a focused element (a list item belongs to its list).
        internal static Control Owner(DependencyObject root,DependencyObject focused)
        {
            var stops=new HashSet<Control>(Stops(root));
            var node=focused;
            while(node!=null){
                var control=node as Control;
                if(control!=null && stops.Contains(control))return control;
                var item=node as ComboBoxItem;
                if(item!=null){var owner=ItemsControl.ItemsControlFromItemContainer(item);if(owner!=null){node=owner;continue;}}
                DependencyObject parent=null;
                if(node is Visual || node is System.Windows.Media.Media3D.Visual3D)parent=VisualTreeHelper.GetParent(node);
                if(parent==null)parent=LogicalTreeHelper.GetParent(node);
                if(parent==null){var fe=node as FrameworkElement;if(fe!=null)parent=fe.TemplatedParent;}
                node=parent;
            }
            return null;
        }

        internal static Snapshot Capture(Panel root,Control target)
        {
            var snap=new Snapshot{Offset=OffsetOf(root)};
            if(target==null)return snap;
            var stops=Stops(root).ToList();
            snap.HadFocus=true;
            snap.Key=KeyOf(target);
            snap.Position=Math.Max(0,stops.IndexOf(target));
            snap.Ordinal=stops.Where(s=>KeyOf(s)==snap.Key).TakeWhile(s=>s!=target).Count();
            var box=target as TextBox;if(box!=null)snap.CaretIndex=box.CaretIndex;
            return snap;
        }

        internal static Snapshot Capture(Panel root)
        {
            if(!root.IsKeyboardFocusWithin)return new Snapshot{Offset=OffsetOf(root)};
            return Capture(root,Owner(root,Keyboard.FocusedElement as DependencyObject));
        }

        internal static Control Resolve(Panel root,Snapshot snap)
        {
            if(snap==null || !snap.HadFocus)return null;
            var stops=Stops(root).Where(s=>Shown(s,root)).ToList();
            if(stops.Count==0)return null;
            var same=stops.Where(s=>KeyOf(s)==snap.Key).ToList();
            if(same.Count>0)return same[Math.Min(snap.Ordinal,same.Count-1)];
            return stops[Math.Min(snap.Position,stops.Count-1)];
        }

        // Visible within the inspector, even while the window itself is hidden (self-tests).
        static bool Shown(Control control,DependencyObject root)
        {
            DependencyObject node=control;
            while(node!=null && node!=root){
                var ui=node as UIElement;
                if(ui!=null && ui.Visibility!=Visibility.Visible)return false;
                var fe=node as FrameworkElement;
                node=LogicalTreeHelper.GetParent(node);
                if(node==null && fe!=null)node=fe.Parent;
            }
            return control.IsEnabled;
        }

        static ScrollViewer ScrollerOf(Panel root)
        {
            DependencyObject node=root;
            while(node!=null && !(node is ScrollViewer))node=LogicalTreeHelper.GetParent(node) ?? VisualTreeHelper.GetParent(node);
            return node as ScrollViewer;
        }
        static double OffsetOf(Panel root){var s=ScrollerOf(root);return s==null?0:s.VerticalOffset;}

        internal static void Restore(Panel root,Snapshot snap)
        {
            if(snap==null || !snap.HadFocus)return;
            var scroller=ScrollerOf(root);
            var target=Resolve(root,snap);
            if(target==null && scroller==null)return;
            Action apply=delegate{
                if(scroller!=null)scroller.ScrollToVerticalOffset(snap.Offset);
                if(target==null || !target.IsVisible)return;
                if(!target.IsKeyboardFocusWithin)target.Focus();
                var box=target as TextBox;
                if(box!=null && snap.CaretIndex>=0)box.CaretIndex=Math.Min(snap.CaretIndex,box.Text.Length);
                target.BringIntoView();
            };
            // The rebuilt controls get their templates in the next layout pass.
            if(target!=null && target.IsVisible && target.IsLoaded)apply();
            root.Dispatcher.BeginInvoke(apply,DispatcherPriority.Loaded);
        }
    }

    // A closed dropdown no longer commits a value on every arrow key: the key opens the list,
    // where arrows only move the highlight and Enter or a click chooses.
    internal static class ComboKeys
    {
        static bool installed;
        internal static void Install()
        {
            if(installed)return;installed=true;
            EventManager.RegisterClassHandler(typeof(ComboBox),UIElement.PreviewKeyDownEvent,new KeyEventHandler(OnKey));
        }
        internal static bool OpensInstead(Key key,ModifierKeys modifiers,bool open,bool editable)
        {
            if(open || editable)return false;
            if((modifiers&(ModifierKeys.Control|ModifierKeys.Alt))!=0)return false;
            return key==Key.Up || key==Key.Down || key==Key.Home || key==Key.End || key==Key.PageUp || key==Key.PageDown ||
                key==Key.Left || key==Key.Right;
        }
        static void OnKey(object sender,KeyEventArgs e)
        {
            var box=sender as ComboBox;
            if(box==null || e.Handled || e.OriginalSource!=box)return;
            Key key=e.Key==Key.System?e.SystemKey:e.Key;
            if(!OpensInstead(key,Keyboard.Modifiers,box.IsDropDownOpen,box.IsEditable))return;
            if(key==Key.Up || key==Key.Down || key==Key.PageUp || key==Key.PageDown){box.IsDropDownOpen=true;}
            e.Handled=true;
        }
    }

    // Status line announcements for screen readers.
    internal static class Announcer
    {
        internal static void Say(UIElement element,string text,bool assertive)
        {
            if(element==null)return;
            AutomationProperties.SetName(element,text??"");
            AutomationProperties.SetLiveSetting(element,assertive?AutomationLiveSetting.Assertive:AutomationLiveSetting.Polite);
            if(!AutomationPeer.ListenerExists(AutomationEvents.LiveRegionChanged))return;
            var peer=UIElementAutomationPeer.FromElement(element) ?? UIElementAutomationPeer.CreatePeerForElement(element);
            if(peer!=null)peer.RaiseAutomationEvent(AutomationEvents.LiveRegionChanged);
        }
    }

    // Windows "Text size" (Settings > Accessibility > Text size) for Studio's own chrome.
    // The widget previews stay true to the desktop's scale.
    internal static class TextScale
    {
        static double? overrideFactor;
        static double applied=1,baseWindowSize=13;
        static bool installed,everScaled;
        static readonly DependencyProperty BaseSizeProperty=DependencyProperty.RegisterAttached("StudioBaseFontSize",typeof(double),typeof(TextScale),new PropertyMetadata(0.0));
        static readonly DependencyProperty AppliedProperty=DependencyProperty.RegisterAttached("StudioAppliedTextScale",typeof(double),typeof(TextScale),new PropertyMetadata(0.0));

        internal static void Override(double factor){overrideFactor=Clamp(factor);}
        static double Clamp(double f){return Double.IsNaN(f)?1:Math.Max(1,Math.Min(2.25,f));}
        internal static double Read()
        {
            if(overrideFactor.HasValue)return overrideFactor.Value;
            try{
                using(var key=Registry.CurrentUser.OpenSubKey(@"Software\Microsoft\Accessibility")){
                    object value=key==null?null:key.GetValue("TextScaleFactor");
                    if(value is int)return Clamp((int)value/100.0);
                }
            }catch(System.Security.SecurityException){}catch(IOException){}catch(UnauthorizedAccessException){}
            return 1;
        }
        internal static double Factor{get{return applied;}}

        internal static void Install(Window window)
        {
            baseWindowSize=window.FontSize;
            applied=Read();
            Apply(window);
            if(installed)return;installed=true;
            RoutedEventHandler loaded=delegate(object sender,RoutedEventArgs e){if(applied!=1)Scale(sender as FrameworkElement);};
            EventManager.RegisterClassHandler(typeof(TextBlock),FrameworkElement.LoadedEvent,loaded);
            EventManager.RegisterClassHandler(typeof(Control),FrameworkElement.LoadedEvent,loaded);
        }
        // Re-reads the setting; returns whether it changed.
        internal static bool Update(Window window)
        {
            double next=Read();
            if(next==applied)return false;
            applied=next;Apply(window);return true;
        }
        internal static void Apply(Window window)
        {
            window.FontSize=baseWindowSize*applied;
            window.Resources["CheckSize"]=Math.Round(17*applied);
            // The search icon grows with the text, so the text and its placeholder start after it.
            double inset=Math.Round(17+12*applied);
            foreach(string name in new[]{"SettingsSearch","Filter"}){
                var box=window.FindName(name) as System.Windows.Controls.TextBox;
                var host=box==null?null:box.Parent as System.Windows.Controls.Panel;
                if(host==null)continue;
                box.Padding=new Thickness(inset,box.Padding.Top,box.Padding.Right,box.Padding.Bottom);
                foreach(var hint in host.Children.OfType<System.Windows.Controls.TextBlock>())
                    if(hint.Margin.Left>=20)hint.Margin=new Thickness(inset,hint.Margin.Top,hint.Margin.Right,hint.Margin.Bottom);
            }
            if(applied==1 && !everScaled)return;
            everScaled=true;
            ApplyTree(window);
        }
        internal static void ApplyTree(DependencyObject root)
        {
            if(applied==1 && !everScaled)return;
            Scale(root as FrameworkElement);
            foreach(object child in LogicalTreeHelper.GetChildren(root)){
                var d=child as DependencyObject;if(d!=null)ApplyTree(d);
            }
        }
        static void Scale(FrameworkElement element)
        {
            if(element==null || element is Window)return;
            DependencyProperty property=element is TextBlock?TextBlock.FontSizeProperty:element is Control?Control.FontSizeProperty:null;
            if(property==null)return;
            if((double)element.GetValue(AppliedProperty)==applied)return;
            object local=element.ReadLocalValue(property);
            if(!(local is double))return;
            double baseSize=(double)element.GetValue(BaseSizeProperty);
            // A size set (or reset) by code since the last scaling becomes the new base size.
            double last=(double)element.GetValue(AppliedProperty);
            if(baseSize<=0 || last<=0 || Math.Abs((double)local-baseSize*last)>.01)baseSize=(double)local;
            element.SetValue(BaseSizeProperty,baseSize);
            element.SetValue(AppliedProperty,applied);
            element.SetValue(property,baseSize*applied);
        }
    }

    // Unhandled exceptions are written to %LOCALAPPDATA%\DesktopStudio\logs\studio.log (rotated at
    // 512 KB, one previous file kept). UI-thread errors are shown once in a friendly dialog; a burst of
    // repeated failures ends the process instead of looping on error dialogs.
    internal static class CrashLog
    {
        internal static string Path;
        internal const long Limit=512*1024;
        static readonly object gate=new object();
        static readonly List<DateTime> recent=new List<DateTime>();
        static bool showing;

        internal static string DefaultPath(string name)
        {
            return System.IO.Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData),"DesktopStudio","logs",name+".log");
        }
        internal static void Install(string name)
        {
            Path=DefaultPath(name);
            AppDomain.CurrentDomain.UnhandledException+=delegate(object sender,UnhandledExceptionEventArgs e){
                Write("Unhandled exception (terminating: "+e.IsTerminating+")",e.ExceptionObject as Exception);
            };
            System.Threading.Tasks.TaskScheduler.UnobservedTaskException+=delegate(object sender,System.Threading.Tasks.UnobservedTaskExceptionEventArgs e){
                Write("Unobserved task exception",e.Exception);e.SetObserved();
            };
        }
        internal static void Attach(Application app)
        {
            app.DispatcherUnhandledException+=delegate(object sender,DispatcherUnhandledExceptionEventArgs e){
                Write("UI thread exception",e.Exception);
                // Three failures within ten seconds: let the process end rather than loop.
                DateTime now=DateTime.UtcNow;
                lock(gate){recent.Add(now);recent.RemoveAll(t=>now-t>TimeSpan.FromSeconds(10));if(recent.Count>=3)return;}
                e.Handled=true;
                if(showing)return;
                showing=true;
                try{
                    MessageBox.Show("Something went wrong in Desktop Studio, and the last action may not have finished.\n\n"+
                        e.Exception.GetBaseException().Message+"\n\nDetails were saved to "+(Path??"the log")+".",
                        "Desktop Studio",MessageBoxButton.OK,MessageBoxImage.Warning);
                }catch(Exception){}
                finally{showing=false;}
            };
        }
        internal static void Write(string title,Exception error)
        {
            string file=Path;
            if(file==null)return;
            try{
                lock(gate){
                    Directory.CreateDirectory(System.IO.Path.GetDirectoryName(file));
                    Rotate(file);
                    string version="";
                    try{
                        string v=System.IO.Path.Combine(AppDomain.CurrentDomain.BaseDirectory,"version.txt");
                        if(File.Exists(v))version=File.ReadAllText(v).Trim();
                    }catch(IOException){}catch(UnauthorizedAccessException){}
                    var text=new StringBuilder();
                    text.Append(DateTime.Now.ToString("yyyy-MM-dd HH:mm:ss.fff")).Append("  ").Append(title);
                    if(version.Length>0)text.Append("  version ").Append(version);
                    text.AppendLine().AppendLine(error==null?"(no exception object)":error.ToString()).AppendLine();
                    File.AppendAllText(file,text.ToString(),new UTF8Encoding(false));
                }
            }catch(Exception){/* Logging must never raise a second failure. */}
        }
        internal static void Rotate(string file)
        {
            var info=new FileInfo(file);
            if(!info.Exists || info.Length<Limit)return;
            string old=file+".1";
            if(File.Exists(old))File.Delete(old);
            File.Move(file,old);
        }
    }

    internal sealed partial class Format
    {
        // layout.json is replaced atomically by Studio, the runtime and Addons. Readers allow those
        // writers to delete or replace the file while it is open.
        internal static string ReadShared(string path)
        {
            using(var stream=new FileStream(path,FileMode.Open,FileAccess.Read,FileShare.ReadWrite|FileShare.Delete))
            using(var reader=new StreamReader(stream,new UTF8Encoding(false),true))return reader.ReadToEnd();
        }
        // Retries brief sharing violations from another process's reader or writer.
        internal static void Retry(Action action)
        {
            for(int attempt=0;;attempt++){
                try{action();return;}
                catch(IOException){if(attempt>=5)throw;}
                catch(UnauthorizedAccessException){if(attempt>=5)throw;}
                System.Threading.Thread.Sleep(30+attempt*20);
            }
        }
    }
}
