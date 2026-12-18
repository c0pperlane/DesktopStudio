using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.IO;
using System.Linq;
using System.Windows;
using System.Windows.Automation;
using System.Windows.Controls;
using System.Windows.Input;
using System.Windows.Media;
using System.Windows.Threading;
using Microsoft.Win32;
using Ellipse = System.Windows.Shapes.Ellipse;
using Forms = System.Windows.Forms;

namespace DesktopStudio
{
    // QML Dotfiles mode: dedicated 3-column workspace (left single-active dotfile selector grouped by
    // Desktop Mode / Imported / Custom, center dotfile overview + compatibility + live log cards, and
    // right inspector split into General, Appearance, Tiling, and Lock & Logs subsections).
    internal sealed partial class Editor
    {
        string qmlSelected;
        FileSystemWatcher qmlWatch;
        DispatcherTimer qmlTimer;
        readonly HashSet<string> qmlChecking=new HashSet<string>();
        // Tests answer the security notice and confirmations instead of a message box.
        internal Func<string,bool> qmlAsk;

        internal const string QmlNotice="A QML shell runs programs and commands as you. Only enable shells you trust.";

        // Opens a Layout page by key, or switches to QML Dotfiles mode for "qml" (Studio.exe --render --render-page qml).
        internal bool ShowLayoutPage(string page)
        {
            if(page=="qml" || page=="qml-shells" || page=="qmlshells"){
                mode="qml";selected="";Refresh();
                return true;
            }
            if(!LayoutPages.Contains(page) || AppearancePages.Contains(page))return false;
            lastWidgetMode="layout";
            mode="layout";selected="";layoutPage=page;Refresh();
            return true;
        }

        // ---- Left Selector & Center Overview Workspace -----------------------------------------

        void PaintQmlWorkspace(string accent)
        {
            var selectorHost=window.FindName("QmlSelectorList") as StackPanel;
            var overviewHost=window.FindName("QmlOverviewHost") as StackPanel;
            if(selectorHost==null || overviewHost==null)return;
            selectorHost.Children.Clear();
            overviewHost.Children.Clear();

            List<QmlShell> shells;
            string loadErr=null;
            try{shells=QmlShells.List();}
            catch(Exception e){shells=new List<QmlShell>();loadErr=e.GetBaseException().Message;}

            EnsureQmlWatch();
            var active=shells.FirstOrDefault(s=>s.Enabled && s.Acknowledged) ?? shells.FirstOrDefault(s=>s.Enabled);
            var current=shells.FirstOrDefault(s=>s.Id==qmlSelected) ?? active ?? (shells.Count>0?shells[0]:null);
            qmlSelected=current==null?null:current.Id;

            var titleText=window.FindName("QmlTitleText") as TextBlock;
            if(titleText!=null)titleText.Text=current!=null?current.Name:"QML Dotfiles";

            var badge=window.FindName("QmlActiveModeBadge") as Border;
            var badgeText=window.FindName("QmlActiveModeText") as TextBlock;
            if(badge!=null && badgeText!=null){
                if(active!=null){
                    badgeText.Text="Active dotfile: "+active.Name;
                    if(!SystemParameters.HighContrast){
                        string fill=Palette.TintHex("#1E2820","#6CCB5F",.18);
                        badge.Background=Brush(fill);
                        badge.BorderBrush=Brush("#4D9A44");
                        badgeText.Foreground=Brush("#DFF6DC");
                    }
                }else{
                    badgeText.Text="Windows Ricing active (QML off)";
                    if(!SystemParameters.HighContrast){
                        badge.Background=Brush("#1F1F1F");
                        badge.BorderBrush=Brush("#3E3E3E");
                        badgeText.Foreground=Brush("#D2D2D2");
                    }
                }
            }

            // 1. Left column: single-active selector (Desktop mode / Imported dotfiles / Custom & templates)
            AddSelectorHeading(selectorHost,"Desktop mode");
            selectorHost.Children.Add(QmlWidgetsModeSelectorRow(active==null,accent));

            var imported=shells.Where(s=>!s.IsCustom).ToList();
            AddSelectorHeading(selectorHost,"Imported dotfiles ("+imported.Count+")");
            if(imported.Count==0)AddSelectorHint(selectorHost,"No imported dotfiles yet. Import a Quickshell or Hyprland .zip or folder below.");
            else foreach(var s in imported)selectorHost.Children.Add(QmlSelectorRow(s,s==current,accent));

            var custom=shells.Where(s=>s.IsCustom).ToList();
            AddSelectorHeading(selectorHost,"Custom & templates ("+custom.Count+")");
            if(custom.Count==0)AddSelectorHint(selectorHost,"No custom QML shells yet. Start from a template or add your own QML.");
            else foreach(var s in custom)selectorHost.Children.Add(QmlSelectorRow(s,s==current,accent));

            // 2. Center column: spacious overview, actions, compatibility & live log cards
            if(loadErr!=null){
                var errCard=QmlSurfaceCard();
                var errTitle=Text("Could not load QML dotfiles folder",15,true);
                var errBody=Text(loadErr,12.5,false);errBody.Foreground=Brush("#FF99A4");errBody.TextWrapping=TextWrapping.Wrap;errBody.TextTrimming=TextTrimming.None;errBody.Margin=new Thickness(0,6,0,0);
                var stack=new StackPanel();stack.Children.Add(errTitle);stack.Children.Add(errBody);errCard.Child=stack;
                overviewHost.Children.Add(errCard);
                return;
            }

            if(current==null){
                overviewHost.Children.Add(QmlEmptyOverviewCard(accent));
                overviewHost.Children.Add(QmlConnectedDisplaysCard());
                return;
            }

            string host=QmlShells.FindHost();
            var status=QmlShells.ReadStatus(current);
            bool preview=QmlShells.PreviewRunning(current);
            overviewHost.Children.Add(QmlHeroOverviewCard(current,status,preview,host,accent));
            overviewHost.Children.Add(QmlStatusAndDiagnosticsCard(current,status,preview,host));
            overviewHost.Children.Add(QmlConnectedDisplaysCard());
            overviewHost.Children.Add(QmlLiveLogCard(current));
        }

        static void AddSelectorHeading(StackPanel host,string title)
        {
            var h=Text(title,11.5,true);
            if(!SystemParameters.HighContrast)h.Foreground=Brush("#B0B0B0");
            h.Margin=new Thickness(8,10,6,4);
            host.Children.Add(h);
        }

        static void AddSelectorHint(StackPanel host,string hint)
        {
            var t=Text(hint,11.5,false);
            if(!SystemParameters.HighContrast)t.Foreground=Brush("#9E9E9E");
            t.TextWrapping=TextWrapping.Wrap;t.TextTrimming=TextTrimming.None;
            t.Margin=new Thickness(8,2,8,6);
            host.Children.Add(t);
        }

        FrameworkElement QmlWidgetsModeSelectorRow(bool widgetsActive,string accent)
        {
            bool contrast=SystemParameters.HighContrast;
            var dot=new Ellipse{Width=10,Height=10,VerticalAlignment=VerticalAlignment.Center,Margin=new Thickness(0,0,9,0),
                Fill=widgetsActive?Brush("#6CCB5F"):Brushes.Transparent,
                Stroke=Brush(widgetsActive?"#6CCB5F":"#888888"),StrokeThickness=1.5};
            var text=new StackPanel();
            var top=new DockPanel();
            var name=Text("Windows Ricing (QML off)",12.5,widgetsActive);
            top.Children.Add(name);
            var sub=Text(widgetsActive?"Active · Native bars, dock & widgets":"Click to pause QML and return to Windows Ricing",11,false);
            sub.TextWrapping=TextWrapping.Wrap;sub.TextTrimming=TextTrimming.None;
            if(!contrast)sub.Foreground=Brush("#BDBDBD");
            text.Children.Add(top);text.Children.Add(sub);

            var row=new DockPanel();
            DockPanel.SetDock(dot,Dock.Left);
            row.Children.Add(dot);row.Children.Add(text);

            string fill=widgetsActive?Palette.TintHex("#252525",accent,.18):"#1A1A1A";
            var btn=new Button{Content=row,HorizontalAlignment=HorizontalAlignment.Stretch,HorizontalContentAlignment=HorizontalAlignment.Left,
                Padding=new Thickness(10,7,10,7),Margin=new Thickness(0,2,0,4),
                ToolTip="Deactivate any running QML dotfile and use Desktop Studio's Windows Ricing"};
            if(!contrast){
                btn.Background=Brush(fill);
                btn.BorderThickness=new Thickness(widgetsActive?1.5:1);
                btn.BorderBrush=Brush(widgetsActive?ReadableAccent(accent,fill,Wcag.NonText):"#2E2E2E");
            }
            AutomationProperties.SetName(btn,"Windows Ricing (QML off), "+(widgetsActive?"Active":"Inactive"));
            AutomationProperties.SetItemStatus(btn,widgetsActive?"Active":"Inactive");
            btn.Click+=delegate{QmlDeactivateAll();};
            return btn;
        }

