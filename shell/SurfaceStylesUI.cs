using System;
using System.Collections.Generic;
using System.Drawing;
using System.IO;
using System.Linq;
using System.Threading.Tasks;
using System.Windows.Forms;
using DesktopStudio.Chrome;

namespace DesktopStudio.Shell
{
    sealed class SurfaceStylesForm : StudioForm
    {
        static readonly string[] kinds={"start","notifications","indicators","quick-settings"};
        static readonly string[] names={"Start menu","Notifications","Hardware keys","Quick Settings"};
        readonly string draftDir;
        readonly Dictionary<string,SurfaceStyle> drafts=new Dictionary<string,SurfaceStyle>();
        readonly HashSet<string> changed=new HashSet<string>();
        readonly SurfaceButton[] tabs=new SurfaceButton[kinds.Length];
        readonly List<Control> temporary=new List<Control>();
        readonly TableLayoutPanel page,body,fields;
        readonly Panel scroll;
        readonly SurfacePreview preview;
        readonly Label status;
        readonly SurfaceButton apply,prepare,restore;
        string selected;
        int statusGeneration;
        bool busy,loading,stacked,externalBackend,checkAgain,initialLayout=true;

        internal static bool Known(string surface){return Array.IndexOf(kinds,surface)>=0;}
        string PageName {get{return names[Array.IndexOf(kinds,selected)];}}
        SurfaceStyle Draft {get{return drafts[selected];}}
        static SurfaceButton ActionButton(string text,Action perform)
        {
            var button=new SurfaceButton{Text=text,AccessibleName=text,UseMnemonic=false,AutoSize=false,Height=34,Width=120,Margin=new Padding(0,0,6,0)};
            button.Click+=delegate{perform();};return button;
        }
        static Label Caption(string text)
        {
            return new Label{Text=text,AccessibleName=text,AutoSize=false,ForeColor=Surface.Muted,Dock=DockStyle.Fill,
                UseMnemonic=false,TextAlign=ContentAlignment.MiddleLeft,Margin=new Padding(0)};
        }
        static TableLayoutPanel Table(int columns)
        {
            var table=new TableLayoutPanel{ColumnCount=columns,Margin=Padding.Empty,Padding=Padding.Empty,Dock=DockStyle.Fill};
            for(int i=0;i<columns;i++)table.ColumnStyles.Add(new ColumnStyle(SizeType.Percent,100f/columns));
            return table;
        }
        public SurfaceStylesForm(string initial):this(initial,Path.Combine(Data.Root,"shell-drafts")){}
        SurfaceStylesForm(string initial,string folder)
        {
            draftDir=folder;
            Text="Windows surfaces · Desktop Studio";
            FormBorderStyle=FormBorderStyle.Sizable;MaximizeBox=true;MinimumSize=new Size(522,405);ClientSize=new Size(850,618);
            page=Table(1);page.Padding=new Padding(18,10,18,15);Controls.Add(page);
            page.RowStyles.Add(new RowStyle(SizeType.Absolute,46));page.RowStyles.Add(new RowStyle(SizeType.Absolute,46));
            page.RowStyles.Add(new RowStyle(SizeType.Percent,100));page.RowStyles.Add(new RowStyle(SizeType.AutoSize));
            page.RowStyles.Add(new RowStyle(SizeType.AutoSize));
            var heading=Caption("Windows surfaces");heading.ForeColor=Ink;heading.Font=new Font("Segoe UI Semibold",19);page.Controls.Add(heading,0,0);
            var navigation=Table(kinds.Length);navigation.Padding=new Padding(0,0,0,9);page.Controls.Add(navigation,0,1);
            for(int i=0;i<kinds.Length;i++){
                string key=kinds[i];var button=ActionButton(names[i],()=>SelectPage(key));
                button.Dock=DockStyle.Fill;button.Margin=new Padding(i==0?0:3,0,i==kinds.Length-1?0:3,0);tabs[i]=button;navigation.Controls.Add(button,i,0);
            }
            body=Table(2);page.Controls.Add(body,0,2);
            preview=new SurfacePreview{Dock=DockStyle.Fill,Margin=Padding.Empty,AccessibleRole=AccessibleRole.Graphic};
            scroll=new Panel{Dock=DockStyle.Fill,AutoScroll=true,BackColor=Surface.Base,Margin=Padding.Empty};
            fields=Table(2);fields.Dock=DockStyle.Top;fields.AutoSize=true;fields.AutoSizeMode=AutoSizeMode.GrowAndShrink;
            fields.ColumnStyles[0].Width=44;fields.ColumnStyles[1].Width=56;
            fields.Padding=new Padding(10,1,8,7);scroll.Controls.Add(fields);
            body.Controls.Add(preview,0,0);body.Controls.Add(scroll,1,0);
            status=Caption("");status.AccessibleName="Shell styling status";status.AutoSize=true;status.Padding=new Padding(0,9,0,8);page.Controls.Add(status,0,3);
            var actions=new FlowLayoutPanel{FlowDirection=FlowDirection.LeftToRight,WrapContents=true,Dock=DockStyle.Fill,AutoSize=true,Margin=Padding.Empty};
            apply=ActionButton("Apply style",()=>Perform(()=>SurfaceStyles.Apply(Draft)));apply.Prominent=true;actions.Controls.Add(apply);
            var export=ActionButton("Export JSON…",Export);actions.Controls.Add(export);
            restore=ActionButton("Restore previous",()=>Perform(()=>SurfaceStyles.Restore(selected)));restore.Width=134;actions.Controls.Add(restore);
            prepare=ActionButton("Set up styling…",Prepare);prepare.Width=132;actions.Controls.Add(prepare);
            page.Controls.Add(actions,0,4);
            body.SizeChanged+=delegate{LayoutBody();};
            SelectPage(initial);
            Shown+=delegate{
                var work=Screen.FromControl(this).WorkingArea;
                if(Width>work.Width || Height>work.Height){Size=new Size(Math.Min(Width,work.Width),Math.Min(Height,work.Height));CenterToScreen();}
                ReadAvailability(null);
            };
            FormClosing+=delegate(object o,FormClosingEventArgs e){
                if(busy && e.CloseReason==CloseReason.UserClosing){e.Cancel=true;return;}
                foreach(var key in changed.ToArray())SaveDraft(key);
            };
        }
        void LayoutBody()
        {
            if(body==null || preview==null || scroll==null)return;
            double scale=Font.Height/17.0;
            bool narrow=body.ClientSize.Width<620*scale;
            if(!initialLayout && narrow==stacked)return;
            initialLayout=false;stacked=narrow;
            body.SuspendLayout();
            if(narrow){
                body.ColumnStyles[0].Width=100;body.ColumnStyles[1].Width=0;
                body.RowStyles.Clear();body.RowStyles.Add(new RowStyle(SizeType.Percent,35));body.RowStyles.Add(new RowStyle(SizeType.Percent,65));
                body.SetCellPosition(scroll,new TableLayoutPanelCellPosition(0,1));
            }else{
                body.RowStyles.Clear();body.RowStyles.Add(new RowStyle(SizeType.Percent,100));
                body.SetCellPosition(scroll,new TableLayoutPanelCellPosition(1,0));
                body.ColumnStyles[0].Width=43;body.ColumnStyles[1].Width=57;
            }
            body.ResumeLayout();
        }
        SurfaceStyle LoadDraft(string key)
        {
            string file=Path.Combine(draftDir,key+".json");
            try{
                if(File.Exists(file) && new FileInfo(file).Length<=128*1024){
                    var saved=Data.Json.Deserialize<SurfaceStyle>(File.ReadAllText(file));
                    if(saved!=null && saved.Surface==key && Presets.Names.Take(4).Contains(saved.Preset)){
                        SurfaceStyles.Export(saved);return saved;
                    }
                }
            }catch(IOException){}catch(UnauthorizedAccessException){}catch(ArgumentException){}catch(InvalidOperationException){}
            return SurfaceStyles.Defaults(key,"Midnight");
        }
        void SaveDraft(string key)
        {
            try{SurfaceStyles.Export(drafts[key]);Data.Atomic(Path.Combine(draftDir,key+".json"),Data.Json.Serialize(drafts[key]));changed.Remove(key);}
            catch(Exception e){status.Text="Could not save the "+names[Array.IndexOf(kinds,key)]+" draft. "+e.Message;}
        }
        void SelectPage(string key)
        {
            if(busy || !Known(key) || key==selected)return;
            selected=key;if(!drafts.ContainsKey(key))drafts.Add(key,LoadDraft(key));
            checkAgain=false;
            for(int i=0;i<tabs.Length;i++){
                tabs[i].Selected=kinds[i]==key;tabs[i].AccessibleDescription=tabs[i].Selected?"Selected surface":"";tabs[i].Invalidate();
            }
            BuildFields();
            if(Visible)ReadAvailability(null);
        }
        void Edited()
        {
            if(loading)return;
            changed.Add(selected);preview.UpdateStyle(Draft);
        }
        void AddRow(string title,Control input)
        {
            int row=fields.RowCount++;fields.RowStyles.Add(new RowStyle(SizeType.AutoSize));
            var label=Caption(title);label.ForeColor=Ink;label.MinimumSize=new Size(0,29);label.Margin=new Padding(0,3,4,3);
            fields.Controls.Add(label,0,row);temporary.Add(label);
            input.Margin=new Padding(0,3,0,3);input.Anchor=AnchorStyles.Left|AnchorStyles.Right;input.AccessibleName=title;
            fields.Controls.Add(input,1,row);temporary.Add(input);
        }
        void FullRow(Control input)
        {
            int row=fields.RowCount++;fields.RowStyles.Add(new RowStyle(SizeType.AutoSize));
            fields.Controls.Add(input,0,row);fields.SetColumnSpan(input,2);temporary.Add(input);
        }
        void ColorRow(string title,string value,Action<string> set)
        {
            var swatch=new SurfaceSwatch(title,value);
            swatch.Click+=delegate{
                using(var picker=new ColorDialog{FullOpen=true,Color=ColorTranslator.FromHtml(swatch.Hex)}){
                    if(picker.ShowDialog(this)!=DialogResult.OK)return;
                    string hex=String.Format("#{0:X2}{1:X2}{2:X2}",picker.Color.R,picker.Color.G,picker.Color.B);
                    swatch.SetColor(hex);set(hex);Edited();
                }
            };AddRow(title,swatch);
        }
        void NumberRow(string title,int value,int min,int max,Action<int> set)
        {
            var number=new NumericUpDown{Minimum=min,Maximum=max,Value=value,BackColor=Surface.Raised,ForeColor=Ink,BorderStyle=BorderStyle.FixedSingle,
                Width=96,TextAlign=HorizontalAlignment.Left};
            number.ValueChanged+=delegate{set((int)number.Value);Edited();};AddRow(title,number);
        }
        void CheckRow(string title,bool value,Action<bool> set)
        {
            var check=new CheckBox{Text=title,AccessibleName=title,AutoSize=true,ForeColor=Ink,BackColor=Surface.Base,Checked=value,Margin=new Padding(0,4,0,4)};
            check.CheckedChanged+=delegate{set(check.Checked);Edited();};FullRow(check);
        }
        void BuildFields()
        {
            fields.SuspendLayout();loading=true;
            try{
                fields.Controls.Clear();foreach(var old in temporary)old.Dispose();temporary.Clear();fields.RowStyles.Clear();fields.RowCount=0;
                scroll.AutoScrollPosition=Point.Empty;
                var preset=ActionButton(Draft.Preset+"  ▾",()=>{});
                preset.AccessibleRole=AccessibleRole.ButtonDropDown;
                preset.Click+=delegate{
                    var menu=new ContextMenuStrip{ShowImageMargin=false,BackColor=Surface.Panel,ForeColor=Ink,Font=Font};
                    foreach(string name in Presets.Names.Take(4)){
                        var item=new ToolStripMenuItem(name){Checked=name==Draft.Preset};
                        item.Click+=delegate{drafts[selected]=SurfaceStyles.Defaults(selected,name);changed.Add(selected);BuildFields();};menu.Items.Add(item);
                    }
                    menu.Closed+=(s,e)=>menu.Dispose();menu.Show(preset,new Point(0,preset.Height));
                };AddRow("Preset",preset);
                ColorRow("Background",Draft.Background,v=>Draft.Background=v);ColorRow("Border",Draft.Border,v=>Draft.Border=v);
                ColorRow("Text",Draft.Foreground,v=>Draft.Foreground=v);ColorRow("Accent",Draft.Accent,v=>Draft.Accent=v);
                NumberRow("Corner radius",Draft.Radius,0,64,v=>Draft.Radius=v);
                NumberRow("Opacity (%)",Draft.Opacity,0,100,v=>Draft.Opacity=v);
                NumberRow("Padding",Draft.Padding,0,32,v=>Draft.Padding=v);
                if(selected=="start"){
                    NumberRow("Pinned columns",Draft.PinnedColumns,0,16,v=>Draft.PinnedColumns=v);
                    var info=Caption("On redesigned Start, 0 uses Windows’ column count.");info.AutoSize=true;info.Dock=DockStyle.None;info.Margin=new Padding(0,2,0,5);FullRow(info);
                    CheckRow("Show search",!Draft.HideSearch,v=>Draft.HideSearch=!v);
                    CheckRow("Show app names",!Draft.HideLabels,v=>Draft.HideLabels=!v);
                    CheckRow("Show Recommended",!Draft.HideRecommended,v=>Draft.HideRecommended=!v);
                }else if(selected=="notifications"){
                    CheckRow("Show calendar",!Draft.HideCalendar,v=>Draft.HideCalendar=!v);
                    CheckRow("Show focus controls",!Draft.HideFocus,v=>Draft.HideFocus=!v);
                }else{
                    NumberRow("Meter thickness",Draft.MeterThickness,2,16,v=>Draft.MeterThickness=v);
                    if(selected=="quick-settings"){
                        CheckRow("Show tile labels",!Draft.HideLabels,v=>Draft.HideLabels=!v);
                        CheckRow("Show media controls",!Draft.HideMedia,v=>Draft.HideMedia=!v);
                    }
                }
                var advanced=ActionButton("Advanced style rules…",EditRules);
                advanced.Width=175;advanced.Margin=new Padding(0,8,0,4);FullRow(advanced);
                preview.UpdateStyle(Draft);
            }finally{loading=false;fields.ResumeLayout(true);}
        }
        void EditRules()
        {
            using(var editor=new Form()){
                Surface.ThemeWindow(editor);editor.Font=Font;editor.StartPosition=FormStartPosition.CenterParent;
                editor.Text="Advanced style rules · "+PageName;editor.ClientSize=new Size(545,340);editor.MinimumSize=new Size(370,240);
                var layout=Table(1);layout.Padding=new Padding(16);editor.Controls.Add(layout);
                layout.RowStyles.Add(new RowStyle(SizeType.AutoSize));layout.RowStyles.Add(new RowStyle(SizeType.Percent,100));layout.RowStyles.Add(new RowStyle(SizeType.AutoSize));
                var help=Caption("Add Windhawk target and styles rules as a JSON array. They apply after the controls in this editor.");help.AutoSize=true;help.Padding=new Padding(0,0,0,8);layout.Controls.Add(help,0,0);
                var text=new TextBox{Text=Draft.ExtraRules??"",AcceptsReturn=true,AcceptsTab=true,Multiline=true,ScrollBars=ScrollBars.Both,WordWrap=false,
                    Dock=DockStyle.Fill,BackColor=Surface.Panel,ForeColor=Ink,Font=new Font("Consolas",10),AccessibleName="Style rules JSON",MaxLength=65536};
                layout.Controls.Add(text,0,1);
                var buttons=new FlowLayoutPanel{FlowDirection=FlowDirection.RightToLeft,AutoSize=true,Dock=DockStyle.Fill,Padding=new Padding(0,8,0,0)};
                var save=ActionButton("Use rules",delegate{
                    string previous=Draft.ExtraRules;Draft.ExtraRules=text.Text.Trim();
                    try{SurfaceStyles.Export(Draft);Edited();editor.DialogResult=DialogResult.OK;}
                    catch(Exception e){Draft.ExtraRules=previous;MessageBox.Show(editor,e.Message,"Check style rules",MessageBoxButtons.OK,MessageBoxIcon.Warning);}
                });save.Prominent=true;buttons.Controls.Add(save);
                var cancel=ActionButton("Cancel",()=>editor.DialogResult=DialogResult.Cancel);editor.CancelButton=cancel;buttons.Controls.Add(cancel);
                layout.Controls.Add(buttons,0,2);editor.ShowDialog(this);
            }
        }
        void Export()
        {
            using(var dialog=new SaveFileDialog{Filter="Windhawk settings (*.json)|*.json",FileName=selected+"-"+Draft.Preset.ToLowerInvariant()+".json",Title="Export "+PageName+" style"}){
                if(dialog.ShowDialog(this)!=DialogResult.OK)return;
                try{Data.Atomic(dialog.FileName,Data.Json.Serialize(SurfaceStyles.Export(Draft)));status.Text="Exported settings for "+SurfaceStyles.ModuleName(selected)+".";}
                catch(Exception e){status.Text=e.Message;}
            }
        }
        void Prepare()
        {
            if(checkAgain){checkAgain=false;ReadAvailability(null);return;}
            if(externalBackend){
                try{
                    Execute("https://windhawk.net/mods/"+SurfaceStyles.Module(selected),"");
                    checkAgain=true;prepare.Text=prepare.AccessibleName="Check again";
                    status.Text="Install "+SurfaceStyles.ModuleName(selected)+" in Windhawk, then check again.";
                }catch(Exception e){status.Text=e.GetBaseException().Message;}
                return;
            }
            string message="Set up "+SurfaceStyles.ModuleName(selected)+" in Desktop Studio’s portable Windhawk backend? The module is enabled when you apply a style.";
            if(MessageBox.Show(this,message,"Set up Windows styling",MessageBoxButtons.OKCancel,MessageBoxIcon.Information)==DialogResult.OK)
                Perform(()=>SurfaceStyles.Prepare(selected));
        }
        async void ReadAvailability(string notice)
        {
            int generation=++statusGeneration;string key=selected;bool ready=false;
            apply.Enabled=false;prepare.Enabled=false;restore.Enabled=false;
            string state;bool external=false;
            if(notice==null)status.Text="Checking "+SurfaceStyles.ModuleName(key)+"…";
            try{state=await Task.Run(delegate{
                string cli=Styler.FindCli();external=cli!=null && !String.Equals(cli,PortableBackend.Cli,StringComparison.OrdinalIgnoreCase);
                return SurfaceStyles.Status(key,out ready);
            });}
            catch(Exception e){state=e.Message;}
            if(IsDisposed || generation!=statusGeneration)return;
            apply.Enabled=ready;prepare.Enabled=SurfaceStyles.Supported && !ready;
            externalBackend=external;prepare.Text=prepare.AccessibleName=external?"Open module page":"Set up styling…";
            restore.Enabled=SurfaceStyles.Supported;
            status.Text=String.IsNullOrWhiteSpace(notice)?state:notice+"  "+state;
        }
        async void Perform(Func<string> operation)
        {
            if(busy)return;busy=true;++statusGeneration;page.Enabled=false;status.Text="Updating "+PageName+"…";
            string result;
            try{result=await Task.Run(operation);SaveDraft(selected);}
            catch(Exception e){result=e.Message;}
            finally{busy=false;if(!IsDisposed)page.Enabled=true;}
            if(!IsDisposed)ReadAvailability(result);
        }
        internal static void Test()
        {
            string folder=Path.Combine(Path.GetTempPath(),"DesktopStudio-surfaces-"+Guid.NewGuid().ToString("N"));
            try{
                using(var form=new SurfaceStylesForm("start",folder)){
                    form.Draft.Radius=17;form.Edited();form.SaveDraft("start");form.SelectPage("notifications");form.SelectPage("indicators");
                    if(form.Draft.Surface!="indicators" || !form.tabs[2].Selected)throw new InvalidOperationException("Surface selection failed.");
                    form.SelectPage("start");if(form.Draft.Radius!=17)throw new InvalidOperationException("Switching surfaces lost the draft.");
                    foreach(string kind in kinds){form.SelectPage(kind);using(var bmp=new Bitmap(280,330)){form.preview.Size=bmp.Size;form.preview.DrawToBitmap(bmp,new Rectangle(Point.Empty,bmp.Size));}}
                }
                using(var reopened=new SurfaceStylesForm("start",folder)){if(reopened.Draft.Radius!=17)throw new InvalidOperationException("Surface draft did not round trip.");}
            }finally{if(Directory.Exists(folder)){foreach(string file in Directory.GetFiles(folder))File.Delete(file);Directory.Delete(folder);}}
        }
    }
}
