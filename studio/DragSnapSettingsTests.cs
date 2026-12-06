using System;
using System.IO;
using System.Linq;
using System.Windows.Controls;
using Json = System.Collections.Generic.Dictionary<string, object>;

namespace DesktopStudio
{
    internal sealed partial class Editor
    {
        internal void TestDragSnapSettings()
        {
            var saved=Format.JsonText(layout);
            var oldHistory=history.ToArray();
            var previousMode=mode;
            var previousSelected=selectedIds.ToArray();
            try
            {
                layout.Remove("dragSnap");
                selected="";mode="layout";Refresh();
                var defaults=Format.DragSnapping(layout);
                if(!defaults.Enabled || !defaults.Edges || !defaults.Centers || defaults.Reference!="work" ||
                   !defaults.Paddings.SequenceEqual(new[]{16,32}) || layout.ContainsKey("dragSnap"))
                    throw new Exception("Opening snap settings changed an older layout.");
                var input=MergedControl<TextBox>("Edge paddings (DIP)");
                if(input.Text!="16, 32")throw new Exception("The inspector did not show both default guides.");
                MergedControl<ComboBox>("Reference area").SelectedIndex=1;
                CommitSnapPaddings("36, 12,36");
                var parsed=Format.Parse(File.ReadAllText(path));
                var snap=Format.DragSnapping(parsed);
                if(snap.Reference!="screen" || !snap.Paddings.SequenceEqual(new[]{12,36}))
                    throw new Exception("Custom snap settings did not persist.");
                string good=File.ReadAllText(path);
                foreach(string invalid in new[]{"24,","0","-1","8193","8.5","8 9"})
                {
                    CommitSnapPaddings(invalid);
                    if(File.ReadAllText(path)!=good)throw new Exception("Invalid snap input replaced saved paddings.");
                }
                CommitSnapPaddings("");
                if(Format.DragSnapping(layout).Paddings.Length!=0)throw new Exception("Clearing the input retained inset guides.");
                Undo();
                if(!Format.DragSnapping(layout).Paddings.SequenceEqual(snap.Paddings))
                    throw new Exception("Undo did not restore the padding guides.");
                foreach(var invalid in new object[]{false,new Json{{"edges",1}},new Json{{"reference","window"}},
                    new Json{{"paddings",new[]{0}}},new Json{{"paddings","16,32"}},new Json{{"paddings",new[]{.5}}},
                    new Json{{"paddings",Enumerable.Range(1,17).ToArray()}}})
                {
                    parsed["dragSnap"]=invalid;
                    try{Format.Parse(Format.JsonText(parsed));}catch(FormatException){continue;}
                    throw new Exception("Invalid drag snap settings were accepted.");
                }
                parsed.Remove("dragSnap");
                Format.Each(parsed).First()["positionReference"]="invalid";
                try{Format.Parse(Format.JsonText(parsed));}catch(FormatException){return;}
                throw new Exception("Invalid widget positioning reference was accepted.");
            }
            finally
            {
                layout=Format.Parse(saved);history.Clear();history.AddRange(oldHistory);
                selectedIds.Clear();selectedIds.UnionWith(previousSelected);mode=previousMode;Save();Refresh();
            }
        }
    }
}