        // Single-active dotfile selector row: selecting inspects the dotfile; the right-hand radio action pill
        // activates it exclusively (or turns it off), with zero checkboxes anywhere.
        FrameworkElement QmlSelectorRow(QmlShell shell,bool chosen,string accent)
        {
            bool contrast=SystemParameters.HighContrast;
            var status=QmlShells.ReadStatus(shell);
            bool preview=QmlShells.PreviewRunning(shell);
            string state=QmlStateWord(shell,status,preview);
            bool hasErr=status.State=="error" || status.Errors.Count>0;

            var grid=new Grid{Margin=new Thickness(0,2,0,4)};
            grid.ColumnDefinitions.Add(new ColumnDefinition());
            grid.ColumnDefinitions.Add(new ColumnDefinition{Width=GridLength.Auto});

            var dot=new Ellipse{Width=10,Height=10,VerticalAlignment=VerticalAlignment.Center,Margin=new Thickness(0,0,9,0),
                Fill=shell.Enabled?Brush("#6CCB5F"):hasErr?Brush("#FF99A4"):Brushes.Transparent,
                Stroke=Brush(shell.Enabled?"#6CCB5F":hasErr?"#FF99A4":"#8A8A8A"),StrokeThickness=1.5};
            var text=new StackPanel();
            var name=Text(shell.Name,13,chosen || shell.Enabled);
            var sub=Text(shell.Category+" · "+state,11,false);
            sub.TextWrapping=TextWrapping.Wrap;sub.TextTrimming=TextTrimming.None;
            if(!contrast)sub.Foreground=Brush(hasErr?"#FF99A4":"#BDBDBD");
            text.Children.Add(name);text.Children.Add(sub);

            var inner=new DockPanel();
            DockPanel.SetDock(dot,Dock.Left);
            inner.Children.Add(dot);inner.Children.Add(text);

            string fill=chosen?Palette.TintHex("#262626",accent,.22):"#1A1A1A";
            var pick=new Button{Content=inner,HorizontalAlignment=HorizontalAlignment.Stretch,HorizontalContentAlignment=HorizontalAlignment.Left,
                Padding=new Thickness(9,6,8,6),ToolTip=shell.Dir};
            if(!contrast){
                pick.Background=Brush(fill);
                pick.BorderThickness=new Thickness(chosen?2:1);
                pick.BorderBrush=Brush(chosen?ReadableAccent(accent,fill,Wcag.NonText):"#2D2D2D");
            }
            AutomationProperties.SetName(pick,shell.Name+", "+state);
            AutomationProperties.SetItemStatus(pick,chosen?"Selected":"");
            pick.Click+=delegate{qmlSelected=shell.Id;Refresh();};
            grid.Children.Add(pick);

            var activateBtn=new Button{
                Content=shell.Enabled?"Active":"Activate",
                FontSize=11.5,
                FontWeight=shell.Enabled?FontWeights.SemiBold:FontWeights.Normal,
                VerticalAlignment=VerticalAlignment.Center,
                Margin=new Thickness(6,0,0,0),
                Padding=new Thickness(9,5,9,5),
                ToolTip=shell.Enabled?"Turn off "+shell.Name+" and return to Windows Ricing":"Activate "+shell.Name+" (deactivates any other QML dotfile)"
            };
            if(!contrast){
                string actFill=shell.Enabled?"#233824":"#262626";
                activateBtn.Background=Brush(actFill);
                activateBtn.Foreground=Brush(shell.Enabled?"#DFF6DC":"#E6E6E6");
                activateBtn.BorderBrush=Brush(shell.Enabled?"#54A84B":"#4A4A4A");
                activateBtn.BorderThickness=new Thickness(1);
            }
            AutomationProperties.SetName(activateBtn,(shell.Enabled?"Deactivate ":"Activate ")+shell.Name);
            AutomationProperties.SetItemStatus(activateBtn,shell.Enabled?"Active":"Inactive");
            activateBtn.Click+=delegate{if(!building)QmlSetActive(shell,!shell.Enabled);};
            Grid.SetColumn(activateBtn,1);
            grid.Children.Add(activateBtn);
            return grid;
        }

        static Border QmlSurfaceCard()
        {
            var card=new Border{CornerRadius=new CornerRadius(20),BorderThickness=new Thickness(1),Padding=new Thickness(18,15,18,16),Margin=new Thickness(0,0,0,12)};
            if(!SystemParameters.HighContrast){
                card.Background=Brush("#1B1B1B");
                card.BorderBrush=Brush("#333333");
            }
            return card;
        }

        Border QmlEmptyOverviewCard(string accent)
        {
            var card=QmlSurfaceCard();
            var stack=new StackPanel();
            var h=Text("Run Quickshell & Hyprland dotfiles natively on Windows",17,true);
            h.TextWrapping=TextWrapping.Wrap;h.TextTrimming=TextTrimming.None;
            var p=Text("Import a dotfiles archive or folder (such as end-4 / illogical-impulse, Caelestia, or your own .config/quickshell + .config/hypr setup), or create a custom QML shell from a starter template. Only one dotfile is active at a time, cleanly separated from Windows Ricing.",12.5,false);
            p.Foreground=Brush("#C5C5C5");p.TextWrapping=TextWrapping.Wrap;p.TextTrimming=TextTrimming.None;p.Margin=new Thickness(0,6,0,14);
            var actions=new WrapPanel();
            var zipBtn=new Button{Content="Import zip…",FontWeight=FontWeights.SemiBold,Margin=new Thickness(0,0,8,6),Padding=new Thickness(14,8,14,8)};
            if(!SystemParameters.HighContrast){zipBtn.Background=Brush(accent);zipBtn.Foreground=Brush(Wcag.Ink(accent));zipBtn.BorderThickness=new Thickness(0);}
            AutomationProperties.SetName(zipBtn,"Import zip…");
            zipBtn.Click+=delegate{QmlImportZip();};
            var folderBtn=new Button{Content="Import folder…",Margin=new Thickness(0,0,8,6),Padding=new Thickness(13,8,13,8)};
            AutomationProperties.SetName(folderBtn,"Import folder…");
            folderBtn.Click+=delegate{QmlImportFolder();};
            var tplBtn=new Button{Content="New custom QML…",Margin=new Thickness(0,0,8,6),Padding=new Thickness(13,8,13,8)};
            AutomationProperties.SetName(tplBtn,"New custom QML…");
            tplBtn.Click+=delegate{QmlNewCustomDialog();};
            actions.Children.Add(zipBtn);actions.Children.Add(folderBtn);actions.Children.Add(tplBtn);
            stack.Children.Add(h);stack.Children.Add(p);stack.Children.Add(actions);
            var samples=QmlShells.BundledSamples();
            if(samples.Count>0){
                var sub=Text("Or try a built-in starter shell",12.5,true);
                sub.Margin=new Thickness(0,10,0,6);
                if(!SystemParameters.HighContrast)sub.Foreground=Brush("#DADADA");
                stack.Children.Add(sub);
                var sampleRow=new WrapPanel();
                foreach(var s in samples){
                    string folder=s.Item1,display=s.Item2;
                    var sb=new Button{Content="Try "+display,Margin=new Thickness(0,0,8,6),Padding=new Thickness(12,6,12,6)};
                    AutomationProperties.SetName(sb,"Try "+display);
                    sb.Click+=delegate{
                        try{
                            var imported=QmlShells.ImportBundledSample(folder,display);
                            QmlShown(imported,"Created "+imported.Name+" starter shell. Click Activate to run it.");
                            QmlRecheck(imported);
                        }catch(Exception e){NoteError("Could not import "+display+". "+e.GetBaseException().Message);}
                    };
                    sampleRow.Children.Add(sb);
                }
                stack.Children.Add(sampleRow);
            }
            card.Child=stack;
            return card;
        }

