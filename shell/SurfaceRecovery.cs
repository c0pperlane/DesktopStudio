using System;
using System.Collections.Generic;
using System.Globalization;
using System.IO;
using System.Linq;
using System.Text.RegularExpressions;

namespace DesktopStudio.Shell
{
    sealed partial class Journal
    {
        public sealed class ModuleSnapshot
        {
            public string cli {get;set;} public bool enabled {get;set;}
            public Dictionary<string,object> original {get;set;} public Dictionary<string,object> applied {get;set;}
            public Dictionary<string,object> beforeWrite {get;set;}
            public Dictionary<string,object> taskbar {get;set;}
            public Dictionary<string,object> surface {get;set;}
            public Dictionary<string,object> quickSettings {get;set;}
        }
        Dictionary<string,ModuleSnapshot> records=new Dictionary<string,ModuleSnapshot>();
        public Dictionary<string,ModuleSnapshot> modules {get{return records;}set{records=value??new Dictionary<string,ModuleSnapshot>();}}

        static Styler Backend(string id,string recorded=null)
        {
            if(recorded==null)return new Styler(Styler.FindCli(),id);
            string external=Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.ProgramFiles),"Windhawk","windhawk-cli.exe");
            string adjacent=Path.Combine(AppDomain.CurrentDomain.BaseDirectory,"shell-backend","windhawk-cli.exe");
            if(!new[]{PortableBackend.Cli,external,adjacent}.Contains(recorded,StringComparer.OrdinalIgnoreCase) || !File.Exists(recorded))
                throw new InvalidOperationException("The Windhawk installation which applied the style is unavailable.");
            return new Styler(recorded,id);
        }
        void MigrateTaskbar()
        {
            if(originalStyle==null)return;
            string cli=Styler.FindCli();
            if(savedPrivate)cli=PortableBackend.Cli;
            if(cli==null || (String.Equals(cli,PortableBackend.Cli,StringComparison.OrdinalIgnoreCase)!=savedPrivate))
                throw new InvalidOperationException("Restore the original Windhawk integration to recover the previous taskbar settings.");
            var backend=Backend(PortableBackend.Mod,cli);
            modules[PortableBackend.Mod]=new ModuleSnapshot{cli=cli,enabled=originalEnabled??backend.Enabled(),
                taskbar=appliedStyle,applied=appliedStyle,original=originalStyle};
            originalEnabled=null;originalStyle=appliedStyle=null;savedPrivate=false;Save();
        }
        static readonly Regex StyleKey=new Regex(@"^controlStyles\[(\d+)\](\..+)$");
        static Dictionary<string,object> Compose(ModuleSnapshot state)
        {
            var baseline=state.taskbar??state.original;
            var layers=new[]{state.surface,state.quickSettings}.Where(layer=>layer!=null).ToArray();
            if(layers.Length==0)return new Dictionary<string,object>(baseline);
            // Windhawk ends its target list at the first empty row. Insert ahead of that
            // sentinel and retain everything following it for an exact restore.
            int first=0;
            while(!String.IsNullOrEmpty(Data.Text(baseline,"controlStyles["+first.ToString(CultureInfo.InvariantCulture)+"].target")))first++;
            int count=layers.Sum(layer=>layer.Keys.Count(k=>k.EndsWith(".target",StringComparison.Ordinal)));
            var result=new Dictionary<string,object>();
            foreach(var item in baseline){
                Match m=StyleKey.Match(item.Key);
                int index=m.Success?Int32.Parse(m.Groups[1].Value,CultureInfo.InvariantCulture):-1;
                if(index>=first)result["controlStyles["+checked(index+count).ToString(CultureInfo.InvariantCulture)+"]"+m.Groups[2].Value]=item.Value;
                else result[item.Key]=item.Value;
            }
            foreach(var layer in layers){
                foreach(var item in layer){
                    Match m=StyleKey.Match(item.Key);
                    int index=Int32.Parse(m.Groups[1].Value,CultureInfo.InvariantCulture);
                    result["controlStyles["+checked(index+first).ToString(CultureInfo.InvariantCulture)+"]"+m.Groups[2].Value]=item.Value;
                }
                first+=layer.Keys.Count(k=>k.EndsWith(".target",StringComparison.Ordinal));
            }
            return result;
        }
        static void CheckCurrent(ModuleSnapshot record,Dictionary<string,object> current)
        {
            if(Presets.Same(current,record.applied) || Presets.Same(current,record.original) ||
               (record.beforeWrite!=null && Presets.Same(current,record.beforeWrite)))return;
            throw new InvalidOperationException("These settings have changed in Windhawk. Studio preserved those edits and the recovery snapshot.");
        }
        void WriteModule(string id,Styler backend,ModuleSnapshot record,Dictionary<string,object> current)
        {
            bool final=record.taskbar==null && record.surface==null && record.quickSettings==null;
            var next=Compose(record);
            backend.Write(next,true);
            record.beforeWrite=current;record.applied=next;modules[id]=record;Save();
            if(!Presets.Same(current,next))backend.Write(next,false);
            if(!Presets.Same(next,backend.Read()))throw new InvalidOperationException("Windhawk did not confirm the requested settings.");
            backend.Enable(final?record.enabled:true);
            if(final)modules.Remove(id);else record.beforeWrite=null;
            Save();
        }
        internal bool ChangeModule(string surface,Dictionary<string,object> rules)
        {
            MigrateTaskbar();
            string id=SurfaceStyles.Module(surface);
            ModuleSnapshot record;modules.TryGetValue(id,out record);
            if(rules==null && (record==null || (surface=="taskbar"?record.taskbar:surface=="quick-settings"?record.quickSettings:record.surface)==null) &&
                (record==null || record.beforeWrite==null))return false;
            var backend=Backend(id,record==null?null:record.cli);
            var current=backend.Read();
            if(record==null)record=new ModuleSnapshot{cli=backend.cli,original=current,applied=current,enabled=backend.Enabled()};
            else CheckCurrent(record,current);
            if(surface=="taskbar")record.taskbar=rules==null?null:Presets.Combine(record.original,rules);
            else if(surface=="quick-settings")record.quickSettings=rules;
            else record.surface=rules;
            WriteModule(id,backend,record,current);
            return true;
        }
        void RestoreModule(string id)
        {
            var record=modules[id];var backend=Backend(id,record.cli);
            var current=backend.Read();CheckCurrent(record,current);
            record.surface=null;record.taskbar=null;record.quickSettings=null;WriteModule(id,backend,record,current);
        }
        internal static void TestLayers()
        {
            var original=new Dictionary<string,object>{{"theme","MyTheme"},{"unrelated",5},{"controlStyles[0].target","Original"},
                {"controlStyles[0].styles[0]","Width=35"},{"controlStyles[1].target",""},{"controlStyles[1].styles[0]",""}};
            var record=new ModuleSnapshot{original=original};
            var indicators=new Dictionary<string,object>{{"controlStyles[0].target","Grid#ConfirmatorMainGrid"},{"controlStyles[0].styles[0]","CornerRadius=22"}};
            record.surface=indicators;
            var first=Compose(record);
            if(Data.Text(first,"controlStyles[1].target")!="Grid#ConfirmatorMainGrid" || Data.Text(first,"theme")!="MyTheme" || !first.ContainsKey("controlStyles[2].target"))
                throw new Exception("Indicator rules must precede the first empty rule and retain baseline rules.");
            record.taskbar=Presets.Combine(original,Presets.Get("Orbit"));
            var combined=Compose(record);
            if(!combined.ContainsValue("Grid#ConfirmatorMainGrid") || Data.Text(combined,"theme")!="DockLike")throw new Exception("Taskbar and indicator rules must coexist.");
            record.taskbar=null;
            if(!Presets.Same(first,Compose(record)))throw new Exception("Restoring the taskbar must retain indicator styling.");
            record.surface=null;
            if(!Presets.Same(original,Compose(record)))throw new Exception("Restoring indicators must restore the underlying module.");
            record.applied=first;record.beforeWrite=combined;CheckCurrent(record,combined);
            bool rejected=false;try{CheckCurrent(record,new Dictionary<string,object>{{"theme","External change"}});}catch(InvalidOperationException){rejected=true;}
            if(!rejected)throw new Exception("An external style edit was accepted as owned.");
        }
    }
}
