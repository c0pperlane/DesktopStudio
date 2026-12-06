using System;
using System.Collections.Generic;
using System.Linq;
using System.Windows;
using System.Windows.Automation;
using System.Windows.Controls;
using System.Windows.Documents;
using System.Windows.Input;
using System.Windows.Media;
using Microsoft.Win32;
using Json=System.Collections.Generic.Dictionary<string,object>;

namespace DesktopStudio
{
    // Keyboard, screen reader and low-vision support for the editor window.
    internal sealed partial class Editor
    {
        bool statusError;

        void InstallAccessibility()
        {
            ComboKeys.Install();
            var statusLine=Get<TextBlock>("Status");
            if(statusLine!=null)AutomationProperties.SetLiveSetting(statusLine,AutomationLiveSetting.Polite);
            // The search boxes come before their buttons in reading and tab order, as they appear.
            foreach(string pair in new[]{"Filter|LibrarySort","SettingsSearch|WideBtn"}){
                var names=pair.Split('|');
                var box=window.FindName(names[0]) as TextBox;var button=window.FindName(names[1]) as Button;
                if(box==null || button==null)continue;
                var host=box.Parent as FrameworkElement;var row=button.Parent as FrameworkElement;
                if(row==null || host==null || host.Parent!=row)continue;
                KeyboardNavigation.SetTabNavigation(row,KeyboardNavigationMode.Local);
                KeyboardNavigation.SetTabIndex(host,0);KeyboardNavigation.SetTabIndex(box,0);KeyboardNavigation.SetTabIndex(button,1);
            }
            // A comfortable target for the small sort button.
            var sort=window.FindName("PlacedSort") as Button;
            if(sort!=null){sort.Padding=new Thickness(8,4,8,4);sort.MinHeight=24;sort.MinWidth=24;}
            var canvas=window.FindName("PreviewCanvas") as PreviewCanvas;
            if(canvas!=null)canvas.Entries=PreviewEntries;
            TextScale.Install(window);
            if(!test){
                SystemEvents.UserPreferenceChanged+=TextScaleChanged;
                window.Closed+=delegate{SystemEvents.UserPreferenceChanged-=TextScaleChanged;};
            }
        }

        void TextScaleChanged(object sender,UserPreferenceChangedEventArgs e)
        {
            window.Dispatcher.BeginInvoke((Action)delegate{
                if(!TextScale.Update(window))return;
                if(TextScale.Factor>1.25 && !wideInspector)SetWideInspector(true);
                Library();Refresh();
            });
        }

        // Status line: announced to screen readers; errors are red with an icon and announced at once.
        void Note(string text)
        {
            Note(text,LooksLikeError(text));
        }
        void NoteError(string text){Note(text,true);}
        void Note(string text,bool error)
        {
            status=text??"";statusError=error;
            RenderStatus();
            Announcer.Say(Get<TextBlock>("Status"),(error?"Error: ":"")+status,error);
        }
        static bool LooksLikeError(string text)
        {
            if(String.IsNullOrEmpty(text))return false;
            return text.StartsWith("Could not",StringComparison.Ordinal) || text.IndexOf(" must be ",StringComparison.Ordinal)>=0 ||
                text.StartsWith("Enter a ",StringComparison.Ordinal) || text.IndexOf(" is missing",StringComparison.Ordinal)>=0;
        }
        void RenderStatus()
        {
            var line=Get<TextBlock>("Status");
            if(line==null)return;
            line.Inlines.Clear();
            // The window may provide its own status icon; otherwise the error icon is drawn inline.
            var glyph=window.FindName("StatusGlyph") as TextBlock;
            if(glyph!=null){
                glyph.Text=statusError?StudioIcons.Error:StudioIcons.Check;
                glyph.Foreground=statusError?Brush("#FF99A4"):Brush("#9A9A9A");            }else if(statusError){
                line.Inlines.Add(new Run(StudioIcons.Error){FontFamily=StudioIcons.Font});
                line.Inlines.Add(new Run("  "));
            }
            line.Foreground=statusError?Brush("#FF99A4"):Brush("#BABABA");
            line.Inlines.Add(new Run(status));
            line.ToolTip=status;
            AutomationProperties.SetName(line,(statusError?"Error: ":"")+status);
        }
        internal bool StatusIsError{get{return statusError;}}
        internal string StatusText{get{return status;}}