        Border QmlHeroOverviewCard(QmlShell current,QmlShellStatus status,bool preview,string host,string accent)
        {
            bool contrast=SystemParameters.HighContrast;
            var card=QmlSurfaceCard();
            var stack=new StackPanel();

            var badges=new WrapPanel{Margin=new Thickness(0,0,0,8)};
            badges.Children.Add(QmlPillBadge(current.Category+" QML","#2A2A2A","#484848","#E6E6E6"));
            badges.Children.Add(QmlPillBadge(current.Enabled?"Active shell":preview?"Preview running":"Inactive",
                current.Enabled?"#213522":preview?"#262F3B":"#252525",
                current.Enabled?"#4E9F45":preview?"#5B88C2":"#424242",
                current.Enabled?"#DFF6DC":preview?"#DCEBFF":"#CCCCCC"));
            if(current.HasHyprConfig)badges.Children.Add(QmlPillBadge("Hyprland config","#262334","#5E528A","#E2DCFA"));
            if(current.HasEnd4Families)badges.Children.Add(QmlPillBadge("end-4 · "+QmlShells.GetEnd4PanelFamily(current).ToUpperInvariant(),"#2B2433","#6E568C","#EBDDFA"));
            stack.Children.Add(badges);

            var title=Text(current.Name,18,true);title.TextWrapping=TextWrapping.Wrap;title.TextTrimming=TextTrimming.None;
            stack.Children.Add(title);

            var src=Text(QmlSourceText(current),12,false);
            if(!contrast)src.Foreground=Brush("#BDBDBD");
            src.TextWrapping=TextWrapping.Wrap;src.TextTrimming=TextTrimming.None;src.Margin=new Thickness(0,4,0,6);
            stack.Children.Add(src);

            var excl=Text(QmlExclusiveLine,12,false);
            if(!contrast)excl.Foreground=Brush("#B0B0B0");
            excl.TextWrapping=TextWrapping.Wrap;excl.TextTrimming=TextTrimming.None;excl.Margin=new Thickness(0,0,0,12);
            stack.Children.Add(excl);

            // Primary actions
            var primaryRow=new WrapPanel{Margin=new Thickness(0,0,0,6)};
            string primaryLabel=current.Enabled?"Deactivate · Use Windows Ricing":"Activate "+current.Name;
            var primaryBtn=new Button{Content=primaryLabel,FontWeight=FontWeights.SemiBold,Margin=new Thickness(0,0,8,6),Padding=new Thickness(14,8,14,8),
                ToolTip=current.Enabled?"Turns off "+current.Name+" and restores Windows Ricing":"Makes "+current.Name+" the single active QML dotfile"};
            if(!contrast){
                if(current.Enabled){primaryBtn.Background=Brush("#2E2E2E");primaryBtn.Foreground=Brush("#F2F2F2");primaryBtn.BorderBrush=Brush("#585858");}
                else{primaryBtn.Background=Brush(accent);primaryBtn.Foreground=Brush(Wcag.Ink(accent));primaryBtn.BorderThickness=new Thickness(0);}
            }
            AutomationProperties.SetName(primaryBtn,primaryLabel);
            primaryBtn.Click+=delegate{QmlSetActive(current,!current.Enabled);};
            primaryRow.Children.Add(primaryBtn);

            if(current.HasSettingsQml){
                var settingsBtn=new Button{Content="Open dotfile settings",Margin=new Thickness(0,0,8,6),Padding=new Thickness(12,8,12,8),
                    IsEnabled=host!=null,ToolTip=host==null?"Needs QmlHost.":"Opens "+current.Name+" settings.qml in a standalone window"};
                AutomationProperties.SetName(settingsBtn,"Open dotfile settings for "+current.Name);
                ToolTipService.SetShowOnDisabled(settingsBtn,true);
                settingsBtn.Click+=delegate{QmlOpenStandalone(current,current.SettingsQmlPath,"settings");};
                primaryRow.Children.Add(settingsBtn);
            }
            if(current.HasWelcomeQml){
                var welcomeBtn=new Button{Content="Open welcome app",Margin=new Thickness(0,0,8,6),Padding=new Thickness(12,8,12,8),
                    IsEnabled=host!=null,ToolTip=host==null?"Needs QmlHost.":"Opens "+current.Name+" welcome.qml in a standalone window"};
                AutomationProperties.SetName(welcomeBtn,"Open welcome app for "+current.Name);
                ToolTipService.SetShowOnDisabled(welcomeBtn,true);
                welcomeBtn.Click+=delegate{QmlOpenStandalone(current,current.WelcomeQmlPath,"welcome");};
                primaryRow.Children.Add(welcomeBtn);
            }

            if(preview){
                var stopBtn=new Button{Content="Stop preview",Margin=new Thickness(0,0,8,6),Padding=new Thickness(12,8,12,8)};
                AutomationProperties.SetName(stopBtn,"Stop preview");
                stopBtn.Click+=delegate{QmlStop(current);};
                primaryRow.Children.Add(stopBtn);
            }else{
                bool elsewhere=QmlShells.RunningElsewhere(current,status);
                var prevBtn=new Button{Content="Preview now",Margin=new Thickness(0,0,8,6),Padding=new Thickness(12,8,12,8),
                    IsEnabled=host!=null && !elsewhere,
                    ToolTip=host==null?"Needs QmlHost.":elsewhere?current.Name+" is already running.":"Starts a temporary preview until you stop it or close Studio"};
                AutomationProperties.SetName(prevBtn,"Preview "+current.Name);
                ToolTipService.SetShowOnDisabled(prevBtn,true);
                prevBtn.Click+=delegate{QmlRunPreview(current);};
                primaryRow.Children.Add(prevBtn);
            }
            stack.Children.Add(primaryRow);

            // Secondary actions
            var secondaryRow=new WrapPanel();
            string editor=QmlCodeEditor();
            Action<string,string,Action,bool> addSec=(lbl,tip,act,en)=>{
                var b=new Button{Content=lbl,Margin=new Thickness(0,0,7,4),Padding=new Thickness(11,6,11,6),IsEnabled=en,ToolTip=tip};
                AutomationProperties.SetName(b,lbl+" ("+current.Name+")");
                ToolTipService.SetShowOnDisabled(b,true);
                b.Click+=delegate{act();};
                secondaryRow.Children.Add(b);
            };
            addSec("Open in editor",editor==null?"Opens config folder in File Explorer":"Opens QML code in "+System.IO.Path.GetFileNameWithoutExtension(editor),
                ()=>QmlOpen(editor??"explorer.exe",current.ConfigDir,"Opened "+current.Name+" for editing."),true);
            addSec("Open folder","Opens "+current.Dir+" in File Explorer",
                ()=>QmlOpen("explorer.exe",current.Dir,"Opened "+current.Name+"’s folder."),true);
            if(current.HasHyprConfig)
                addSec("Hyprland config","Opens imported .config\\hypr folder",
                    ()=>QmlOpen("explorer.exe",current.HyprDir,"Opened "+current.Name+"’s Hyprland config."),true);
            bool checking=qmlChecking.Contains(current.Id);
            addSec(checking?"Checking…":"Re-check compatibility",host==null?"Needs QmlHost.":"Runs compatibility overlays and QmlHost --check",
                ()=>QmlRecheck(current),host!=null && !checking);
            addSec("Remove…","Moves "+current.Name+" to the Recycle Bin",()=>QmlRemove(current),true);
            stack.Children.Add(secondaryRow);

            // End-4 panel family quick switcher right on the overview card when present
            if(current.HasEnd4Families){
                var famBorder=new Border{Margin=new Thickness(0,12,0,0),Padding=new Thickness(12,10,12,10),CornerRadius=new CornerRadius(12),BorderThickness=new Thickness(1)};
                if(!contrast){famBorder.Background=Brush("#161616");famBorder.BorderBrush=Brush("#2F2F2F");}
                var famStack=new StackPanel();
                var famLabel=Text("End-4 panel style",12.5,true);
                var famDesc=Text("Switch seamlessly between Illogical Impulse (Material 3 top bar & sidebars) and Waffle (Windows 11 style bottom bar).",11.5,false);
                if(!contrast)famDesc.Foreground=Brush("#B8B8B8");
                famDesc.TextWrapping=TextWrapping.Wrap;famDesc.TextTrimming=TextTrimming.None;famDesc.Margin=new Thickness(0,2,0,8);
                string fam=QmlShells.GetEnd4PanelFamily(current);
                var famBtns=new WrapPanel();
                foreach(var opt in new[]{new[]{"ii","Illogical Impulse (Material 3)"},new[]{"waffle","Waffle (Windows 11 bar)"}}){
                    string key=opt[0],textLbl=opt[1];
                    bool selectedFam=fam==key;
                    var fb=new Button{Content=textLbl,Margin=new Thickness(0,0,8,0),Padding=new Thickness(11,6,11,6),
                        FontWeight=selectedFam?FontWeights.SemiBold:FontWeights.Normal};
                    if(!contrast){
                        string fFill=selectedFam?Palette.TintHex("#262626",accent,.22):"#242424";
                        fb.Background=Brush(fFill);
                        fb.BorderBrush=Brush(selectedFam?ReadableAccent(accent,fFill,Wcag.NonText):"#444444");
                        fb.BorderThickness=new Thickness(selectedFam?1.5:1);
                    }
                    AutomationProperties.SetName(fb,"End-4 panel style: "+textLbl+(selectedFam?", selected":""));
                    fb.Click+=delegate{
                        try{QmlShells.SetEnd4PanelFamily(current,key);Note(current.Name+" panel style set to "+textLbl+".");Refresh();}
                        catch(Exception e){NoteError("Could not update panel style. "+e.GetBaseException().Message);}
                    };
                    famBtns.Children.Add(fb);
                }
                famStack.Children.Add(famLabel);famStack.Children.Add(famDesc);famStack.Children.Add(famBtns);
                famBorder.Child=famStack;
                stack.Children.Add(famBorder);
            }

            card.Child=stack;
            return card;
        }

