using System;
using System.Collections;
using System.Collections.Generic;
using System.Diagnostics;
using System.IO;
using System.Linq;
using System.Windows.Threading;
using System.Globalization;
using System.Text;
using System.Threading.Tasks;
using System.Windows.Controls;
using System.Windows.Input;
using System.Web.Script.Serialization;
using Microsoft.Win32;
using Json = System.Collections.Generic.Dictionary<string, object>;

namespace DesktopStudio
{
    internal sealed partial class Editor
    {
        FileSystemWatcher mediaWatch;
        DispatcherTimer mediaDebounce;
        string mediaSignature="";
        Json mediaState=new Json();
        List<Json> endpoints;
        bool loadingEndpoints;
        TextBox pendingMediaField;
        string MediaFolder{get{return Path.Combine(Path.GetDirectoryName(path),"media-session");}}
        bool MediaSelected{
            get{return mode=="layout" && SelectedWidgets.Any(w=>{
                string type=Format.S(w,"type");
                return type=="nowPlaying" || type=="lyrics" || type=="visualizer";
            });}
        }
        void StopMediaWatch(){
            if(mediaWatch!=null){mediaWatch.Dispose();mediaWatch=null;}
            if(mediaDebounce!=null){mediaDebounce.Stop();mediaDebounce=null;}
            if(pendingMediaField!=null){pendingMediaField.LostKeyboardFocus-=OnMediaFieldBlur;pendingMediaField=null;}
        }
        void OnMediaFieldBlur(object sender,KeyboardFocusChangedEventArgs e)
        {
            ((TextBox)sender).LostKeyboardFocus-=OnMediaFieldBlur;
            pendingMediaField=null;
            window.Dispatcher.BeginInvoke((Action)RefreshMediaInspector,DispatcherPriority.Background);
        }
        void RefreshMediaInspector()
        {
            if(!MediaSelected||(!test&&!window.IsVisible))return;
            // An open dropdown would close under the user: refresh once it closes.
            var list=Side.IsKeyboardFocusWithin?FocusMemory.Owner(Side,Keyboard.FocusedElement as System.Windows.DependencyObject) as ComboBox:null;
            if(list!=null && list.IsDropDownOpen){
                EventHandler closed=null;
                closed=delegate{list.DropDownClosed-=closed;window.Dispatcher.BeginInvoke((Action)RefreshMediaInspector,DispatcherPriority.Background);};
                list.DropDownClosed+=closed;
                return;
            }
            var input=Keyboard.FocusedElement as TextBox;
            if(input!=null && Side.IsAncestorOf(input)){
                if(input!=pendingMediaField){
                    if(pendingMediaField!=null)pendingMediaField.LostKeyboardFocus-=OnMediaFieldBlur;
                    pendingMediaField=input;input.LostKeyboardFocus+=OnMediaFieldBlur;
                }
            }else Refresh();
        }
        Json ReadState()
        {
            string file=Path.Combine(MediaFolder,"state.json");
            if(!File.Exists(file) || new FileInfo(file).Length>1024*1024)return new Json();
            using(var stream=new FileStream(file,FileMode.Open,FileAccess.Read,FileShare.ReadWrite|FileShare.Delete))
            using(var reader=new StreamReader(stream))return new JavaScriptSerializer().DeserializeObject(reader.ReadToEnd()) as Json ?? new Json();
        }
        static string[] Sources(Json state)
        {
            IList list=state.ContainsKey("sources")?state["sources"] as IList:null;
            return list==null?new string[0]:list.Cast<object>().OfType<string>().Where(x=>!String.IsNullOrWhiteSpace(x)).Distinct().ToArray();
        }
        static string Signature(Json state)
        {
            return String.Join("\n",new[]{Format.S(state,"artist"),Format.S(state,"title"),Format.S(state,"album"),Format.S(state,"recordingLength"),Format.S(state,"source"),Format.S(state,"status"),Value(state,"offsetMs"),Format.S(state,"lyricMode"),Format.S(state,"lyricStatus"),Format.S(state,"lyricSource")}.Concat(Sources(state)));
        }
        // 1 requests player metadata, 2 also requests lyrics for the foreground inspector.
        int PlaybackInspectorDemand(bool foreground)
        {
            if(!foreground || mode!="layout")return 0;
            int demand=0;
            foreach(var item in SelectedWidgets){
                if(!Format.B(item,"enabled",true))continue;
                string type=Format.S(item,"type");
                if(type=="lyrics")return 2;
                if(type=="nowPlaying")demand=1;
            }
            return demand;
        }
        void SyncInspectorDemand()
        {
            if(publishInspectorDemand!=null)publishInspectorDemand(PlaybackInspectorDemand(window.IsActive && window.IsVisible && window.WindowState!=System.Windows.WindowState.Minimized));
        }
        void ReadInspectorSnapshot(bool refresh=true)
        {
            if(mediaDebounce==null)return;
            mediaDebounce.Stop();
            try {
                mediaState=ReadState();
                string sig=Signature(mediaState);
                if(sig==mediaSignature)return;
                mediaSignature=sig;
                if(refresh)RefreshMediaInspector();
            } catch(IOException ex){
                int error=ex.HResult & 0xffff;
                if(error==32 || error==33){ // Sharing or byte-range lock. Unlocking sends no file notification.
                    mediaDebounce.Interval=TimeSpan.FromMilliseconds(Math.Max(120,Math.Min(15000,mediaDebounce.Interval.TotalMilliseconds*2)));
                    mediaDebounce.Start();
                }
            }catch(ArgumentException){}
        }
        void SyncMediaWatch()
        {
            SyncInspectorDemand();
            if(!MediaSelected||(!test&&!window.IsVisible)){StopMediaWatch();return;}
            if(test||mediaWatch!=null)return;
            try{
                Directory.CreateDirectory(MediaFolder);
                mediaDebounce=new DispatcherTimer{Interval=TimeSpan.FromMilliseconds(120)};
                mediaDebounce.Tick+=delegate{ReadInspectorSnapshot();};
                mediaWatch=new FileSystemWatcher(MediaFolder,"state.json"){NotifyFilter=NotifyFilters.LastWrite|NotifyFilters.FileName};
                Action notify=()=>window.Dispatcher.BeginInvoke((Action)delegate{
                    if(mediaDebounce==null)return;
                    if(mediaDebounce.Interval.TotalMilliseconds!=120)mediaDebounce.Interval=TimeSpan.FromMilliseconds(120);
                    if(!mediaDebounce.IsEnabled)mediaDebounce.Start();
                });
                mediaWatch.Changed+=delegate{notify();};mediaWatch.Created+=delegate{notify();};mediaWatch.Renamed+=delegate{notify();};mediaWatch.Deleted+=delegate{notify();};
                mediaWatch.Error+=delegate{notify();};
                mediaWatch.EnableRaisingEvents=true;
                ReadInspectorSnapshot(false);
            }catch(Exception e){StopMediaWatch();Note("Media settings are unavailable. "+e.GetBaseException().Message);}
        }
        void MediaInspector(Json w)
        {
            string t=Format.S(w,"type");if(t!="nowPlaying"&&t!="lyrics"&&t!="visualizer")return;
            if(t=="visualizer"){
                Select("Display style",new[]{"Spectrum bars","Waveform"},Format.S(w,"visualizerMode","spectrum")=="waveform"?1:0,i=>Change(()=>w["visualizerMode"]=i==1?"waveform":"spectrum","Updated visualizer style."));
            }
            Section("Shared playback settings");
            Explain("These settings affect every media widget in this profile.");
            if(t=="visualizer")VisualizerProfileSettings();
            else PlayerSettings(t=="lyrics");
        }

