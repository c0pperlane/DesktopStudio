using System;
using System.Collections.Generic;
using System.IO;
using System.Linq;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Input;
using Json = System.Collections.Generic.Dictionary<string, object>;

namespace DesktopStudio
{
    internal sealed partial class Editor
    {
        internal void TestMultiSelection()
        {
            var previous=layout;
            var oldSelection=selectedIds.ToArray();
            var previousMode=mode;
            string before=File.ReadAllText(path);
            int edits=history.Count;
            var canvas=Get<Canvas>("PreviewCanvas");
            try{
                layout=Format.Parse(Format.JsonText(previous));var widgets=Format.Widgets(layout);widgets.Clear();
                int sw=displaySizes[MonitorIndex].Item2,sh=displaySizes[MonitorIndex].Item3;
                Func<string,int,int,Json> sample=(type,x,y)=>Format.Widget(type,"desktop","left",sw/8,sh/7,x,y);
                var a=sample("clock",sw/8,sh/4);var b=sample("launcher",sw/3,sh/4);
                var c=sample("cpu",sw*2/3,sh*2/3);var hidden=sample("volume",sw/3,sh/4);hidden["enabled"]=false;
                var remote=sample("date",sw/8,sh/4);remote["monitor"]=displaySizes.Count;
                foreach(var w in new[]{a,b,c,hidden,remote})widgets.Add(w);
                Func<Json,string> id=w=>Format.S(w,"id");
                string first=id(a),second=id(b),third=id(c);
                SetSelectedIds(new[]{third});
                Rect ax=bounds[first],bx=bounds[second];
                var start=new Point(ax.Left-5,ax.Top-6);
                var end=new Point(bx.Right+5,ax.Top+ax.Height*.5);
                var mid=new Point(ax.Left+ax.Width/2,ax.Top+ax.Height/2);
                AssertDrag(StartPreviewDrag(start)&&marquee!=null,"empty desktop begins a box selection");
                UpdatePreviewDrag(end);
                AssertDrag(marquee.Box!=null&&marquee.Preview.SetEquals(new[]{first,second})&&selectionChrome.Count==2&&
                    selectedIds.SetEquals(new[]{third}),"live box outlines both intersected items without committing");
                FinishPreviewDrag(end);
                AssertDrag(selectedIds.SetEquals(new[]{first,second})&&SelectedWidgets.SequenceEqual(new[]{a,b})&&Choice==null,
                    "release selects partial hits in profile order, restricted to enabled widgets on this monitor");
                AssertDrag(Get<Viewbox>("DetailHost").Child is StackPanel,"multiple widgets have a shared preview");
                StartPreviewDrag(mid);UpdatePreviewDrag(end);FinishPreviewDrag(end);
                AssertDrag(selectedIds.SetEquals(new[]{first,second})&&history.Count==edits,"dragging an existing selection cannot move just one member");
                StartPreviewDrag(mid,ModifierKeys.Control);FinishPreviewDrag(mid);
                AssertDrag(Choice==b,"Ctrl-click toggles one widget out");
                StartPreviewDrag(mid,ModifierKeys.Shift);FinishPreviewDrag(mid);
                AssertDrag(selectedIds.SetEquals(new[]{first,second}),"Shift-click adds without displacing the others");
                Choose(third);StartPreviewDrag(end,ModifierKeys.Shift);FinishPreviewDrag(start);
                AssertDrag(selectedIds.SetEquals(new[]{first,second,third}),"reverse additive marquee preserves existing widgets");

                Choose(third);StartPreviewDrag(start);UpdatePreviewDrag(end);
                canvas.RaiseEvent(new MouseEventArgs(Mouse.PrimaryDevice,Environment.TickCount){RoutedEvent=Mouse.LostMouseCaptureEvent});
                AssertDrag(marquee==null&&Choice==c&&selectionChrome.Count==2,"capture loss restores both single-item handles");
                StartPreviewDrag(start);UpdatePreviewDrag(end);Paint();
                AssertDrag(marquee==null&&Choice==c&&!canvas.IsMouseCaptured,"repaint cancels transient overlay");
                StartPreviewDrag(start);FinishPreviewDrag(start);
                AssertDrag(selectedIds.Count==0,"a blank click clears selection");
                SelectClickedWidget(first,ModifierKeys.None);SelectClickedWidget(id(hidden),ModifierKeys.Control);
                AssertDrag(SelectedWidgets.SequenceEqual(new[]{a,hidden})&&selectionChrome.Count==1,"placed chips can select a disabled widget");
                widgets.Remove(a);Refresh();
                AssertDrag(Choice==hidden,"profile refresh prunes removed widget IDs");
                SetSelectedIds(new[]{id(hidden),id(remote)});
                AssertDrag(Choice==hidden,"selection excludes widgets on another display");
                Get<ComboBox>("Displays").SelectedIndex=DisplayOf(remote);
                AssertDrag(selectedIds.Count==0,"switching display clears off-monitor selections");
                AssertDrag(history.Count==edits&&before==File.ReadAllText(path),"selection gestures never save or add undo entries");
            }finally{
                layout=previous;Get<ComboBox>("Displays").SelectedIndex=0;
                SetSelectedIds(oldSelection);mode=previousMode;Refresh();
            }
        }
    }
}