        static Border QmlPillBadge(string text,string bg,string border,string fg)
        {
            var t=Text(text,11,true);
            var b=new Border{Child=t,CornerRadius=new CornerRadius(8),Padding=new Thickness(8,2,8,3),Margin=new Thickness(0,0,6,4),BorderThickness=new Thickness(1)};
            if(!SystemParameters.HighContrast){
                b.Background=Brush(bg);b.BorderBrush=Brush(border);t.Foreground=Brush(fg);
            }
            return b;
        }

        Border QmlStatusAndDiagnosticsCard(QmlShell current,QmlShellStatus status,bool preview,string host)
        {
            bool contrast=SystemParameters.HighContrast;
            var card=QmlSurfaceCard();
            var stack=new StackPanel();
            stack.Children.Add(Text("Runtime status & Windows compatibility",15,true));

            var statLine=Text(QmlStatusText(current,status,preview),12,false);
            if(!contrast)statLine.Foreground=Brush("#C8C8C8");
            statLine.TextWrapping=TextWrapping.Wrap;statLine.TextTrimming=TextTrimming.None;statLine.Margin=new Thickness(0,5,0,6);
            stack.Children.Add(statLine);

            if(status.Problem!=null){
                var prob=Text(status.Problem,12,false);prob.Foreground=Brush("#FF99A4");prob.TextWrapping=TextWrapping.Wrap;prob.TextTrimming=TextTrimming.None;
                stack.Children.Add(prob);
            }
            if(status.Errors.Count>0){
                var errHead=Text(status.State=="running"?"Last reload errors (previous generation kept running):":"Errors:",12,true);
                errHead.Foreground=Brush("#FF99A4");errHead.Margin=new Thickness(0,4,0,3);
                stack.Children.Add(errHead);
                foreach(var e in status.Errors){
                    var el=Text(e.Where+"  "+e.Message,11.5,false);
                    el.Foreground=Brush("#FF99A4");el.TextWrapping=TextWrapping.Wrap;el.TextTrimming=TextTrimming.None;el.Margin=new Thickness(0,1,0,2);
                    stack.Children.Add(el);
                }
            }

            var diagnostics=QmlShells.ReadDiagnostics(current);
            bool checking=qmlChecking.Contains(current.Id);
            if(diagnostics==null){
                var msg=Text(checking?"Checking QML files and shims…":host==null?"Compatibility check unavailable (QmlHost is not installed).":"Not checked yet. Click Re-check compatibility above to scan imports, types and Linux commands.",12,false);
                if(!contrast)msg.Foreground=Brush("#B0B0B0");
                msg.TextWrapping=TextWrapping.Wrap;msg.TextTrimming=TextTrimming.None;msg.Margin=new Thickness(0,4,0,0);
                stack.Children.Add(msg);
            }else if(diagnostics.Problem!=null){
                var prob=Text(diagnostics.Problem,12,false);prob.Foreground=Brush("#FF99A4");prob.TextWrapping=TextWrapping.Wrap;prob.TextTrimming=TextTrimming.None;
                stack.Children.Add(prob);
            }else{
                Func<string,int> count=k=>diagnostics.Summary.ContainsKey(k)?diagnostics.Summary[k]:diagnostics.Items.Count(i=>i.Support==k);
                var pills=new WrapPanel{Margin=new Thickness(0,6,0,4)};
                pills.Children.Add(QmlPillBadge(diagnostics.QmlFiles+" QML files","#252525","#404040","#E0E0E0"));
                pills.Children.Add(QmlPillBadge(count("supported")+" supported","#1E2E20","#3F7744","#D4F3D6"));
                if(count("partial")>0)pills.Children.Add(QmlPillBadge(count("partial")+" partial","#2D291C","#706030","#F2E4B8"));
                if(count("stub")>0)pills.Children.Add(QmlPillBadge(count("stub")+" stub","#26262E","#4E4E68","#D8D8F0"));
                if(count("missing")>0)pills.Children.Add(QmlPillBadge(count("missing")+" missing","#342023","#84404A","#FFD2D7"));
                stack.Children.Add(pills);
                var groups=diagnostics.Attention().ToList();
                if(groups.Count==0){
                    var ok=Text("Every QML module, type and shell command used by this dotfile is supported on Windows.",12,false);
                    if(!contrast)ok.Foreground=Brush("#B8D8BA");
                    ok.TextWrapping=TextWrapping.Wrap;ok.TextTrimming=TextTrimming.None;
                    stack.Children.Add(ok);
                }else{
                    foreach(var group in groups){
                        string title=group.Key=="missing"?"Missing on Windows":group.Key=="stub"?"Stubs (safe no-ops on Windows)":"Partly supported";
                        var gh=Text(title+" · "+group.Count(),12,true);gh.Margin=new Thickness(0,6,0,2);
                        if(!contrast)gh.Foreground=Brush("#D8D8D8");
                        stack.Children.Add(gh);
                        foreach(var item in group.Take(8)){
                            string files=item.Files.Count==0?"":" · "+String.Join(", ",item.Files.Take(2))+(item.Files.Count>2?" +"+(item.Files.Count-2):"");
                            var row=Text(item.Name+" ("+item.Kind+") · "+(item.Count==1?"1 use":item.Count+" uses")+files+(item.Note.Length>0?" — "+item.Note:""),11.5,false);
                            if(!contrast)row.Foreground=Brush("#BDBDBD");
                            row.TextWrapping=TextWrapping.Wrap;row.TextTrimming=TextTrimming.None;row.Margin=new Thickness(0,1,0,2);
                            stack.Children.Add(row);
                        }
                    }
                }
            }

            card.Child=stack;
            return card;
        }