        void MergedMedia(Json[] items)
        {
            var visualizers=items.Where(w=>Format.S(w,"type")=="visualizer").ToArray();
            bool lyrics=items.Any(w=>Format.S(w,"type")=="lyrics");
            bool player=lyrics || items.Any(w=>Format.S(w,"type")=="nowPlaying");
            if(visualizers.Length>0){
                Section("Visualizer");
                MergedChoice("Display style",visualizers,items.Length,new[]{"Spectrum bars","Waveform"},
                    w=>Format.S(w,"visualizerMode","spectrum")=="waveform"?1:0,
                    (w,i)=>w["visualizerMode"]=i==1?"waveform":"spectrum");
            }
            if(visualizers.Length==0 && !player)return;
            Section("Shared playback settings");
            Explain("These settings affect media widgets throughout this profile.");
            if(visualizers.Length>0)VisualizerProfileSettings();
            if(player)PlayerSettings(lyrics);
        }

        void VisualizerProfileSettings()
        {
            string selectedDevice=Format.S(layout,"audioDevice");
            var devices=new List<Json>{new Json{{"id",""},{"name","Default output"}}};
            if(endpoints!=null)devices.AddRange(endpoints);
            if(!devices.Any(d=>Format.S(d,"id")==selectedDevice))devices.Add(new Json{{"id",selectedDevice},{"name","Saved output · disconnected"}});
            Select("Audio output",devices.Select(d=>Format.S(d,"name")).ToArray(),devices.FindIndex(d=>Format.S(d,"id")==selectedDevice),
                i=>Change(()=>layout["audioDevice"]=Format.S(devices[i],"id"),"Updated visualizer output."));
            if(endpoints==null&&!loadingEndpoints&&!test)LoadDevices();
            Button("Refresh outputs",LoadDevices);
            Select("Animation frame cap",new[]{"30 FPS","60 FPS"},Format.N(layout,"visualizerFps",30)==60?1:0,i=>Change(()=>layout["visualizerFps"]=i==1?60:30,"Updated visualizer refresh rate."));
            DecimalField("Input gain","visualizerGain",1,.25,4);
            DecimalField("Smoothing","visualizerSmoothing",.4,0,.95);
        }

