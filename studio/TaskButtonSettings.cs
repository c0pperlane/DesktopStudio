using System;
using System.Globalization;
using System.Linq;
using Json=System.Collections.Generic.Dictionary<string,object>;

namespace DesktopStudio
{
    internal sealed partial class Editor
    {
        void TaskButtonSettings(Json[] tasks,int total)
        {
            if(tasks.Length==0)return;
            Section("Task buttons");
            Action<string,string,string[],string[]> choice=(title,key,values,labels)=>
                MergedChoice(title,tasks,total,labels,w=>Array.IndexOf(values,Format.S(w,key,values[0])),
                    (w,index)=>w[key]=values[index]);
            // "Auto" keeps a window visible after it moves to a display that has no taskbar of its own.
            choice("Show windows from","taskWindows",Format.TaskWindowScopes,new[]{"This display + displays without a taskbar","This display only","All displays"});
            choice("Button content","taskButtonStyle",Format.TaskButtonStyles,new[]{"Icons and names","Icons only","Names only"});
            // Names, alone or beside their icons, can be aligned; icons-only buttons centre themselves.
            var named=tasks.Where(w=>Format.S(w,"taskButtonStyle","icon-label")!="icon").ToArray();
            MergedChoice("Label alignment",named,total,new[]{"Center","Left","Right"},
                w=>Array.IndexOf(Format.TaskLabelAlignments,Format.S(w,"taskLabelAlignment","center")),
                (w,index)=>w["taskLabelAlignment"]=Format.TaskLabelAlignments[index]);
            // 0 means no limit; otherwise names end in "…" and buttons stop growing at the given width.
            Action<string,string,int,int> optional=(title,key,min,max)=>
                MergedText(title,named,total,w=>Format.N(w,key,0).ToString(CultureInfo.InvariantCulture),
                    (w,v)=>{int n=Int32.Parse(v,CultureInfo.InvariantCulture);if(n==0)w.Remove(key);else w[key]=n;},
                    v=>v.Trim()=="0"?null:IntegerError(title,v,min,max));
            optional("Name length limit (characters, 0 = none)","taskLabelMaxChars",4,64);
            optional("Button width limit (DIP, 0 = automatic)","taskButtonMaxWidth",48,400);
            var icons=tasks.Where(w=>Format.S(w,"taskButtonStyle","icon-label")!="label").ToArray();
            MergedNumber("Icon size (DIP)","taskIconSize",icons,total,12,32,16);
            choice("Active indicator","taskIndicator",Format.TaskIndicators,new[]{"Underline","Dot","None"});
            choice("Window list","taskMenuDetail",Format.TaskMenuDetails,new[]{"Window titles","Titles and window state"});
            choice("Window list spacing","taskMenuDensity",Format.TaskMenuDensities,new[]{"Comfortable","Compact"});
        }
    }
}