        // "Clock, Top bar" or "CPU usage, Desktop, x 32, y 88".
        string DescribeWidget(Json w)
        {
            string surface=Format.S(w,"surface");
            int index=Array.IndexOf(Format.Surfaces,surface);
            string place=index>=0?Format.SurfaceNames[index]:surface;
            string name=Format.Label(Format.S(w,"type"))+", "+place;
            if(!Format.IsBar(surface))name+=", x "+Format.N(w,"x",0)+", y "+Format.N(w,"y",0);
            else{
                string label=Format.S(w,"label");
                if(label.Length>0)name=label+", "+name;
            }
            if(!Format.B(w,"enabled",true))name+=", disabled";
            return name;
        }

        IList<PreviewEntry> PreviewEntries()
        {
            var canvas=Get<Canvas>("PreviewCanvas");
            var result=new List<PreviewEntry>();
            foreach(var w in ReadingOrder()){
                string id=Format.S(w,"id");
                WidgetArt art;
                if(!artwork.TryGetValue(id,out art) || art.Parent!=canvas)continue;
                result.Add(new PreviewEntry{Art=art,Id=id,Name=DescribeWidget(w),IsSelected=()=>selectedIds.Contains(id),
                    Select=add=>{if(add)SetSelectedIds(selectedIds.Concat(new[]{id}));else Choose(id);},
                    Deselect=()=>SetSelectedIds(selectedIds.Where(x=>x!=id).ToList())});
            }
            return result;
        }

        // Placed widgets on this display, top to bottom and left to right as drawn.
        List<Json> ReadingOrder()
        {
            var placed=new List<Tuple<Json,Rect>>();
            foreach(var w in Format.Each(layout)){
                Rect r;
                if(bounds.TryGetValue(Format.S(w,"id"),out r))placed.Add(Tuple.Create(w,r));
            }
            return placed.OrderBy(p=>Math.Round(p.Item2.Top/8)).ThenBy(p=>p.Item2.Left).Select(p=>p.Item1).ToList();
        }

        // Arrow keys with nothing selected pick the first widget; Ctrl+arrows step through widgets.
        // Plain arrows on a selection keep nudging or reordering it.
        bool NavigateCanvas(KeyEventArgs e)
        {
            bool arrow=e.Key==Key.Left || e.Key==Key.Right || e.Key==Key.Up || e.Key==Key.Down;
            if(!arrow)return false;
            bool step=Keyboard.Modifiers==ModifierKeys.Control;
            if(!step && selectedIds.Count>0)return false;
            if(Keyboard.Modifiers!=ModifierKeys.None && !step)return false;
            var order=ReadingOrder();
            if(order.Count==0){Note("No widgets on this display. Add one from the widget library.");e.Handled=true;return true;}
            int current=selectedIds.Count==0?-1:order.FindIndex(w=>selectedIds.Contains(Format.S(w,"id")));
            int next=current<0?0:(current+(e.Key==Key.Left || e.Key==Key.Up?-1:1)+order.Count)%order.Count;
            var widget=order[next];
            Choose(Format.S(widget,"id"));
            Note(DescribeWidget(widget)+", selected. "+(next+1)+" of "+order.Count+". Arrow keys move it; Ctrl+arrow keys choose another widget.",false);
            e.Handled=true;
            return true;
        }

        void AfterPaintAccessibility()
        {
            var canvas=Get<Canvas>("PreviewCanvas") as PreviewCanvas;
            if(canvas!=null)canvas.InvalidateAutomation();
        }

        // Accent colours from the user's theme, adjusted until they are readable on Studio's chrome.
        static string ReadableAccent(string accent,string background,double minimum)
        {
            return Wcag.Readable(accent,minimum,background);
        }
    }
}