        void PlayerSettings(bool lyrics)
        {
            string chosen=Format.S(layout,"mediaSource");
            var apps=new List<string>{""};apps.AddRange(Sources(mediaState));if(chosen.Length>0&&!apps.Contains(chosen))apps.Add(chosen);
            Select("Preferred player",apps.Select(id=>id==""?"Follow active player":id).ToArray(),apps.IndexOf(chosen),i=>Change(()=>layout["mediaSource"]=apps[i],"Updated preferred player."));
            if(lyrics){Check("Look up online lyrics",Format.B(layout,"onlineLyrics",true),v=>Change(()=>layout["onlineLyrics"]=v,"Updated lyrics lookup."));LyricProviderChoices();}
            Json current=mediaState;
            string title=Format.S(current,"title"),playerStatus=Format.S(current,"status");
            if(title.Length>0){
                Section(title);string artist=Format.S(current,"artist");if(artist.Length>0)Explain(artist);
            }else if(playerStatus.Length==0 || playerStatus=="Off"){
                Explain("Apply the layout and select an enabled playback widget to read its player.");
            }else Explain(playerStatus);
            if(Format.N(current,"workerPid",0)>0 && playerStatus!="Off")
                Button("Reconnect player",ReconnectPlayer);
            if(lyrics){
                if(title.Length>0){
                    string lyricMode=Format.S(current,"lyricMode"),lyricStatus=Format.S(current,"lyricStatus"),provider=Format.S(current,"lyricSource");
                    if(lyricStatus.Length>0)Explain(provider.Length>0?lyricStatus+" · "+provider:lyricStatus);
                    if(lyricMode=="ambiguous")Explain("An album or duration from the player can identify the recording. You can also import timed lyrics for this track.");
                    if(lyricMode=="unavailable"||lyricMode=="no-match"||lyricMode=="plain"||lyricMode=="ambiguous")
                        Button("Retry lyric lookup",()=>SendMedia("retryLyrics","",current));
                    Field("Timing offset (ms)",Format.N(current,"offsetMs",0).ToString(CultureInfo.InvariantCulture),v=>{
                        int ms;if(!Int32.TryParse(v,NumberStyles.Integer,CultureInfo.InvariantCulture,out ms)||Math.Abs((long)ms)>600000){Refresh();Note("Use a timing offset between −600000 and 600000 ms.");return;}
                        SendMedia("offset",ms.ToString(CultureInfo.InvariantCulture),current);
                    });
                    Button("Import timed lyrics…",delegate{
                        var dialog=new OpenFileDialog{Filter="Timed lyrics and subtitles (*.lrc;*.srt;*.vtt)|*.lrc;*.srt;*.vtt",Title="Import timed lyrics for "+title};
                        if(dialog.ShowDialog(ActiveWindow)==true)SendMedia("importLrc",dialog.FileName,current);
                    });
                }
                if(title.Length>0 && playerStatus.StartsWith("Command ",StringComparison.OrdinalIgnoreCase))Explain(playerStatus);
            }
        }
        void DecimalField(string title,string key,double fallback,double min,double max)
        {
            object raw;double number=fallback;
            if(layout.TryGetValue(key,out raw)&&raw!=null){
                double parsed;if(Double.TryParse(Convert.ToString(raw,CultureInfo.InvariantCulture),NumberStyles.Float,CultureInfo.InvariantCulture,out parsed)&&parsed>=min&&parsed<=max)number=parsed;
            }
            string range=min.ToString("0.##",CultureInfo.CurrentCulture)+"–"+max.ToString("0.##",CultureInfo.CurrentCulture);
            Field(title+" ("+range+")",number.ToString("0.##",CultureInfo.CurrentCulture),v=>{
                double parsed;if((!Double.TryParse(v,NumberStyles.Float,CultureInfo.CurrentCulture,out parsed)&&!Double.TryParse(v,NumberStyles.Float,CultureInfo.InvariantCulture,out parsed))||Double.IsNaN(parsed)||parsed<min||parsed>max){Refresh();Note("Enter a value within "+range+".");return;}
                Change(()=>layout[key]=parsed,"Updated "+title.ToLowerInvariant()+".");
            });
        }
        void LoadDevices()
        {
            if(loadingEndpoints)return;loadingEndpoints=true;
            Task.Factory.StartNew(delegate{
                var found=new List<Json>();string error=null;
                try{
                    var info=new ProcessStartInfo(Path.Combine(AppDomain.CurrentDomain.BaseDirectory,"Media.exe"),"--devices"){UseShellExecute=false,CreateNoWindow=true,RedirectStandardOutput=true,RedirectStandardError=true,StandardOutputEncoding=new UTF8Encoding(false)};
                    using(var p=Process.Start(info)){
                        var output=p.StandardOutput.ReadToEndAsync();var errors=p.StandardError.ReadToEndAsync();
                        if(!p.WaitForExit(4000)){p.Kill();throw new IOException("The audio service did not reply.");}
                        if(p.ExitCode!=0)throw new IOException(errors.Result.Trim());
                        IList result=new JavaScriptSerializer().DeserializeObject(output.Result) as IList;
                        if(result!=null)found.AddRange(result.Cast<object>().OfType<Json>().Where(d=>Format.S(d,"id").Length>0));
                    }
                }catch(Exception e){error=e.GetBaseException().Message;}
                if(window.Dispatcher.HasShutdownStarted)return;
                window.Dispatcher.BeginInvoke((Action)delegate{endpoints=found;loadingEndpoints=false;RefreshMediaInspector();if(error!=null)Note("Could not list audio outputs. "+error);});
            });
        }
        void WriteMediaCommand(Json request)
        {
            request["id"]=Guid.NewGuid().ToString("N");
            string dest=Path.Combine(MediaFolder,"command.json"),temp=dest+"."+Guid.NewGuid().ToString("N")+".tmp";
            try{File.WriteAllText(temp,new JavaScriptSerializer().Serialize(request),new UTF8Encoding(false));if(File.Exists(dest))File.Replace(temp,dest,null);else File.Move(temp,dest);}
            finally{if(File.Exists(temp))File.Delete(temp);}
        }
        void ReconnectPlayer()
        {
            try{
                var live=ReadState();
                if(Format.N(live,"workerPid",0)<=0 || Format.S(live,"status")=="Off"){
                    Note("Show a playback widget on the desktop to reconnect its player.");return;
                }
                WriteMediaCommand(new Json{{"action","reconnectPlayer"}});
                Note("Reconnecting to Windows media sessions.");
            }catch(Exception e){Note("Could not reconnect to the player. "+e.GetBaseException().Message);}
        }
        internal void SendMedia(string action,string value,Json expected)
        {
            try{
                var live=ReadState();
                foreach(string k in new[]{"artist","title","album","recordingLength","source"})if(Format.S(live,k)!=Format.S(expected,k)){Note("The track changed. Select the new track before editing its lyrics.");return;}
                if(Format.S(live,"title").Length==0){Note("Play a track first.");return;}
                var request=new Json{{"action",action},{"value",value},{"expectedTitle",Format.S(expected,"title")},{"expectedArtist",Format.S(expected,"artist")},{"expectedAlbum",Format.S(expected,"album")},{"expectedSource",Format.S(expected,"source")}};
                if(expected.ContainsKey("recordingLength"))request["expectedLength"]=Format.S(expected,"recordingLength");
                WriteMediaCommand(request);
                Note(action=="retryLyrics"?"Requested a new lyric lookup.":action=="offset"?"Sent the timing correction to the player widget.":"Sent the timed lyrics to the player widget.");
            }catch(Exception e){Note("Could not update lyrics. "+e.GetBaseException().Message);}
        }
    }
}