        Border QmlConnectedDisplaysCard()
        {
            bool contrast=SystemParameters.HighContrast;
            var card=QmlSurfaceCard();
            var stack=new StackPanel();
            stack.Children.Add(Text("Connected Displays",15,true));
            var intro=Text("Quickshell.screens and Hyprland monitor rules resolve connected displays in this order.",12,false);
            if(!contrast)intro.Foreground=Brush("#B8B8B8");
            intro.TextWrapping=TextWrapping.Wrap;intro.TextTrimming=TextTrimming.None;intro.Margin=new Thickness(0,4,0,8);
            stack.Children.Add(intro);
            if(monitors==null || monitors.Length==0){
                var none=Text("No connected displays detected.",12,false);
                if(!contrast)none.Foreground=Brush("#B0B0B0");
                stack.Children.Add(none);
            }else{
                for(int i=0;i<monitors.Length;i++){
                    var s=monitors[i];
                    double scale=i<displaySizes.Count?displaySizes[i].Item4:1.0;
                    int pct=(int)Math.Round(scale*100);
                    string alias="Display "+(i+1);
                    var row=new DockPanel{Margin=new Thickness(0,3,0,3)};
                    if(s.Primary){
                        var pill=QmlPillBadge("Primary","#213522","#4E9F45","#DFF6DC");
                        pill.Margin=new Thickness(8,0,0,0);
                        DockPanel.SetDock(pill,Dock.Right);
                        row.Children.Add(pill);
                    }
                    var left=new StackPanel();
                    var head=Text(alias+(String.IsNullOrEmpty(s.DeviceName)?"":" · "+s.DeviceName),12.5,true);
                    var info=Text(s.Bounds.Width+"×"+s.Bounds.Height+" · "+pct+"% DPI ("+scale.ToString("0.##",System.Globalization.CultureInfo.InvariantCulture)+"×)",11.5,false);
                    if(!contrast)info.Foreground=Brush("#BDBDBD");
                    left.Children.Add(head);left.Children.Add(info);
                    row.Children.Add(left);
                    stack.Children.Add(row);
                }
            }
            card.Child=stack;
            return card;
        }

        Border QmlLiveLogCard(QmlShell current)
        {
            var card=QmlSurfaceCard();
            var stack=new StackPanel();
            stack.Children.Add(Text("Live shell log (logs\\qml.log)",15,true));
            var lines=QmlShells.LogTail(current,200);
            if(lines.Count==0){
                var empty=Text("Nothing logged yet. QML console output, reload diagnostics and command traces appear here automatically.",12,false);
                if(!SystemParameters.HighContrast)empty.Foreground=Brush("#B0B0B0");
                empty.TextWrapping=TextWrapping.Wrap;empty.TextTrimming=TextTrimming.None;empty.Margin=new Thickness(0,6,0,0);
                stack.Children.Add(empty);
            }else{
                var sub=Text("Showing last "+lines.Count+" lines",11.5,false);
                if(!SystemParameters.HighContrast)sub.Foreground=Brush("#A8A8A8");
                sub.Margin=new Thickness(0,3,0,6);
                stack.Children.Add(sub);
                var log=new TextBox{Text=String.Join("\n",lines),IsReadOnly=true,TextWrapping=TextWrapping.NoWrap,AcceptsReturn=true,
                    FontFamily=new FontFamily("Cascadia Mono, Consolas"),FontSize=11,MaxHeight=220,
                    HorizontalScrollBarVisibility=ScrollBarVisibility.Auto,VerticalScrollBarVisibility=ScrollBarVisibility.Auto};
                AutomationProperties.SetName(log,"Live QML log preview for "+current.Name);
                log.Loaded+=delegate{log.ScrollToEnd();};
                stack.Children.Add(log);
            }
            card.Child=stack;
            return card;
        }

        // ---- Right Column Inspector: Split into 4 Clear Subsections ----------------------------

        void QmlShellsInspector()
        {
            Heading("QML Dotfiles");
            Explain("Configure Quickshell & Hyprland dotfiles, custom QML code, window tiling, and lock screen integration.");
            Explain(QmlExclusiveLine);
            string host=QmlShells.FindHost();
            if(host==null)Explain("QmlHost is not installed in this copy, so shells cannot be checked or run yet. You can still import and edit them.");

            List<QmlShell> shells;
            try{shells=QmlShells.List();}
            catch(Exception e){Explain("Could not read "+QmlShells.Root+". "+e.GetBaseException().Message);return;}
            EnsureQmlWatch();

            var active=shells.FirstOrDefault(s=>s.Enabled && s.Acknowledged) ?? shells.FirstOrDefault(s=>s.Enabled);
            var current=shells.FirstOrDefault(s=>s.Id==qmlSelected) ?? active ?? (shells.Count>0?shells[0]:null);
            qmlSelected=current==null?null:current.Id;

            PageTabs(QmlPages,QmlPageLabels,qmlPage,i=>{qmlPage=QmlPages[i];Refresh();},"Dotfile section");

            Page("overview",delegate{
                GpuModeInspector();
                DesktopSwitchAnimationInspector(true);
                Section("Import & custom QML");
                Button("Import zip…",QmlImportZip);
                Button("Import folder…",QmlImportFolder);
                Button("New from template",QmlNewFromTemplate);
                Button("New custom QML…",QmlNewCustomDialog);

                if(shells.Count==0){
                    Explain("No QML dotfiles yet. Imported dotfiles and custom templates start off until you activate one.");
                    return;
                }

                Section("Active dotfile selector");
                Explain(active!=null?"Currently active: "+active.Name+" ("+active.Category+"). Activating another dotfile switches cleanly.":"Currently active: Windows Ricing (all QML dotfiles are off).");
                if(active!=null)QmlButton("Switch to Windows Ricing","Turns off "+active.Name+" so native Windows Ricing resumes.",QmlDeactivateAll);

                var status=QmlShells.ReadStatus(current);
                Section(current.Name+" ("+current.Category+")");
                Field("Shell name",current.Name,v=>{
                    if(String.IsNullOrWhiteSpace(v))return;
                    try{current.Manifest["name"]=v.Trim();QmlShells.Save(current);Note("Renamed the shell to "+v.Trim()+".");}
                    catch(Exception e){NoteError("Could not rename the shell. "+e.GetBaseException().Message);}
                    RebuildInspector();
                });
                Explain(QmlSourceText(current));
                QmlButton(current.Enabled?"Turn off "+current.Name:"Set "+current.Name+" as active dotfile",
                    current.Enabled?"Deactivates "+current.Name+" and restores Windows Ricing.":"Activates "+current.Name+" and turns off any other QML dotfile.",
                    ()=>QmlSetActive(current,!current.Enabled));

                if(current.HasEnd4Families){
                    Select("End-4 panel family",new[]{"Illogical Impulse (Material 3)","Waffle (Windows 11 bar)"},
                        QmlShells.GetEnd4PanelFamily(current)=="waffle"?1:0,
                        i=>{
                            try{
                                string fam=i==1?"waffle":"ii";
                                QmlShells.SetEnd4PanelFamily(current,fam);
                                Note("Switched "+current.Name+" panel family to "+(i==1?"Waffle":"Illogical Impulse")+".");
                                RebuildInspector();
                            }catch(Exception e){NoteError("Could not save panel family. "+e.GetBaseException().Message);}
                        });
                    Explain("Stored in home\\.config\\illogical-impulse\\config.json.");
                }
                if(current.HasSettingsQml)
                    QmlButton("Open dotfile settings","Opens settings.qml in a standalone QmlHost window.",()=>QmlOpenStandalone(current,current.SettingsQmlPath,"settings"),host!=null);
                if(current.HasWelcomeQml)
                    QmlButton("Open welcome app","Opens welcome.qml in a standalone QmlHost window.",()=>QmlOpenStandalone(current,current.WelcomeQmlPath,"welcome"),host!=null);

                QmlButton("Open folder","Opens "+current.Dir+" in File Explorer.",()=>QmlOpen("explorer.exe",current.Dir,"Opened "+current.Name+"’s folder."));
                string editor=QmlCodeEditor();
                QmlButton("Open in editor",editor==null?"No VS Code or Zed was found, so this opens File Explorer.":"Opens the QML in "+Path.GetFileNameWithoutExtension(editor)+".",
                    ()=>QmlOpen(editor??"explorer.exe",current.ConfigDir,"Opened "+current.Name+" for editing."));
                bool checking=qmlChecking.Contains(current.Id);
                QmlButton(checking?"Checking…":"Re-check",host==null?"Needs QmlHost.":"Runs compatibility overlays and QmlHost --check.",()=>QmlRecheck(current),host!=null && !checking);
                bool preview=QmlShells.PreviewRunning(current);
                if(preview)QmlButton("Stop","Stops the preview of "+current.Name+".",()=>QmlStop(current));
                else{
                    bool elsewhere=QmlShells.RunningElsewhere(current,status);
                    QmlButton("Run now (preview)",host==null?"Needs QmlHost.":elsewhere?current.Name+" is already running with Desktop Studio. Turn it off to preview it on its own.":
                        "Starts "+current.Name+" until you stop it or close Desktop Studio.",()=>QmlRunPreview(current),host!=null && !elsewhere);
                }
                QmlButton("Remove…","Moves "+current.Name+" to the Recycle Bin.",()=>QmlRemove(current));
            },qmlPage);

            Page("appearance",delegate{
                if(current==null){Explain("Select or import a QML dotfile first to configure its appearance and bar behaviour.");return;}
                Section("Colours & bar space");
                Check("Use Desktop Studio palette",Format.B(current.Manifest,"usePalette",false),v=>{
                    try{QmlShells.SetUsePalette(current,v);Note(v?current.Name+" uses your Desktop Studio colours.":current.Name+" keeps its own colours.");}
                    catch(Exception e){NoteError("Could not save "+current.Name+". "+e.GetBaseException().Message);}
                });
                Explain("Syncs your Desktop Studio palette into Material 3 / Caelestia / end-4 colour state files.");
                Check("Reserve bar edges for QML panels",Format.B(current.Manifest,"reserveEdges",true),v=>{
                    try{QmlShells.SetReserveEdges(current,v);Note(v?current.Name+" reserves screen edges for its bars.":current.Name+" lets windows extend under its bars.");}
                    catch(Exception e){NoteError("Could not save "+current.Name+". "+e.GetBaseException().Message);}
                });
                Explain("When on, maximized Windows apps stop at the QML shell's anchored bars.");
                Section("Windows taskbar & fullscreen");
                QmlTaskbarCheck(current);
                Check("Game mode: hide bars and pause shortcuts while a fullscreen game is in front",Format.B(current.Manifest,"gameMode",true),v=>{
                    try{QmlShells.SetGameMode(current,v);Note(v?current.Name+" steps aside while a fullscreen game or video is in front.":current.Name+" stays on top of fullscreen apps.");}
                    catch(Exception e){NoteError("Could not save "+current.Name+". "+e.GetBaseException().Message);}
                });
            },qmlPage);

            Page("tiling",delegate{
                if(current==null){Explain("Select or import a QML dotfile first to configure Hyprland window tiling and shortcuts.");return;}
                Section("Tiling window manager");
                QmlTilingCheck(current);
                Section("Hyprland dotfiles & workspace launch");
                Explain("Apps launched from your QML launcher, Hyprland keybinds or [workspace N] rules open directly onto the intended Windows virtual desktop instead of jumping back to Desktop 1.");
                if(current.HasHyprConfig){
                    Explain("Imported Hyprland configuration detected in home\\.config\\hypr (live-reloaded while the shell runs).");
                    QmlButton("Open Hyprland config","Opens "+current.HyprDir+" in File Explorer.",()=>QmlOpen("explorer.exe",current.HyprDir,"Opened "+current.Name+"’s Hyprland config."));
                }else{
                    Explain("Place a hyprland.conf or Lua config in home\\.config\\hypr to customize gaps, windowrules and global shortcuts.");
                }
            },qmlPage);

            Page("lock",delegate{
                if(current==null){Explain("Select or import a QML dotfile first to configure lock screen and diagnostics.");return;}
                Section("Lock screen & session");
                QmlLockModeCheck(current);

                var status=QmlShells.ReadStatus(current);
                bool preview=QmlShells.PreviewRunning(current);
                Section("Status");
                Explain(QmlStatusText(current,status,preview));
                if(status.Problem!=null)QmlLine(status.Problem,true);
                if(status.Errors.Count>0){
                    Label(status.State=="running"?"The last reload failed; the previous version keeps running":"Errors");
                    var caption=(TextBlock)Side.Children[Side.Children.Count-1];caption.TextWrapping=TextWrapping.Wrap;caption.TextTrimming=TextTrimming.None;
                    foreach(var e in status.Errors)QmlLine(e.Where+"  "+e.Message,true);
                }

                Section("Diagnostics");
                bool checking=qmlChecking.Contains(current.Id);
                var diagnostics=QmlShells.ReadDiagnostics(current);
                if(diagnostics==null)Explain(checking?"Checking…":host==null?"Not checked: QmlHost is not installed.":"Not checked yet. Choose Re-check.");
                else QmlDiagnosticsList(diagnostics);

                Section("Log");
                var lines=QmlShells.LogTail(current,200);
                if(lines.Count==0){Explain("Nothing logged yet. Engine warnings, errors and program output appear in logs\\qml.log.");return;}
                Label("Last "+lines.Count+" lines of logs\\qml.log");
                var log=new TextBox{Text=String.Join("\n",lines),IsReadOnly=true,TextWrapping=TextWrapping.NoWrap,AcceptsReturn=true,
                    FontFamily=new FontFamily("Cascadia Mono, Consolas"),FontSize=11,MaxHeight=240,
                    HorizontalScrollBarVisibility=ScrollBarVisibility.Auto,VerticalScrollBarVisibility=ScrollBarVisibility.Auto};
                AutomationProperties.SetName(log,"QML log for "+current.Name);
                log.Loaded+=delegate{log.ScrollToEnd();};
                Side.Children.Add(log);
            },qmlPage);
        }

