using System;
using System.Collections;
using System.Collections.Generic;
using System.Diagnostics;
using System.Drawing;
using System.IO;
using System.Linq;
using System.Net;
using System.Threading.Tasks;
using System.Windows.Forms;
using DesktopStudio.Chrome;

namespace DesktopStudio.Addons {
public sealed class Browser:Form {
    readonly Color bg=Surface.Base,panel=Surface.Panel,ink=Surface.Text;
    readonly FlowLayoutPanel tabs=new FlowLayoutPanel();
    readonly ListBox list=new ListBox();
    readonly Label details=new Label(),status=new Label(),empty=new Label();
    readonly ProgressBar progress=new ProgressBar();
    readonly FlowLayoutPanel actions=new FlowLayoutPanel();
    string currentTab="Isolated";
    readonly Dictionary<string,string> packagePaths=new Dictionary<string,string>();
    readonly Dictionary<string,string> remoteFolders=new Dictionary<string,string>(), remoteUrls=new Dictionary<string,string>();
    string catalogRoot=Path.Combine(Files.Bin,"catalog"),remoteBase; Settings settings; bool busy;
    readonly List<Package> entries=new List<Package>();
    Button applyButton;
    public Browser(){
        Text="Desktop Studio · Addons";ClientSize=new Size(788,526);MinimumSize=new Size(655,445);
        StartPosition=FormStartPosition.CenterScreen;AutoScaleDimensions=new SizeF(96,96);AutoScaleMode=AutoScaleMode.Dpi;
        Surface.ThemeWindow(this);Font=Surface.TextFont(10);
        settings=Files.Load();
        var stack=new TableLayoutPanel{Dock=DockStyle.Fill,Padding=new Padding(20,13,20,11),ColumnCount=1,RowCount=6};
        stack.RowStyles.Add(new RowStyle(SizeType.Absolute,48));stack.RowStyles.Add(new RowStyle(SizeType.Absolute,48));
        stack.RowStyles.Add(new RowStyle(SizeType.Percent,100));stack.RowStyles.Add(new RowStyle(SizeType.Absolute,48));
        stack.RowStyles.Add(new RowStyle(SizeType.Absolute,82));stack.RowStyles.Add(new RowStyle(SizeType.Absolute,24));Controls.Add(stack);
        stack.Controls.Add(new Label{Text="Addons",Dock=DockStyle.Fill,TextAlign=ContentAlignment.MiddleLeft,Font=Surface.SemiboldFont(20),ForeColor=ink});
        tabs.Dock=DockStyle.Fill;tabs.Margin=Padding.Empty;tabs.WrapContents=false;stack.Controls.Add(tabs);
        var catalogWell=new SurfacePanel{Dock=DockStyle.Fill,Padding=new Padding(10),Margin=new Padding(0,3,0,4)};stack.Controls.Add(catalogWell);
        list.Dock=DockStyle.Fill;list.BackColor=panel;list.ForeColor=ink;list.BorderStyle=BorderStyle.None;list.DrawMode=DrawMode.OwnerDrawFixed;
        list.IntegralHeight=false;list.ItemHeight=56;list.AccessibleName="Addons in this catalog";list.DrawItem+=DrawPackage;
        list.FontChanged+=(s,e)=>list.ItemHeight=Math.Max(46,list.Font.Height*3);list.SelectedIndexChanged+=(s,e)=>Selection();
        // The focus ring is drawn by DrawPackage only while the list has focus, so repaint on changes.
        list.GotFocus+=(s,e)=>list.Invalidate();list.LostFocus+=(s,e)=>list.Invalidate();
        catalogWell.Controls.Add(list);
        empty.Dock=DockStyle.Fill;empty.ForeColor=Surface.Muted;empty.BackColor=panel;empty.TextAlign=ContentAlignment.MiddleCenter;empty.Padding=new Padding(20);catalogWell.Controls.Add(empty);
        details.ForeColor=Surface.Muted;details.Dock=DockStyle.Fill;details.TextAlign=ContentAlignment.MiddleLeft;details.AutoEllipsis=true;stack.Controls.Add(details);
        actions.Dock=DockStyle.Fill;actions.AutoScroll=true;actions.Margin=Padding.Empty;stack.Controls.Add(actions);
        var statusRow=new Panel{Dock=DockStyle.Fill,Margin=Padding.Empty};
        status.Dock=DockStyle.Fill;status.ForeColor=Surface.Muted;status.TextAlign=ContentAlignment.MiddleLeft;status.AutoEllipsis=true;
        progress.Dock=DockStyle.Right;progress.Width=140;progress.Style=ProgressBarStyle.Marquee;progress.MarqueeAnimationSpeed=30;progress.Visible=false;
        progress.AccessibleName="Working";
        statusRow.Controls.Add(status);statusRow.Controls.Add(progress);stack.Controls.Add(statusRow);
        BuildTabs();RefreshView();
    }
    string Tab {get{return currentTab;}}
    static void ClearControls(Control host){
        while(host.Controls.Count>0){var child=host.Controls[0];host.Controls.RemoveAt(0);child.Dispose();}
    }
    void BuildTabs(){
        ClearControls(tabs);
        var names=new List<string>{"Isolated","Installed","Experimental"};
        if(settings.allowNative)names.Add("Non-Sandboxed Extensions");
        foreach(string name in names) {
            var nav=new SurfaceButton{Text=name,Selected=name==Tab,AccessibleName=name,Height=34,
                Width=TextRenderer.MeasureText(name,Font).Width+30,Margin=new Padding(0,3,6,0)};
            nav.Click+=(s,e)=>{
                currentTab=name;
                foreach(SurfaceButton peer in tabs.Controls){peer.Selected=peer==nav;peer.Invalidate();}
                RefreshView();
            };
            tabs.Controls.Add(nav);
        }
    }
    void DrawPackage(object sender,DrawItemEventArgs e){
        if(e.Index<0||e.Index>=list.Items.Count)return;
        var m=(Manifest)list.Items[e.Index];
        bool selected=(e.State&DrawItemState.Selected)!=0;
        var g=e.Graphics;var r=e.Bounds;float dpi=g.DpiX/96f;
        int gap=(int)Math.Round(11*dpi), side=Math.Min(r.Height-10,(int)Math.Round(37*dpi));
        using(var b=new SolidBrush(panel))g.FillRectangle(b,r);
        var card=new RectangleF(r.X+1,r.Y+2,r.Width-3,r.Height-4);
        // Selection: a lighter card plus an accent bar on the left, so it does not rely on a subtle fill.
        Color fill=selected?(SystemInformation.HighContrast?SystemColors.Highlight:Color.FromArgb(58,58,58)):panel;
        Surface.PaintShape(g,card,13*dpi,fill,selected?Surface.Border:Color.Transparent);
        if(selected){
            float bar=Math.Max(3f,3f*dpi);
            Surface.PaintShape(g,new RectangleF(card.X+4*dpi,card.Y+card.Height*.22f,bar,card.Height*.56f),bar/2,
                SystemInformation.HighContrast?SystemColors.HighlightText:Surface.Accent,Color.Transparent);
        }
        int x=r.X+gap,y=r.Top+(r.Height-side)/2;
        bool theme=m.IsTheme();
        Color glyphColor=SystemInformation.HighContrast?SystemColors.HighlightText:Surface.Accent;
        Color glyphBase=SystemInformation.HighContrast?SystemColors.Highlight:Surface.Hover;
        Surface.PaintShape(g,new RectangleF(x,y,side,side),11*dpi,glyphBase,Color.Transparent);
        var flags=TextFormatFlags.SingleLine|TextFormatFlags.NoPrefix|TextFormatFlags.EndEllipsis;
        using(var iconFont=Surface.IconFont(13f))TextRenderer.DrawText(g,AppThemeAddons.IsEffect(m)?"\uE7F8":theme||AppThemeAddons.Is(m)?"\uE790":m.kind=="native"?"\uE950":"\uE74C",iconFont,new Rectangle(x,y,side,side),glyphColor,flags|TextFormatFlags.HorizontalCenter|TextFormatFlags.VerticalCenter);
        x+=side+gap;
        Color primary=SystemInformation.HighContrast&&selected?SystemColors.HighlightText:ink;
        Color secondary=SystemInformation.HighContrast&&selected?primary:Surface.Muted;
        using(var title=Surface.SemiboldFont(Font.Size))TextRenderer.DrawText(g,m.name,title,new Rectangle(x,r.Top+4,r.Right-x-gap,r.Height/2),primary,flags|TextFormatFlags.Bottom);
        string byline=m.publisher+"   ·   "+m.version;
        var lineBox=new Rectangle(x,r.Top+r.Height/2+1,r.Right-x-gap,r.Height/2-4);
        TextRenderer.DrawText(g,byline,Font,lineBox,secondary,flags|TextFormatFlags.Top);
        if(AppThemeAddons.Verified(m)){
            // A check mark and "Verified" after the byline: made and signed by Desktop Studio itself.
            int bx=x+TextRenderer.MeasureText(g,byline,Font,lineBox.Size,flags).Width+(int)Math.Round(8*dpi);
            Color badge=SystemInformation.HighContrast&&selected?primary:Surface.Accent;
            using(var mark=Surface.IconFont(Font.Size*0.85f)){
                var markSize=TextRenderer.MeasureText(g,"",mark,lineBox.Size,flags);
                TextRenderer.DrawText(g,"",mark,new Rectangle(bx,lineBox.Top+2,markSize.Width,lineBox.Height),badge,flags|TextFormatFlags.Top);
                bx+=markSize.Width;
            }
            using(var label=Surface.SemiboldFont(Font.Size*0.9f))
                TextRenderer.DrawText(g,"Verified",label,new Rectangle(bx,lineBox.Top+1,Math.Max(0,lineBox.Right-bx),lineBox.Height),badge,flags|TextFormatFlags.Top);
        }
        // Keyboard focus, in every colour mode: a 2px ring inset from the item, distinct from the selection.
        if((e.State&DrawItemState.Focus)!=0&&list.Focused){
            Surface.PaintFocusRing(g,RectangleF.Inflate(new RectangleF(r.X,r.Y,r.Width,r.Height),-1,-1),13*dpi);
            if(SystemInformation.HighContrast)e.DrawFocusRectangle();
        }
    }
    Button Button(string label,Action action){
        var b=new SurfaceButton{Text=label,AutoSize=true,AutoSizeMode=AutoSizeMode.GrowAndShrink,MinimumSize=new Size(0,34),Margin=new Padding(0,3,6,3)};
        b.Click+=(s,e)=>{try{action();}catch(Exception ex){status.Text=ex.GetBaseException().Message;}};
        actions.Controls.Add(b);return b;
    }
    // The bottom row of every dialog: the primary action plus Cancel, which Esc presses. Enter presses the
    // primary action only where no multi-line field needs it.
    internal static FlowLayoutPanel DialogButtons(Form f,SurfaceButton primary,bool enterAccepts){
        var row=new FlowLayoutPanel{Dock=DockStyle.Bottom,FlowDirection=FlowDirection.RightToLeft,WrapContents=false,AutoSize=true,AutoSizeMode=AutoSizeMode.GrowAndShrink,Padding=new Padding(0,8,0,0)};
        var cancel=new SurfaceButton{Text="Cancel",DialogResult=DialogResult.Cancel,AutoSize=true,AutoSizeMode=AutoSizeMode.GrowAndShrink,MinimumSize=new Size(96,34),Margin=new Padding(6,0,0,0)};
        primary.AutoSize=true;primary.AutoSizeMode=AutoSizeMode.GrowAndShrink;primary.MinimumSize=new Size(96,34);primary.Margin=new Padding(6,0,0,0);
        row.Controls.Add(cancel);row.Controls.Add(primary);primary.TabIndex=0;cancel.TabIndex=1;
        f.Controls.Add(row);f.CancelButton=cancel;if(enterAccepts)f.AcceptButton=primary;
        f.KeyPreview=true;
        return row;
    }
    void EmptyState(string message){empty.Text=message;empty.Visible=true;list.Visible=false;}
    void RefreshView(){
        if(busy)return;applyButton=null;list.Items.Clear();ClearControls(actions);empty.Visible=false;list.Visible=true;details.Text="";entries.Clear();packagePaths.Clear();status.Text="";
        try {
            settings=Files.Load();
            if(Tab=="Experimental"){
                EmptyState(settings.allowNative?"Native extensions are enabled for this profile.":"Native extensions run with your Windows account permissions.");
                details.Text=settings.allowNative?"The native catalog and local development tools are available.":"Enable access to the separate native catalog here.";
                Button(settings.allowNative?"Turn off native extensions":"Allow non-sandboxed extensions",ToggleNative);return;
            }
            if(Tab=="Installed"){
                foreach(var app in AppThemeAddons.All)if(AppThemeAddons.Enabled(app))list.Items.Add(app);
                foreach(var r in settings.installed.Values.OrderBy(i=>i.manifest.name))list.Items.Add(r.manifest);
                applyButton=Button("Add to desktop",AddSelected);Button("Settings",Preferences);Button("Disable",Disable);Button("Roll back",Rollback);Button("Load local package",Local);if(list.Items.Count>0)list.SelectedIndex=0;else{applyButton.Enabled=false;EmptyState("No addons installed yet.");}return;
            }
            var channel=Tab=="Isolated"?"isolated":"native";
            if(!remoteFolders.TryGetValue(channel,out catalogRoot))catalogRoot=Path.Combine(Files.Bin,"catalog");
            remoteUrls.TryGetValue(channel,out remoteBase);
            // Desktop Studio's own app themes come first in the main catalog.
            if(channel=="isolated"&&!remoteFolders.ContainsKey(channel))foreach(var app in AppThemeAddons.All){entries.Add(new Package{manifest=app});list.Items.Add(app);}
            var f=Files.Catalog(catalogRoot,channel);foreach(var x in f.packages){entries.Add(x);list.Items.Add(x.manifest);packagePaths[x.manifest.id]=Path.Combine(catalogRoot,x.file);}
            applyButton=Button("Install and add to desktop",InstallSelected);Button("Load local package",Local);Button("Open signed catalog…",Remote);
        }catch(Exception e){status.Text=e.GetBaseException().Message;Button("Use bundled catalog",()=>{string channel=Tab=="Isolated"?"isolated":"native";remoteUrls.Remove(channel);remoteFolders.Remove(channel);RefreshView();});}
        if(list.Items.Count>0)list.SelectedIndex=0;else EmptyState("No packages in this catalog.");
    }
    void Selection(){
        var m=list.SelectedItem as Manifest;
        if(applyButton!=null) {
            ((SurfaceButton)applyButton).Prominent=true;applyButton.Enabled=m!=null;
            if(m!=null)applyButton.Text=AppThemeAddons.Is(m)?(AppThemeAddons.Enabled(m)?"Apply again":"Turn on"):Tab=="Installed"?(m.IsTheme()?"Apply theme":"Add to desktop"):(m.IsTheme()?"Install and apply theme":"Install and add to desktop");
            // An effect that is on has nothing to apply again; Disable turns it off.
            if(AppThemeAddons.IsEffect(m)&&AppThemeAddons.Enabled(m)){applyButton.Text="On";applyButton.Enabled=false;}
            // One that can't run on this device says so instead of looking on (Disable still turns it off).
            string unavailable=AppThemeAddons.Unavailable(m);
            if(unavailable!=null){applyButton.Text=unavailable;applyButton.Enabled=false;}
        }
        if(m!=null)details.Text=m.description+Environment.NewLine+m.publisher+(AppThemeAddons.Verified(m)?" (verified)":"")+"  ·  "+
            (AppThemeAddons.Is(m)?(AppThemeAddons.IsEffect(m)?"effect":"app theme")+(AppThemeAddons.Enabled(m)?", on":", off")+
                (AppThemeAddons.Unavailable(m)!=null?", "+AppThemeAddons.Unavailable(m).ToLowerInvariant():""):m.IsTheme()?"isolated theme":m.kind)+"  ·  "+m.id+
            (AppThemeAddons.IsEffect(m)?Environment.NewLine+LidFoldSettings.Describe(AppThemeAddons.Enabled(m)):"")+
            (AppThemeAddons.Help(m)!=null?Environment.NewLine+AppThemeAddons.Help(m):"");
    }
    void ToggleNative(){
        settings=Files.Load();
        if(!settings.allowNative){
            using(var f=new Form{Text="Experimental native extensions",Width=530,Height=210,StartPosition=FormStartPosition.CenterParent,BackColor=bg,ForeColor=ink,Font=Font}){
                Surface.ThemeWindow(f);f.Padding=new Padding(14);var msg=new Label{Text="Native extensions can run code with your Windows account permissions. Enable this only for code and publishers you trust.",Dock=DockStyle.Top,Height=65,Padding=new Padding(10)};
                var check=new CheckBox{Text="I know what I am doing",Dock=DockStyle.Top,Height=36};var confirm=new SurfaceButton{Prominent=true,Text="Enable native extensions",Enabled=false,DialogResult=DialogResult.OK};
                check.CheckedChanged+=(s,e)=>confirm.Enabled=check.Checked;f.Controls.Add(check);f.Controls.Add(msg);DialogButtons(f,confirm,false);f.Height=230;if(f.ShowDialog(this)!=DialogResult.OK)return;
            }
        }
        settings.allowNative=!settings.allowNative;Files.Save(settings);
        BuildTabs();
        RefreshView();
    }
    bool Approve(Manifest m){
        if(!Capabilities.NeedsApproval(m))return true;
        string message=m.kind=="native"?"Run "+m.name+" from "+m.publisher+" with your Windows account permissions?":"Allow "+m.name+" from "+m.publisher+" to fetch data from "+m.endpoint+" while visible?";
        return MessageBox.Show(this,message,"Addon permissions · "+m.id,MessageBoxButtons.OKCancel,MessageBoxIcon.Warning)==DialogResult.OK;
    }
    void Preferences(){
        var m=list.SelectedItem as Manifest;if(m==null)return;
        if(!(m.capabilities??new string[0]).Contains("settings")){status.Text="This addon has no settings.";return;}
        string path=Capabilities.SettingsPath(m);
        using(var f=new Form{Text=m.name+" · settings",Width=440,Height=350,StartPosition=FormStartPosition.CenterParent,Font=Font})
        using(var field=new TextBox{Dock=DockStyle.Fill,Multiline=true,AcceptsReturn=true,ScrollBars=ScrollBars.Vertical,MaxLength=16384,BackColor=panel,ForeColor=ink,Text=File.Exists(path)?File.ReadAllText(path):"{}",
            AccessibleName=m.name+" settings (JSON)",AccessibleDescription="A JSON object. Save settings stores it; Cancel or Esc discards changes."}){
            Surface.ThemeWindow(f);f.Padding=new Padding(14);var save=new SurfaceButton{Prominent=true,Text="Save settings",DialogResult=DialogResult.OK};
            var caption=new Label{Text="Settings (JSON)",Dock=DockStyle.Top,Height=26,ForeColor=Surface.Muted,TextAlign=ContentAlignment.MiddleLeft};
            f.Controls.Add(field);f.Controls.Add(caption);DialogButtons(f,save,false);
            if(f.ShowDialog(this)!=DialogResult.OK)return;
            var obj=Files.Json.Deserialize<Dictionary<string,object>>(field.Text);if(obj==null)throw new InvalidDataException("Enter a JSON object.");
            Files.Write(path,Files.Json.Serialize(obj));status.Text="Settings saved.";
        }
    }
    async void Remote(){
        using(var dialog=new Form{Text="Signed catalog address",Width=530,Height=190,StartPosition=FormStartPosition.CenterParent,Font=Font}){
            Surface.ThemeWindow(dialog);dialog.Padding=new Padding(14);var t=new TextBox{Dock=DockStyle.Top,AccessibleName="Catalog directory URL",AccessibleDescription="An HTTPS directory that holds a signed catalog",BackColor=panel,ForeColor=ink,Text=remoteBase??"https://"};
            var caption=new Label{Text="HTTPS directory of a signed catalog",Dock=DockStyle.Top,Height=26,ForeColor=Surface.Muted,TextAlign=ContentAlignment.MiddleLeft};
            var ok=new SurfaceButton{Prominent=true,Text="Load",DialogResult=DialogResult.OK};dialog.Controls.Add(t);dialog.Controls.Add(caption);DialogButtons(dialog,ok,true);
            if(dialog.ShowDialog(this)!=DialogResult.OK)return;
            Uri uri;if(!Uri.TryCreate(t.Text.TrimEnd('/')+"/",UriKind.Absolute,out uri)||uri.Scheme!="https"){status.Text="Enter an HTTPS catalog directory.";return;}
            string channel=Tab=="Isolated"?"isolated":"native";Enabled=false;busy=true;
            try{string folder=Path.Combine(Files.Root,"catalog-"+Guid.NewGuid().ToString("N"));Directory.CreateDirectory(folder);
                foreach(var suffix in new[]{".json",".json.sig"})await Download(new Uri(uri,channel+suffix),Path.Combine(folder,channel+suffix),1024*1024);
                Files.Catalog(folder,channel);remoteFolders[channel]=folder;remoteUrls[channel]=uri.AbsoluteUri;
            }catch(Exception ex){MessageBox.Show(this,ex.GetBaseException().Message,"Catalog");}finally{busy=false;Enabled=true;RefreshView();}
        }
    }
    static async Task Download(Uri uri,string path,int limit){
        ServicePointManager.SecurityProtocol|=SecurityProtocolType.Tls12|(SecurityProtocolType)12288; // TLS 1.2 and 1.3
        var req=(HttpWebRequest)WebRequest.Create(uri);req.AllowAutoRedirect=false;req.Timeout=15000;
        using(var response=await req.GetResponseAsync())using(var stream=response.GetResponseStream())using(var file=new FileStream(path,FileMode.Create)){
            byte[] buffer=new byte[16384];int count,total=0;while((count=await stream.ReadAsync(buffer,0,buffer.Length))>0){total+=count;if(total>limit)throw new InvalidDataException("Download exceeds size limit.");await file.WriteAsync(buffer,0,count);}
        }
    }
    async void InstallSelected(){
        if(list.SelectedIndex<0)return;var p=entries[list.SelectedIndex];
        if(AppThemeAddons.Is(p.manifest)){TurnOn(p.manifest);return;}
        if(!Approve(p.manifest))return;Enabled=false;
        try{var file=packagePaths[p.manifest.id];if(remoteBase!=null)await Download(new Uri(new Uri(remoteBase),p.file),file,16*1024*1024);
            var item=Files.Install(file,settings,p);Add(item.manifest);status.Text=p.manifest.IsTheme()?"Applied "+p.manifest.name+" to this profile.":"Installed and added "+p.manifest.name+".";
        }catch(Exception ex){status.Text=ex.GetBaseException().Message;}finally{Enabled=true;}
    }
    void Local(){using(var d=new OpenFileDialog{Filter="Desktop Studio addon|*.dsaddon"}){if(d.ShowDialog()!=DialogResult.OK)return;string hash=Files.Hash(d.FileName);var m=Files.Inspect(d.FileName);
        if(m.kind=="native"&&Tab!="Non-Sandboxed Extensions"&&Tab!="Installed")throw new InvalidOperationException("Open the experimental native catalog to install this extension.");
        if(!Approve(m))return;Files.Install(d.FileName,settings,new Package{manifest=m,sha256=hash});RefreshView();status.Text=m.IsTheme()?m.name+" installed. Select Apply theme in Installed.":m.name+" installed. Use Installed to add it to your layout.";}}
    internal static void Disable(Manifest selected){if(AppThemeAddons.Is(selected))AppThemeAddons.Set(selected,false);else Themes.Disable(selected);}
    // Runs slow work off the UI thread with a visible busy state; failures (including a timeout) are
    // reported instead of the success message.
    async Task RunBusy(string working,Action work,string done){
        Enabled=false;busy=true;UseWaitCursor=true;progress.Visible=true;status.Text=working;
        try{await Task.Run(work);busy=false;RefreshView();status.Text=done;}
        catch(Exception ex){busy=false;RefreshView();status.Text=ex.GetBaseException().Message;}
        finally{busy=false;progress.Visible=false;UseWaitCursor=false;Enabled=true;}
    }
    async void TurnOn(Manifest m){
        // App themes change files of other apps, so turning one on is an explicit, informed choice.
        if(!AppThemeAddons.Enabled(m) && MessageBox.Show(this,AppThemeAddons.Consequences(m)+Environment.NewLine+Environment.NewLine+"Turn on "+m.name+"?",
            "Turn on "+m.name,MessageBoxButtons.OKCancel,MessageBoxIcon.Information,MessageBoxDefaultButton.Button2)!=DialogResult.OK)return;
        await RunBusy(m.id==AppThemeAddons.Spotify.id?"Applying to Spotify… Spotify restarts.":(AppThemeAddons.IsEffect(m)?"Turning on ":"Applying ")+m.name+"…",()=>AppThemeAddons.Set(m,true),
            "Turned on "+m.name+"."+(AppThemeAddons.IsEffect(m)?" It starts with the desktop widgets.":""));
    }
    async void Disable(){
        var selected=list.SelectedItem as Manifest;
        if(selected==null)return;
        if(AppThemeAddons.Is(selected)){
            await RunBusy(selected.id==AppThemeAddons.Spotify.id?"Turning off "+selected.name+"… Spotify restarts if this theme is current.":"Turning off "+selected.name+"…",
                ()=>AppThemeAddons.Set(selected,false),"Turned off "+selected.name+".");
            return;
        }
        Disable(selected);RefreshView();status.Text="Disabled "+selected.name+".";
    }
    void Rollback(){var m=list.SelectedItem as Manifest;if(m==null)return;settings=Files.Load();Installed prev;if(!settings.previous.TryGetValue(m.id,out prev))throw new InvalidOperationException("No previous version installed.");
        var cur=settings.installed[m.id];settings.installed[m.id]=prev;settings.previous[m.id]=cur;Files.Save(settings);if(prev.manifest.IsTheme()&&File.Exists(Files.Profile))Themes.Apply(prev.manifest);RefreshView();}
    void AddSelected(){var m=list.SelectedItem as Manifest;if(AppThemeAddons.Is(m)){TurnOn(m);return;}if(m!=null){Add(m);status.Text=m.IsTheme()?"Applied "+m.name+" to this profile.":"Added "+m.name+" to the desktop layout.";}}
    public static void Add(Manifest m){
        if(!File.Exists(Files.Profile))throw new InvalidOperationException("Apply a layout in Studio first, then add the installed widget.");
        if(m.IsTheme()){Themes.Apply(m);return;}
        string id="addon-"+Guid.NewGuid().ToString("N");
        Files.UpdateProfile(model=>{
            object raw;if(!model.TryGetValue("widgets",out raw)||!(raw is IEnumerable))throw new InvalidDataException("Apply a valid desktop layout in Studio first.");
            var widgets=((IEnumerable)raw).Cast<object>().ToList();
            widgets.Add(new {id=id,type="addon",addonId=m.id,surface="desktop",monitor=0,group="left",x=32,y=96+24*(widgets.Count%6),width=240,height=84,widthMode="content",heightMode="content",barWidthMode="content",barHeightMode="content",enabled=true});
            model["widgets"]=widgets;return true;
        });
    }
}
static class App{
    [STAThread]static int Main(string[] args){
        // Self-tests log to a temporary folder, never into the user's Desktop Studio data.
        if(args.Contains("--self-test"))CrashLog.Folder=Path.Combine(Path.GetTempPath(),"DesktopStudio-selftest-logs");
        CrashLog.Install("addons");
        try{
            int pos=Array.IndexOf(args,"--profile");if(pos>=0)Files.Profile=Path.GetFullPath(args[pos+1]);
            if(args.Contains("--dev"))return Development.Watch(args[Array.IndexOf(args,"--dev")+1]);
            if(args.Contains("--self-test")){SelfTest.Run();Console.WriteLine("PASS addon signatures, install gates, WASM and native workers, hot disable, layout insertion, and hidden teardown.");return 0;}
            if(args.Contains("--serve")){
                string dir=Path.GetFullPath(args[Array.IndexOf(args,"--serve")+1]);Files.Profile=Path.Combine(Path.GetDirectoryName(dir),"layout.json");
                pos=Array.IndexOf(args,"--parent");Host.Run(dir,pos<0?0:Int32.Parse(args[pos+1]));return 0;
            }
            if(args.Contains("--native-worker")){
                var s=Files.Load();Installed item;string id=args[Array.IndexOf(args,"--native-worker")+1];
                if(!s.allowNative||!s.installed.TryGetValue(id,out item)||item.manifest.kind!="native")throw new InvalidOperationException("Native extension is disabled.");
                NativeWorker.Run(Path.Combine(Files.InstalledDir(item),item.manifest.entry));return 0;
            }
            if(args.Contains("--verify")){foreach(var k in new[]{"isolated","native"}){var folder=Path.Combine(Files.Bin,"catalog");var f=Files.Catalog(folder,k);foreach(var p in f.packages){var path=Path.Combine(folder,p.file);if(Files.Hash(path)!=p.sha256)throw new InvalidDataException("Digest mismatch.");Files.Inspect(path);}}return 0;}
            Application.SetUnhandledExceptionMode(UnhandledExceptionMode.CatchException);
            // A bug in one action is logged and reported; the window stays open.
            Application.ThreadException+=(s,e)=>{
                CrashLog.Write("addons","ui",e.Exception);
                MessageBox.Show(e.Exception.GetBaseException().Message+Environment.NewLine+Environment.NewLine+"Details were saved to "+CrashLog.FileFor("addons")+".","Desktop Studio addons",MessageBoxButtons.OK,MessageBoxIcon.Warning);
            };
            Application.EnableVisualStyles();Application.Run(new Browser());return 0;
        }catch(Exception e){CrashLog.Write("addons",args.Length>0?string.Join(" ",args.Take(1).ToArray()):"main",e);if(args.Length>0)Console.Error.WriteLine(e.GetBaseException().Message);else MessageBox.Show(e.GetBaseException().Message,"Desktop Studio addons");return 1;}
    }
}
}
