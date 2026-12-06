using System;
using System.Collections.Generic;
using System.Linq;
using System.IO;
using System.Windows.Threading;
using System.Windows;
using System.Windows.Automation;
using System.Windows.Controls;

namespace DesktopStudio
{
    internal sealed partial class Editor
    {
        static IEnumerable<ComboBox> MediaChoices(DependencyObject parent)
        {
            foreach(var child in LogicalTreeHelper.GetChildren(parent).OfType<DependencyObject>()){
                var choice=child as ComboBox;
                if(choice!=null)yield return choice;
                else foreach(var nested in MediaChoices(child))yield return nested;
            }
        }

        internal void TestMergedMedia()
        {
            TestMediaReadAfterUnlock();
            var wave=Format.Widget("visualizer","desktop","left",200,100);
            var bars=Format.Widget("visualizer","desktop","left",200,100);
            var clock=Format.Widget("clock","desktop","left",200,100);
            var other=Format.Widget("visualizer","desktop","left",200,100);
            wave["visualizerMode"]="waveform";
            layout=Format.Preset(Format.Presets[0]);
            var list=Format.Widgets(layout);list.Clear();
            foreach(var item in new[]{wave,bars,clock,other})list.Add(item);
            string original=Format.JsonText(layout);
            SetSelectedIds(new[]{Format.S(clock,"id"),Format.S(wave,"id"),Format.S(bars,"id")});
            var choices=MediaChoices(Side).ToArray();
            if(!MediaSelected || choices.Count(c=>AutomationProperties.GetName(c)=="Audio output")!=1)
                throw new Exception("Multi-selection must expose the shared audio output exactly once.");
            var display=choices.Single(c=>AutomationProperties.GetName(c)=="Display style");
            int before=history.Count;
            display.SelectedItem="Waveform";
            if(Format.S(bars,"visualizerMode")!="waveform" || clock.ContainsKey("visualizerMode") ||
               other.ContainsKey("visualizerMode") || history.Count!=before+1)
                throw new Exception("Changing visualizer style must touch only selected visualizers in one edit.");
            Undo();
            if(Format.JsonText(layout)!=original || SelectedWidgets.Length!=3)
                throw new Exception("Undo must restore individual styles and retain the selection.");
        }
        void TestMediaReadAfterUnlock()
        {
            bool hadFolder=Directory.Exists(MediaFolder);
            Directory.CreateDirectory(MediaFolder);
            var file=Path.Combine(MediaFolder,"state.json");
            var backup=File.Exists(file)?File.ReadAllBytes(file):null;
            var oldState=mediaState;var oldSignature=mediaSignature;
            mediaDebounce=new DispatcherTimer();
            try {
                File.WriteAllText(file,"{\"title\":\"Next recording\"}");
                using (var locked=File.Open(file,FileMode.Open,FileAccess.ReadWrite,FileShare.None)) {
                    ReadInspectorSnapshot();
                    if(!mediaDebounce.IsEnabled)throw new Exception("The inspector abandoned a locked player update.");
                }
                ReadInspectorSnapshot();
                if(mediaDebounce.IsEnabled || Format.S(mediaState,"title")!="Next recording")
                    throw new Exception("The inspector failed to recover the new recording after unlock.");
            } finally {
                StopMediaWatch();mediaState=oldState;mediaSignature=oldSignature;
                if(backup==null)File.Delete(file);else File.WriteAllBytes(file,backup);
                if(!hadFolder)Directory.Delete(MediaFolder);
            }
        }
    }
}