        void QmlButton(string label,string help,Action action,bool enabled=true)
        {
            var b=new Button{Content=label,HorizontalAlignment=HorizontalAlignment.Stretch,HorizontalContentAlignment=HorizontalAlignment.Left,Margin=new Thickness(0,4,0,0),IsEnabled=enabled,ToolTip=help};
            AutomationProperties.SetName(b,label);
            AutomationProperties.SetHelpText(b,help);
            ToolTipService.SetShowOnDisabled(b,true);
            b.Click+=delegate{action();};
            Side.Children.Add(b);
        }

        void QmlLine(string text,bool error)
        {
            var t=Text(text,12,false);t.TextWrapping=TextWrapping.Wrap;t.TextTrimming=TextTrimming.None;t.Margin=new Thickness(0,2,0,3);
            t.Foreground=Brush(error?"#FF99A4":"#BDBDBD");t.Tag="explain";
            if(error)AutomationProperties.SetName(t,"Error: "+text);
            Side.Children.Add(t);
        }

        void QmlDiagnosticsList(QmlDiagnostics d)
        {
            if(d.Problem!=null){QmlLine(d.Problem,true);return;}
            Func<string,int> count=k=>d.Summary.ContainsKey(k)?d.Summary[k]:d.Items.Count(i=>i.Support==k);
            Explain(d.QmlFiles+" QML files · "+count("supported")+" supported · "+count("partial")+" partial · "+count("stub")+" stub · "+count("missing")+" missing");
            var groups=d.Attention().ToList();
            if(groups.Count==0){Explain("Everything this shell uses is supported on Windows.");return;}
            foreach(var group in groups){
                string title=group.Key=="missing"?"Missing on Windows":group.Key=="stub"?"Stubs (do nothing on Windows)":"Partly supported";
                Label(title+" · "+group.Count());
                foreach(var item in group){
                    string files=item.Files.Count==0?"":" · "+String.Join(", ",item.Files.Take(3))+(item.Files.Count>3?" and "+(item.Files.Count-3)+" more":"");
                    string uses=item.Count==1?"1 use":item.Count+" uses";
                    QmlLine(item.Name+" ("+item.Kind+") · "+uses+files+(item.Note.Length>0?" — "+item.Note:""),false);
                }
            }
        }

        static string QmlStateWord(QmlShell shell,QmlShellStatus status,bool preview)
        {
            string run=status.State=="running"?(status.Errors.Count>0?"Running · last reload failed":"Running"):
                status.State=="starting"?"Starting":status.State=="error"?"Error":status.State=="stopped"?"Stopped":"";
            if(preview && run.Length==0)run="Preview starting";
            string on=shell.Enabled?"Active":"Off";
            return run.Length>0?run+" · "+on:on+(shell.Acknowledged?"":" · not yet trusted");
        }

        static string QmlStatusText(QmlShell shell,QmlShellStatus status,bool preview)
        {
            if(status.State.Length==0)return preview?"Preview starting…":"Not running."+(shell.Enabled?" Desktop Studio starts it while Desktop Studio is running; use Preview now to test it standalone.":"");
            var parts=new List<string>{QmlStateWord(shell,status,preview)};
            if(status.Generation>0)parts.Add("generation "+status.Generation);
            DateTime when;
            if(DateTime.TryParse(status.LastReload,System.Globalization.CultureInfo.InvariantCulture,System.Globalization.DateTimeStyles.AdjustToUniversal|System.Globalization.DateTimeStyles.AssumeUniversal,out when))
                parts.Add("reloaded at "+when.ToLocalTime().ToString("HH:mm:ss"));
            if(status.Warnings>0)parts.Add(status.Warnings==1?"1 warning":status.Warnings+" warnings");
            return String.Join(" · ",parts);
        }

