using System;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Input;

namespace DesktopStudio
{
    // Lets the editor follow a library drag: Track returns true while the pointer is outside the editor.
    internal sealed class LibraryDragHooks
    {
        internal Action<string> Start;
        internal Func<bool> Track;
        internal Action End;
    }
    internal sealed class LibraryGesture
    {
        Point? pressed;
        internal void Press(Point at){pressed=at;}
        internal void Cancel(){pressed=null;}
        internal bool Release(bool inside)
        {
            bool click=inside && pressed.HasValue;
            Cancel();return click;
        }
        internal bool StartDrag(Point at)
        {
            if(!pressed.HasValue)return false;
            var delta=at-pressed.Value;
            if(Math.Abs(delta.X)<SystemParameters.MinimumHorizontalDragDistance &&
                Math.Abs(delta.Y)<SystemParameters.MinimumVerticalDragDistance)return false;
            // OLE can deliver a release before DoDragDrop returns. Consume the press first.
            Cancel();return true;
        }
        internal static void Attach(Button button,string type,Action<string> droppedOutside=null,LibraryDragHooks hooks=null)
        {
            var gesture=new LibraryGesture();
            bool escaped=false,dragging=false;
            // While the tile is outside the editor, the editor shows it under the pointer and an arrow
            // replaces the no-drop cursor: releasing there places the widget on the desktop or a bar.
            button.GiveFeedback+=(sender,e)=>{
                if(!dragging || hooks==null || hooks.Track==null || !hooks.Track())return;
                e.UseDefaultCursors=false;Mouse.SetCursor(Cursors.Arrow);e.Handled=true;
            };
            button.PreviewMouseLeftButtonDown+=(sender,e)=>{
                button.Focus();gesture.Press(e.GetPosition(button));button.CaptureMouse();e.Handled=true;
            };
            button.LostMouseCapture+=(sender,e)=>gesture.Cancel();
            // Esc cancels the drag; it must not count as a release over the desktop.
            button.QueryContinueDrag+=(sender,e)=>{
                if(e.EscapePressed)escaped=true;
                else if(dragging && hooks!=null && hooks.Track!=null)hooks.Track();
            };
            button.PreviewMouseMove+=(sender,e)=>{
                if(e.LeftButton!=MouseButtonState.Pressed || !gesture.StartDrag(e.GetPosition(button)))return;
                e.Handled=true;button.ReleaseMouseCapture();escaped=false;
                dragging=true;
                if(hooks!=null && hooks.Start!=null)hooks.Start(type);
                try{
                    var result=DragDrop.DoDragDrop(button,new DataObject("DesktopStudio.WidgetType",type),DragDropEffects.Copy);
                    // No window accepted the tile. The editor decides whether it was released outside itself.
                    if(result==DragDropEffects.None && !escaped && droppedOutside!=null)droppedOutside(type);
                }finally{
                    dragging=false;
                    if(hooks!=null && hooks.End!=null)hooks.End();
                }
            };
            button.PreviewMouseLeftButtonUp+=(sender,e)=>{
                bool click=gesture.Release(new Rect(button.RenderSize).Contains(e.GetPosition(button)));
                if(button.IsMouseCaptured)button.ReleaseMouseCapture();
                e.Handled=true;
                if(click)button.RaiseEvent(new RoutedEventArgs(Button.ClickEvent,button));
            };
        }
        internal static void Test()
        {
            var gesture=new LibraryGesture();var start=new Point(8,8);
            var far=new Point(start.X+SystemParameters.MinimumHorizontalDragDistance+5,start.Y);
            if(gesture.StartDrag(far))throw new Exception("A sidebar tile accepted a press started elsewhere.");
            gesture.Press(start);
            if(gesture.StartDrag(start) || !gesture.Release(true) || gesture.Release(true))throw new Exception("A sidebar click must add once.");
            gesture.Press(start);
            if(!gesture.StartDrag(far) || gesture.Release(true) || gesture.StartDrag(far))throw new Exception("A sidebar drag must leave adding to the drop target.");
            gesture.Press(start);gesture.Cancel();
            if(gesture.Release(true))throw new Exception("A canceled sidebar press must leave the layout unchanged.");
        }
    }
}
