using System;
using System.Collections.Generic;
using System.Linq;
using System.Windows;
using System.Windows.Automation;
using System.Windows.Automation.Peers;
using System.Windows.Automation.Provider;
using System.Windows.Controls;
using System.Windows.Media;

namespace DesktopStudio
{
    // One placed widget as UI Automation sees it.
    internal sealed class PreviewEntry
    {
        internal FrameworkElement Art;
        internal string Id,Name;
        internal Func<bool> IsSelected;   // live: the canvas repaints after every selection change
        internal bool Selected{get{return IsSelected!=null && IsSelected();}}
        internal Action<bool> Select;   // true adds to the selection
        internal Action Deselect;
    }

    // The monitor preview. Screen readers see it as a list of the placed widgets, each named with
    // its kind and place and selectable through the Selection pattern. Created from Studio.xaml,
    // so the type is public; its members stay internal.
    public sealed class PreviewCanvas : Canvas
    {
        internal Func<IList<PreviewEntry>> Entries;

        public PreviewCanvas()
        {
            FocusVisualStyle=Ring();
        }

        static Style ring;
        static Style Ring()
        {
            if(ring!=null)return ring;
            var border=new FrameworkElementFactory(typeof(Border));
            border.SetValue(Border.MarginProperty,new Thickness(-4));
            border.SetValue(Border.CornerRadiusProperty,new CornerRadius(10));
            border.SetValue(Border.BorderThicknessProperty,new Thickness(2));
            border.SetValue(Border.SnapsToDevicePixelsProperty,true);
            border.SetValue(Border.BorderBrushProperty,SystemParameters.HighContrast?SystemColors.HighlightBrush:Palette.Get("#DEDEDE"));
            var style=new Style(typeof(Control));
            style.Setters.Add(new Setter(Control.TemplateProperty,new ControlTemplate(typeof(Control)){VisualTree=border}));
            style.Seal();
            return ring=style;
        }

        protected override AutomationPeer OnCreateAutomationPeer()
        {
            return new PreviewCanvasPeer(this);
        }

        internal IList<PreviewEntry> Snapshot()
        {
            var entries=Entries==null?null:Entries();
            return entries??new List<PreviewEntry>();
        }

        // Call after repainting so screen readers re-read the list.
        internal void InvalidateAutomation()
        {
            var peer=UIElementAutomationPeer.FromElement(this) as PreviewCanvasPeer;
            if(peer!=null)peer.ResetChildrenCache();
        }
    }

    internal sealed class PreviewCanvasPeer : FrameworkElementAutomationPeer, ISelectionProvider
    {
        readonly Dictionary<FrameworkElement,PreviewItemPeer> items=new Dictionary<FrameworkElement,PreviewItemPeer>();
        internal PreviewCanvasPeer(PreviewCanvas owner):base(owner){}
        PreviewCanvas Canvas{get{return (PreviewCanvas)Owner;}}

        protected override AutomationControlType GetAutomationControlTypeCore(){return AutomationControlType.List;}
        protected override string GetClassNameCore(){return "PreviewCanvas";}
        protected override bool IsKeyboardFocusableCore(){return Owner.Focusable;}
        protected override string GetItemStatusCore()
        {
            var entries=Canvas.Snapshot();
            int chosen=entries.Count(e=>e.Selected);
            return entries.Count+(entries.Count==1?" widget":" widgets")+(chosen>0?", "+chosen+" selected":"");
        }
        internal IList<PreviewItemPeer> Items()
        {
            var entries=Canvas.Snapshot();
            var result=new List<PreviewItemPeer>();
            var live=new HashSet<FrameworkElement>();
            foreach(var entry in entries){
                if(entry.Art==null)continue;
                PreviewItemPeer peer;
                if(!items.TryGetValue(entry.Art,out peer)){peer=new PreviewItemPeer(entry.Art,this);items[entry.Art]=peer;}
                peer.Entry=entry;live.Add(entry.Art);result.Add(peer);
            }
            foreach(var stale in items.Keys.Where(k=>!live.Contains(k)).ToList())items.Remove(stale);
            return result;
        }
        protected override List<AutomationPeer> GetChildrenCore()
        {
            return Items().Cast<AutomationPeer>().ToList();
        }
        public override object GetPattern(PatternInterface pattern)
        {
            if(pattern==PatternInterface.Selection)return this;
            return base.GetPattern(pattern);
        }
        internal IRawElementProviderSimple Provider(AutomationPeer peer){return ProviderFromPeer(peer);}
        IRawElementProviderSimple[] ISelectionProvider.GetSelection()
        {
            return Items().Where(p=>p.Entry.Selected).Select(p=>ProviderFromPeer(p)).ToArray();
        }
        bool ISelectionProvider.CanSelectMultiple{get{return true;}}
        bool ISelectionProvider.IsSelectionRequired{get{return false;}}
    }

    internal sealed class PreviewItemPeer : FrameworkElementAutomationPeer, ISelectionItemProvider
    {
        internal PreviewEntry Entry;
        readonly PreviewCanvasPeer list;
        internal PreviewItemPeer(FrameworkElement art,PreviewCanvasPeer list):base(art){this.list=list;}

        protected override AutomationControlType GetAutomationControlTypeCore(){return AutomationControlType.ListItem;}
        protected override string GetClassNameCore(){return "PlacedWidget";}
        protected override string GetNameCore(){return Entry==null?"":Entry.Name;}
        protected override bool IsContentElementCore(){return true;}
        protected override bool IsControlElementCore(){return true;}
        protected override bool IsKeyboardFocusableCore(){return false;}
        protected override List<AutomationPeer> GetChildrenCore(){return null;}
        protected override string GetItemStatusCore(){return Entry!=null && Entry.Selected?"Selected":"";}
        public override object GetPattern(PatternInterface pattern)
        {
            if(pattern==PatternInterface.SelectionItem)return this;
            return base.GetPattern(pattern);
        }
        void ISelectionItemProvider.Select(){if(Entry!=null && Entry.Select!=null)Entry.Select(false);}
        void ISelectionItemProvider.AddToSelection(){if(Entry!=null && Entry.Select!=null)Entry.Select(true);}
        void ISelectionItemProvider.RemoveFromSelection(){if(Entry!=null && Entry.Deselect!=null)Entry.Deselect();}
        bool ISelectionItemProvider.IsSelected{get{return Entry!=null && Entry.Selected;}}
        IRawElementProviderSimple ISelectionItemProvider.SelectionContainer{get{return list.Provider(list);}}
    }
}