        static string QmlSourceText(QmlShell shell)
        {
            var source=shell.Manifest.ContainsKey("source")?shell.Manifest["source"] as Dictionary<string,object>:null;
            string kind=source==null?"":Format.S(source,"kind"),path=source==null?"":Format.S(source,"path"),subdir=source==null?"":Format.S(source,"subdir");
            string from=kind=="template"?"Made from the hello-bar template":
                kind=="custom"?"Custom QML shell"+(subdir.Length>0?" ("+subdir+")":""):
                kind.Length>0?"Imported from "+System.IO.Path.GetFileName(path.TrimEnd('\\'))+(subdir.Length>0?" › "+subdir:""):
                "Added by hand";
            return from+". Files: "+shell.Dir;
        }

        // ---- Actions -----------------------------------------------------------------------

        bool QmlConfirm(string title,string text)
        {
            if(qmlAsk!=null)return qmlAsk(title);
            if(test)return false;
            return MessageBox.Show(ActiveWindow,text,title,MessageBoxButton.YesNo,MessageBoxImage.Warning,MessageBoxResult.No)==MessageBoxResult.Yes;
        }

        // The security notice, asked once per shell before it first runs.
        bool QmlTrust(QmlShell shell)
        {
            if(shell.Acknowledged)return true;
            if(!QmlConfirm("Trust "+shell.Name+"?",QmlNotice+"\n\n"+shell.Name+" can read and change your files, start programs and reach the network, like any app you run.\n\nTrust and enable "+shell.Name+"?"))return false;
            QmlShells.Acknowledge(shell);
            return true;
        }

        void QmlSetActive(QmlShell shell,bool on)
        {
            try{
                if(on){
                    if(!QmlTrust(shell)){Note(shell.Name+" stays off.");Refresh();return;}
                    QmlShells.SetActive(shell);
                    qmlSelected=shell.Id;
                    SaveUiState();
                    if(!test && !runtimeRunning){
                        if(!File.Exists(path))Save();
                        StartTool("Runtime.exe","--profile "+Q(path),"Activated and starting "+shell.Name+"\u2026");
                        ExpectRuntime();
                    }else{
                        Note(shell.Name+" is now the active QML dotfile. Other QML shells are off.");
                    }
                }else{
                    QmlShells.SetEnabled(shell,false);
                    Note(shell.Name+" is off. Windows Ricing is active.");
                }
            }catch(Exception e){NoteError("Could not change "+shell.Name+". "+e.GetBaseException().Message);}
            Refresh();
        }

        void QmlDeactivateAll()
        {
            try{
                var active=QmlShells.ActiveShell();
                QmlShells.SetActive(null);
                Note(active!=null?"Turned off "+active.Name+". Windows Ricing is active.":"Windows Ricing is active (all QML dotfiles are off).");
            }catch(Exception e){NoteError("Could not turn off QML dotfiles. "+e.GetBaseException().Message);}
            Refresh();
        }

        void QmlOpenStandalone(QmlShell shell,string qmlFile,string label)
        {
            if(test){Note("Standalone QML apps do not start in tests.");return;}
            try{
                if(!QmlTrust(shell)){Note(shell.Name+" "+label+" was not opened.");return;}
                QmlShells.OpenStandaloneApp(shell,qmlFile);
                Note("Opened "+shell.Name+" "+label+".");
            }catch(Exception e){NoteError("Could not open "+shell.Name+" "+label+". "+e.GetBaseException().Message);}
            Refresh();
        }

        void QmlImportZip()
        {
            var dialog=new OpenFileDialog{Filter="Zip archive (*.zip)|*.zip",Title="Import a QML dotfile archive"};
            if(dialog.ShowDialog(ActiveWindow)!=true)return;
            string zip=dialog.FileName;
            QmlImport(()=>QmlShells.ZipCandidates(zip),sub=>QmlShells.ImportZip(zip,sub));
        }

        void QmlImportFolder()
        {
            string folder;
            using(var dialog=new Forms.FolderBrowserDialog{Description="Choose the folder with shell.qml (or a dotfiles repo folder containing .config/quickshell)",ShowNewFolderButton=false}){
                var owner=new Forms.NativeWindow();
                owner.AssignHandle(ActiveWindowHandle);
                try{
                    if(dialog.ShowDialog(owner)!=Forms.DialogResult.OK)return;
                    folder=dialog.SelectedPath;
                }finally{owner.ReleaseHandle();}
            }
            QmlImport(()=>QmlShells.FolderCandidates(folder),sub=>QmlShells.ImportFolder(folder,sub));
        }

        void QmlImport(Func<List<string>> candidates,Func<string,QmlShell> import)
        {
            QmlShell shell;
            try{
                var roots=candidates();
                if(roots.Count==0){NoteError("Could not import: no shell.qml was found.");return;}
                string sub=roots.Count==1?roots[0]:QmlChooseRoot(roots);
                if(sub==null){Note("Import cancelled.");return;}
                shell=import(sub);
            }catch(Exception e){NoteError("Could not import the shell. "+e.GetBaseException().Message);return;}
            QmlShown(shell,"Imported "+shell.Name+". Activate it when you are ready.");
            QmlRecheck(shell);
        }

        void QmlNewFromTemplate()
        {
            try{
                var shell=QmlShells.CreateFromTemplate("Hello bar");
                QmlShown(shell,"Created "+shell.Name+" from the template. Open in editor to customize it.");
                QmlRecheck(shell);
            }catch(Exception e){NoteError("Could not create the shell. "+e.GetBaseException().Message);}
        }

        void QmlNewCustomDialog()
        {
            if(test){
                try{
                    var created=QmlShells.CreateCustom("Custom QML","workspace-bar");
                    QmlShown(created,"Created "+created.Name+".");
                }catch(Exception e){NoteError("Could not create custom QML. "+e.GetBaseException().Message);}
                return;
            }
            var nameBox=new TextBox{Text="My QML Shell",Margin=new Thickness(0,4,0,12)};
            AutomationProperties.SetName(nameBox,"Shell name");
            var list=new ListBox{Height=170,Margin=new Thickness(0,4,0,12)};
            foreach(var item in QmlShells.TemplateCatalog)list.Items.Add(item[1]+" — "+item[2]);
            list.SelectedIndex=0;
            AutomationProperties.SetName(list,"Starter template");
            var ok=new Button{Content="Create",IsDefault=true,MinWidth=96,Margin=new Thickness(0,0,8,0)};
            var cancel=new Button{Content="Cancel",IsCancel=true,MinWidth=96};
            var buttons=new StackPanel{Orientation=Orientation.Horizontal,HorizontalAlignment=HorizontalAlignment.Right};
            buttons.Children.Add(ok);buttons.Children.Add(cancel);
            var body=new StackPanel{Margin=new Thickness(18)};
            body.Children.Add(Text("Name",12,true));
            body.Children.Add(nameBox);
            body.Children.Add(Text("Starter template",12,true));
            body.Children.Add(list);
            body.Children.Add(buttons);
            var dialog=new Window{Title="New custom QML shell",Content=body,Width=500,SizeToContent=SizeToContent.Height,Owner=ActiveWindow,
                WindowStartupLocation=WindowStartupLocation.CenterOwner,ResizeMode=ResizeMode.NoResize,ShowInTaskbar=false,
                Background=window.Background,Foreground=window.Foreground,FontFamily=window.FontFamily,FontSize=window.FontSize};
            dialog.Resources.MergedDictionaries.Add(window.Resources);
            ok.Click+=delegate{dialog.DialogResult=true;};
            dialog.Loaded+=delegate{nameBox.Focus();nameBox.SelectAll();};
            if(dialog.ShowDialog()!=true || list.SelectedIndex<0)return;
            try{
                string tplKey=QmlShells.TemplateCatalog[list.SelectedIndex][0];
                string chosenName=String.IsNullOrWhiteSpace(nameBox.Text)?QmlShells.TemplateCatalog[list.SelectedIndex][1]:nameBox.Text.Trim();
                var shell=QmlShells.CreateCustom(chosenName,tplKey);
                QmlShown(shell,"Created "+shell.Name+". Open in editor to write your QML.");
                QmlRecheck(shell);
            }catch(Exception e){NoteError("Could not create the shell. "+e.GetBaseException().Message);}
        }

