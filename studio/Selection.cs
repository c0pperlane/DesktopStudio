using System;
using System.Collections.Generic;
using System.Linq;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Input;
using System.Windows.Media;
using Json = System.Collections.Generic.Dictionary<string, object>;

namespace DesktopStudio
{
    internal sealed partial class Editor
    {
        readonly HashSet<string> selectedIds=new HashSet<string>(StringComparer.Ordinal);

        // Assigning one ID replaces the selection, including through older single-item commands.
        string selected
        {
            get {return selectedIds.Count==1?selectedIds.First():"";}
            set {selectedIds.Clear();if(!String.IsNullOrEmpty(value))selectedIds.Add(value);}
        }
        internal Json[] SelectedWidgets
        {
            get {return Format.Each(layout).Where(w=>selectedIds.Contains(Format.S(w,"id")) && DisplayOf(w)==MonitorIndex).ToArray();}
        }
        void PruneSelection()
        {
            if(selectedIds.Count>0)selectedIds.IntersectWith(Format.Each(layout).Where(w=>DisplayOf(w)==MonitorIndex).Select(w=>Format.S(w,"id")));
        }
        internal void SetSelectedIds(IEnumerable<string> ids)
        {
            var next=new HashSet<string>(ids,StringComparer.Ordinal);
            selectedIds.Clear();
            selectedIds.UnionWith(next);
            mode="layout";
            Refresh();
        }
        void SelectClickedWidget(string id,ModifierKeys modifiers)
        {
            if((modifiers&ModifierKeys.Control)!=0){
                var next=new HashSet<string>(selectedIds);
                if(!next.Remove(id))next.Add(id);
                SetSelectedIds(next);
            }else if((modifiers&ModifierKeys.Shift)!=0)SetSelectedIds(selectedIds.Concat(new[]{id}));
            else Choose(id);
        }
        sealed class BoxSelection
        {
            internal Point Origin;
            internal string ClickId;
            internal bool Add,AllowBox,Moving;
            internal ModifierKeys Modifiers;
            internal HashSet<string> Previous,Preview;
            internal Border Box;
        }
        BoxSelection marquee;

        void BeginBoxSelection(Point point,string clicked,ModifierKeys modifiers,bool allowBox)
        {
            marquee=new BoxSelection{Origin=point,ClickId=clicked,Modifiers=modifiers,AllowBox=allowBox,
                Add=(modifiers&(ModifierKeys.Control|ModifierKeys.Shift))!=0,Previous=new HashSet<string>(selectedIds),
                Preview=new HashSet<string>(selectedIds)};
        }
        void UpdateBoxSelection(Point point)
        {
            var box=marquee;
            if(!box.Moving){
                if(Math.Abs(point.X-box.Origin.X)<SystemParameters.MinimumHorizontalDragDistance &&
                    Math.Abs(point.Y-box.Origin.Y)<SystemParameters.MinimumVerticalDragDistance)return;
                box.Moving=true;
            }
            // A press on the existing group only isolates that widget when released as a click.
            if(!box.AllowBox)return;
            var canvas=Get<Canvas>("PreviewCanvas");
            if(box.Box==null){
                var color=SystemParameters.HighContrast?SystemColors.HighlightBrush:Brush(Format.S(Format.EffectiveTheme(layout,null),"accent"));
                var fill=color.CloneCurrentValue();fill.Opacity=SystemParameters.HighContrast?.28:.12;fill.Freeze();
                box.Box=new Border{BorderBrush=color,Background=fill,CornerRadius=new CornerRadius(2),IsHitTestVisible=false,SnapsToDevicePixels=true};
                box.Box.SetResourceReference(Border.BorderThicknessProperty,"FocusBorderWidth");
                Panel.SetZIndex(box.Box,4);canvas.Children.Add(box.Box);
            }
            var end=new Point(Math.Max(0,Math.Min(canvas.Width,point.X)),Math.Max(0,Math.Min(canvas.Height,point.Y)));
            var area=new Rect(box.Origin,end);
            Canvas.SetLeft(box.Box,area.Left);Canvas.SetTop(box.Box,area.Top);
            box.Box.Width=area.Width;box.Box.Height=area.Height;
            var next=box.Add?new HashSet<string>(box.Previous):new HashSet<string>();
            foreach(var item in bounds)
                if(IntersectsPreviewItem(artwork[item.Key],item.Value,area))next.Add(item.Key);
            if(!box.Preview.SetEquals(next)){box.Preview=next;DrawSelectionChrome(next);}
        }
        void ReleaseBoxSelection()
        {
            var box=marquee;
            marquee=null;
            var canvas=Get<Canvas>("PreviewCanvas");
            if(box.Box!=null)canvas.Children.Remove(box.Box);
            if(canvas.IsMouseCaptured)canvas.ReleaseMouseCapture();
            FinishInventoryPaint();
        }
        void CancelBoxSelection()
        {
            var box=marquee;
            if(box==null)return;
            ReleaseBoxSelection();
            if(!box.Preview.SetEquals(selectedIds))DrawSelectionChrome(selectedIds);
        }
        void FinishBoxSelection(Point point)
        {
            UpdateBoxSelection(point);
            var box=marquee;
            ReleaseBoxSelection();
            if(box.Moving){
                if(box.AllowBox)SetSelectedIds(box.Preview);
            }else if(box.ClickId!=null)SelectClickedWidget(box.ClickId,box.Modifiers);
            else if(!box.Add)Choose("");
        }
    }
}