        void QmlShown(QmlShell shell,string message)
        {
            qmlSelected=shell.Id;
            if(mode!="qml")ShowView("qml",false);else Refresh();
            Note(message);
        }

        // Several shells in one archive: the person picks one.
        string QmlChooseRoot(IList<string> roots)
        {
            if(qmlAsk!=null)return roots[roots.Count-1];
            var list=new ListBox{Height=180,Margin=new Thickness(0,8,0,8)};
            foreach(string r in roots)list.Items.Add(r.Length==0?"(top folder)":r);
            list.SelectedIndex=0;
            AutomationProperties.SetName(list,"Shells in this archive");
            var ok=new Button{Content="Import",IsDefault=true,MinWidth=90,Margin=new Thickness(0,0,8,0)};
            var cancel=new Button{Content="Cancel",IsCancel=true,MinWidth=90};
            var buttons=new StackPanel{Orientation=Orientation.Horizontal,HorizontalAlignment=HorizontalAlignment.Right};
            buttons.Children.Add(ok);buttons.Children.Add(cancel);
            var prompt=Text("This archive holds more than one QML shell. Choose the one to import.",13,false);
            prompt.TextWrapping=TextWrapping.Wrap;prompt.TextTrimming=TextTrimming.None;
            var body=new StackPanel{Margin=new Thickness(16)};
            body.Children.Add(prompt);body.Children.Add(list);body.Children.Add(buttons);
            var dialog=new Window{Title="Choose a shell",Content=body,Width=520,SizeToContent=SizeToContent.Height,Owner=ActiveWindow,
                WindowStartupLocation=WindowStartupLocation.CenterOwner,ResizeMode=ResizeMode.NoResize,ShowInTaskbar=false,
                Background=window.Background,Foreground=window.Foreground,FontFamily=window.FontFamily,FontSize=window.FontSize};
            dialog.Resources.MergedDictionaries.Add(window.Resources);
            ok.Click+=delegate{dialog.DialogResult=true;};
            list.MouseDoubleClick+=delegate{if(list.SelectedIndex>=0)dialog.DialogResult=true;};
            dialog.Loaded+=delegate{list.Focus();};
            if(dialog.ShowDialog()!=true || list.SelectedIndex<0)return null;
            return roots[list.SelectedIndex];
        }

        void QmlRecheck(QmlShell shell)
        {
            if(QmlShells.FindHost()==null){Note("QmlHost is not installed, so "+shell.Name+" was not checked.");return;}
            if(test || !qmlChecking.Add(shell.Id))return;
            Refresh();
            QmlShells.CheckAsync(shell).ContinueWith(t=>window.Dispatcher.BeginInvoke((Action)delegate{
                qmlChecking.Remove(shell.Id);
                var result=t.Result;
                if(result.Ran && !result.TimedOut && result.ExitCode<=1)Note(result.Message);else NoteError(result.Message);
                Refresh();
            }));
        }

        void QmlRunPreview(QmlShell shell)
        {
            if(test){Note("Previews do not start in tests.");return;}
            try{
                if(!QmlTrust(shell)){Note(shell.Name+" did not start.");return;}
                QmlShells.RunPreview(shell);
                Note("Started a preview of "+shell.Name+". It stops when you choose Stop or close Desktop Studio.");
            }catch(Exception e){NoteError("Could not start "+shell.Name+". "+e.GetBaseException().Message);}
            Refresh();
        }

        void QmlStop(QmlShell shell)
        {
            QmlShells.StopPreview(shell).ContinueWith(t=>window.Dispatcher.BeginInvoke((Action)delegate{Note("Stopped "+shell.Name+".");Refresh();}));
        }

        void QmlRemove(QmlShell shell)
        {
            if(!QmlConfirm("Remove "+shell.Name+"?","Move "+shell.Name+" and its settings to the Recycle Bin?\n\n"+shell.Dir))return;
            try{
                if(QmlShells.PreviewRunning(shell))QmlShells.StopPreview(shell).Wait(4000);
                // Turned off first, so the runtime stops its host and releases the shell's files.
                if(shell.Enabled){QmlShells.SetEnabled(shell,false);if(!test)QmlShells.WaitStoppedElsewhere(shell,5000);}
                string where=QmlShells.Remove(shell,!test);
                if(qmlSelected==shell.Id)qmlSelected=null;
                Note("Moved "+shell.Name+" to the "+(where=="Recycle Bin"?"Recycle Bin":"shells trash folder")+".");
            }catch(Exception e){NoteError("Could not remove "+shell.Name+". "+e.GetBaseException().Message);}
            Refresh();
        }

        void QmlOpen(string exe,string target,string message)
        {
            if(test){Note(message);return;}
            try{
                bool shell=exe.EndsWith(".cmd",StringComparison.OrdinalIgnoreCase);
                var info=new ProcessStartInfo(exe,"\""+target.TrimEnd('\\')+"\""){UseShellExecute=exe=="explorer.exe",CreateNoWindow=shell};
                using(Process.Start(info)){}
                Note(message);
            }catch(Exception e){NoteError("Could not open "+target+". "+e.GetBaseException().Message);}
        }

        // VS Code, then Zed: the usual install places, then PATH.
        static string QmlCodeEditor()
        {
            string local=Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData);
            string programs=Environment.GetFolderPath(Environment.SpecialFolder.ProgramFiles);
            var places=new List<string>{
                System.IO.Path.Combine(local,@"Programs\Microsoft VS Code\Code.exe"),System.IO.Path.Combine(programs,@"Microsoft VS Code\Code.exe"),
                System.IO.Path.Combine(local,@"Programs\Zed\Zed.exe"),System.IO.Path.Combine(programs,@"Zed\Zed.exe")};
            string found=places.FirstOrDefault(File.Exists);
            if(found!=null)return found;
            foreach(string dir in (Environment.GetEnvironmentVariable("PATH")??"").Split(';'))
                foreach(string exe in new[]{"code.cmd","zed.exe"}){
                    try{string p=System.IO.Path.Combine(dir.Trim().Trim('"'),exe);if(dir.Trim().Length>0 && File.Exists(p))return p;}catch(ArgumentException){}
                }
            return null;
        }

        // Refreshes the workspace when the host writes status.json (or diagnostics, logs, manifests) or a shell
        // folder appears or goes. Not in tests or renders.
        void EnsureQmlWatch()
        {
            if(test || qmlWatch!=null)return;
            string root=QmlShells.Root;
            if(!Directory.Exists(root))return;
            try{
                qmlTimer=new DispatcherTimer{Interval=TimeSpan.FromMilliseconds(600)};
                qmlTimer.Tick+=delegate{
                    qmlTimer.Stop();
                    if(mode!="qml" || SettingsQuery.Length>0)return;
                    if(Keyboard.FocusedElement is TextBox && Side.IsKeyboardFocusWithin){qmlTimer.Start();return;}
                    Refresh();
                };
                qmlWatch=new FileSystemWatcher(root){IncludeSubdirectories=true,
                    NotifyFilter=NotifyFilters.LastWrite|NotifyFilters.FileName|NotifyFilters.DirectoryName|NotifyFilters.Size};
                FileSystemEventHandler changed=(s,e)=>{
                    string rel=e.FullPath.Length>root.Length?e.FullPath.Substring(root.TrimEnd('\\').Length+1):"";
                    string leaf=System.IO.Path.GetFileName(e.FullPath);
                    bool topFolder=rel.Length>0 && rel.IndexOf('\\')<0;
                    if(!(topFolder || leaf=="status.json" || leaf=="diagnostics.json" || leaf=="shell.json" || leaf=="qml.log"))return;
                    // Throttled, not debounced: a busy log still refreshes the page every 600 ms.
                    window.Dispatcher.BeginInvoke((Action)delegate{if(!qmlTimer.IsEnabled)qmlTimer.Start();});
                };
                qmlWatch.Changed+=changed;qmlWatch.Created+=changed;qmlWatch.Deleted+=changed;
                qmlWatch.Renamed+=(s,e)=>changed(s,e);
                qmlWatch.EnableRaisingEvents=true;
            }catch(Exception){qmlWatch=null;}
        }
    }
}
