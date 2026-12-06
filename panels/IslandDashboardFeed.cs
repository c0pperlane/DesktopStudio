using System;
using System.Collections.Generic;
using System.IO;
using System.Linq;
using System.Net.NetworkInformation;
using System.Runtime.InteropServices;
using System.Threading.Tasks;
using System.Windows.Media;
using System.Windows.Media.Imaging;
using System.Windows.Threading;
using Windows.Devices.Radios;
using Windows.Foundation;
using Windows.Networking.Connectivity;
using Manager=Windows.Media.Control.GlobalSystemMediaTransportControlsSessionManager;
using Session=Windows.Media.Control.GlobalSystemMediaTransportControlsSession;
using Status=Windows.Media.Control.GlobalSystemMediaTransportControlsSessionPlaybackStatus;

namespace DesktopStudio.Panels
{
    // Live data for the hover dashboard. Nothing is read while the island rests: the pointer arming
    // the dashboard prefetches, an open dashboard refreshes once a second, closing stops everything.
    // Media comes from the same Windows media session Media.exe reads; Wi-Fi and Bluetooth use the
    // control center's radios; meters use the runtime's sensor sources (processor times, memory
    // load, the GPU Engine counters, the battery report); notifications come from Windows' history.
    internal sealed class IslandDashboardFeed : IDisposable
    {
        readonly Dispatcher dispatcher;
        readonly Action<IslandDashboardData> publish;
        readonly bool notificationsAllowed;
        readonly DispatcherTimer tick;
        bool running,disposed,managerAsked,radiosAsked,mediaBusy,artBusy;
        Manager manager;
        Radio wifi,bluetooth;
        // Media snapshot
        bool hasMedia,playing;
        string title,artist,source,artKey;
        double position=-1,duration=-1;
        DateTime positionAt;
        ImageSource art;
        // Meters
        long idle0,kernel0,user0;
        double cpu=Double.NaN;
        GpuCounter gpu;
        // Slower reads
        DateTime notesAt=DateTime.MinValue,drivesAt=DateTime.MinValue,vpnAt=DateTime.MinValue;
        readonly List<IslandDashboardData.Note> notes=new List<IslandDashboardData.Note>();
        readonly List<IslandDashboardData.Drive> drives=new List<IslandDashboardData.Drive>();
        string notesProblem;
        bool vpnPresent,vpnUp;

        internal IslandDashboardData Last{get;private set;}

        internal IslandDashboardFeed(Dispatcher dispatcher,bool notifications,Action<IslandDashboardData> publish)
        {
            this.dispatcher=dispatcher;this.publish=publish;notificationsAllowed=notifications;
            tick=new DispatcherTimer(DispatcherPriority.Background,dispatcher){Interval=TimeSpan.FromSeconds(1)};
            tick.Tick+=delegate{Refresh();};
        }

        // WinRT completions arrive on a worker thread; every continuation resumes on the island's dispatcher.
        Task<T> Ui<T>(IAsyncOperation<T> operation)
        {
            var done=new TaskCompletionSource<T>();
            NotificationPanel.Complete(operation).ContinueWith(task=>{
                if(dispatcher.HasShutdownStarted)return;
                dispatcher.BeginInvoke((Action)delegate{
                    if(task.IsFaulted)done.TrySetException(task.Exception.InnerExceptions);
                    else if(task.IsCanceled)done.TrySetCanceled();
                    else done.TrySetResult(task.Result);
                });
            },TaskContinuationOptions.ExecuteSynchronously);
            return done.Task;
        }

        internal void Prefetch()
        {
            if(disposed)return;
            SampleCpu();
            if(gpu==null)gpu=GpuCounter.Open();
            if(gpu!=null)gpu.Sample();
            AskManager();AskRadios();
            ReadMedia();
            Publish();
        }
        internal void Start()
        {
            if(disposed)return;
            if(!running){running=true;Prefetch();tick.Start();}
        }
        internal void Stop()
        {
            running=false;tick.Stop();
            if(gpu!=null){gpu.Dispose();gpu=null;}
            cpu=Double.NaN;idle0=kernel0=user0=0;
        }
        public void Dispose(){disposed=true;Stop();}

        void Refresh()
        {
            if(!running || disposed)return;
            SampleCpu();
            if(gpu!=null)gpu.Sample();
            ReadMedia();
            Publish();
        }

        void Publish()
        {
            if(disposed)return;
            var now=DateTime.Now;
            var d=new IslandDashboardData{Now=now,HasMedia=hasMedia,Playing=playing,Title=title,Artist=artist,Source=source,Art=art,Duration=duration};
            if(hasMedia && position>=0)
                d.Position=Math.Min(duration>0?duration:Double.MaxValue,position+(playing?(now-positionAt).TotalSeconds:0));
            // Toggles
            bool wifiOn=wifi!=null && wifi.State==RadioState.On;
            d.Toggles.Add(new IslandDashboardData.Tile{Id="wifi",Name="Wi-Fi",Glyph="",On=wifiOn,
                State=wifi==null?"Settings":ControlCenter.WifiState(wifiOn,wifiOn?NetworkName():null),Action=wifi==null});
            bool btOn=bluetooth!=null && bluetooth.State==RadioState.On;
            d.Toggles.Add(new IslandDashboardData.Tile{Id="bluetooth",Name="Bluetooth",Glyph="",On=btOn,
                State=bluetooth==null?"Settings":btOn?"On":"Off",Action=bluetooth==null});
            d.Toggles.Add(new IslandDashboardData.Tile{Id="dnd",Name="Focus",Glyph="",Action=true,State="Do not disturb"});
            if((now-vpnAt).TotalSeconds>=5){vpnAt=now;ReadVpn();}
            d.Toggles.Add(new IslandDashboardData.Tile{Id="vpn",Name="VPN",Glyph="",On=vpnUp,State=vpnUp?"Connected":"Off",Available=vpnPresent});
            // Meters
            d.Cpu=cpu;
            d.Ram=MemoryLoad();
            d.Gpu=gpu==null?Double.NaN:gpu.Value;
            try{
                var power=ControlCenter.BatteryReading.Read();
                if(power.Present){d.Battery=power.Percent/100.0;d.Charging=power.State==ControlCenter.ChargeState.Charging;}
            }catch(Exception){}
            if((now-notesAt).TotalSeconds>=5){notesAt=now;ReadNotes();}
            d.Notes.AddRange(notes);d.NotesProblem=notesProblem;
            if((now-drivesAt).TotalSeconds>=15){drivesAt=now;ReadDrives();}
            d.Drives.AddRange(drives);
            Last=d;
            publish(d);
        }

        // ---------------- Media ----------------
        async void AskManager()
        {
            if(managerAsked)return;
            managerAsked=true;
            try{manager=await Ui(Manager.RequestAsync());}catch(Exception){manager=null;}
            if(!disposed){ReadMedia();}
        }
        async void ReadMedia()
        {
            if(manager==null || mediaBusy || disposed)return;
            mediaBusy=true;
            try{
                Session session=manager.GetCurrentSession();
                if(session==null){hasMedia=false;playing=false;art=null;artKey=null;return;}
                var info=session.GetPlaybackInfo();
                playing=info!=null && info.PlaybackStatus==Status.Playing;
                var timeline=session.GetTimelineProperties();
                duration=timeline==null?-1:(timeline.EndTime-timeline.StartTime).TotalSeconds;
                if(timeline!=null){
                    position=(timeline.Position-timeline.StartTime).TotalSeconds;
                    // The timeline is a snapshot; carry it forward from when the player last reported.
                    double since=(DateTimeOffset.Now-timeline.LastUpdatedTime).TotalSeconds;
                    if(playing && since>0 && since<24*3600)position+=since;
                    positionAt=DateTime.Now;
                    if(duration<=0)position=-1;
                }
                source=Friendly(session.SourceAppUserModelId);
                var props=await Ui(session.TryGetMediaPropertiesAsync());
                if(props==null)return;
                hasMedia=!String.IsNullOrWhiteSpace(props.Title) || !String.IsNullOrWhiteSpace(props.Artist);
                title=props.Title;artist=props.Artist;
                string key=(source??"")+"\n"+title+"\n"+artist+"\n"+props.AlbumTitle;
                if(key!=artKey && !artBusy){
                    artKey=key;art=null;
                    if(props.Thumbnail!=null)LoadArt(props.Thumbnail,key);
                }
            }catch(Exception){}
            finally{mediaBusy=false;if(running)Publish();}
        }
        async void LoadArt(Windows.Storage.Streams.IRandomAccessStreamReference reference,string key)
        {
            artBusy=true;
            try{
                using(var stream=await Ui(reference.OpenReadAsync())){
                    ulong size=stream.Size;
                    if(size==0 || size>8u*1024*1024)return;
                    using(var reader=new Windows.Storage.Streams.DataReader(stream)){
                        uint read=await Ui((IAsyncOperation<uint>)reader.LoadAsync((uint)size));
                        var bytes=new byte[read];reader.ReadBytes(bytes);
                        var image=new BitmapImage();
                        image.BeginInit();image.CacheOption=BitmapCacheOption.OnLoad;image.DecodePixelWidth=144;
                        image.StreamSource=new MemoryStream(bytes);image.EndInit();image.Freeze();
                        if(key==artKey)art=image;
                    }
                }
            }catch(Exception){}
            finally{artBusy=false;if(running)Publish();}
        }
        static string Friendly(string aumid)
        {
            if(String.IsNullOrWhiteSpace(aumid))return null;
            try{var name=NotificationHistory.AppName(aumid);if(!String.IsNullOrWhiteSpace(name) && name!=aumid)return name;}catch(Exception){}
            var bare=aumid;
            int bang=bare.LastIndexOf('!');if(bang>=0)bare=bare.Substring(bang+1);
            bare=Path.GetFileNameWithoutExtension(bare);
            if(bare.Length>0)bare=Char.ToUpperInvariant(bare[0])+bare.Substring(1);
            return bare;
        }

        // Runs a dashboard command; false when it is not one the feed handles.
        internal bool Run(string command)
        {
            if(command.StartsWith("media:",StringComparison.Ordinal)){Media(command.Substring(6));return true;}
            if(command=="toggle:wifi" && wifi!=null){Flip(wifi);return true;}
            if(command=="toggle:bluetooth" && bluetooth!=null){Flip(bluetooth);return true;}
            return false;
        }
        async void Media(string action)
        {
            try{
                var session=manager==null?null:manager.GetCurrentSession();
                if(session==null)return;
                if(action=="previous")await Ui(session.TrySkipPreviousAsync());
                else if(action=="next")await Ui(session.TrySkipNextAsync());
                else {
                    await Ui(session.TryTogglePlayPauseAsync());
                    playing=!playing;Publish(); // show the new state at once; the next read confirms it
                }
            }catch(Exception){}
            var later=new DispatcherTimer(DispatcherPriority.Background,dispatcher){Interval=TimeSpan.FromMilliseconds(250)};
            later.Tick+=delegate{later.Stop();ReadMedia();};
            later.Start();
        }

        // ---------------- Radios ----------------
        async void AskRadios()
        {
            if(radiosAsked)return;
            radiosAsked=true;
            try{
                var access=await Ui(Radio.RequestAccessAsync());
                if(access!=RadioAccessStatus.Allowed)return;
                foreach(var radio in await Ui(Radio.GetRadiosAsync())){
                    if(radio.Kind==RadioKind.WiFi && wifi==null)wifi=radio;
                    if(radio.Kind==RadioKind.Bluetooth && bluetooth==null)bluetooth=radio;
                }
                foreach(var radio in new[]{wifi,bluetooth})
                    if(radio!=null)radio.StateChanged+=delegate{
                        if(!disposed && !dispatcher.HasShutdownStarted)dispatcher.BeginInvoke((Action)delegate{if(running)Publish();});
                    };
            }catch(Exception){}
            if(running)Publish();
        }
        async void Flip(Radio radio)
        {
            try{await Ui(radio.SetStateAsync(radio.State==RadioState.On?RadioState.Off:RadioState.On));}
            catch(Exception){}
            if(running)Publish();
        }
        static string NetworkName()
        {
            try{
                var profile=NetworkInformation.GetInternetConnectionProfile();
                if(profile!=null && profile.IsWlanConnectionProfile)return profile.ProfileName;
            }catch(Exception){}
            return null;
        }
        // A VPN-like adapter, as the runtime's VPN readout falls back to when no client tray icon is known.
        void ReadVpn()
        {
            bool present=false,up=false;
            try{
                foreach(var nic in NetworkInterface.GetAllNetworkInterfaces()){
                    string text=(nic.Name+" "+nic.Description).ToLowerInvariant();
                    bool vpn=nic.NetworkInterfaceType==NetworkInterfaceType.Ppp || text.Contains("vpn") || text.Contains("wireguard") ||
                        text.Contains("wintun") || text.Contains("openvpn") || text.Contains("tap-windows") || text.Contains("tailscale") || text.Contains("mullvad");
                    if(!vpn)continue;
                    present=true;
                    if(nic.OperationalStatus==OperationalStatus.Up)up=true;
                }
            }catch(Exception){}
            vpnPresent=present;vpnUp=up;
        }

        // ---------------- Meters ----------------
        [StructLayout(LayoutKind.Sequential)]struct MemoryStatus{internal uint Length,Load;internal ulong Total,Free,PageTotal,PageFree,VirtualTotal,VirtualFree,Extended;}
        [DllImport("kernel32.dll")]static extern bool GlobalMemoryStatusEx(ref MemoryStatus status);
        [DllImport("kernel32.dll")]static extern bool GetSystemTimes(out long idle,out long kernel,out long user);
        static double MemoryLoad()
        {
            var m=new MemoryStatus{Length=(uint)Marshal.SizeOf(typeof(MemoryStatus))};
            if(!GlobalMemoryStatusEx(ref m) || m.Total==0)return Double.NaN;
            return 1-(double)m.Free/m.Total;
        }
        void SampleCpu()
        {
            long idle,kernel,user;
            if(!GetSystemTimes(out idle,out kernel,out user))return;
            if(kernel0!=0){
                long busy=(kernel-kernel0)+(user-user0),spare=idle-idle0;
                if(busy>0)cpu=Math.Max(0,Math.Min(1,1-(double)spare/busy));
            }
            idle0=idle;kernel0=kernel;user0=user;
        }

        // The runtime's GPU source: "\GPU Engine(*)\Utilization Percentage", summed per engine type
        // per adapter, busiest engine wins (as Task Manager reports it).
        internal sealed class GpuCounter : IDisposable
        {
            [DllImport("pdh.dll",CharSet=CharSet.Unicode)]static extern int PdhOpenQueryW(string source,IntPtr user,out IntPtr query);
            [DllImport("pdh.dll",CharSet=CharSet.Unicode)]static extern int PdhAddEnglishCounterW(IntPtr query,string path,IntPtr user,out IntPtr counter);
            [DllImport("pdh.dll")]static extern int PdhCollectQueryData(IntPtr query);
            [DllImport("pdh.dll",CharSet=CharSet.Unicode)]static extern int PdhGetFormattedCounterArrayW(IntPtr counter,uint format,ref uint bytes,out uint count,IntPtr buffer);
            [DllImport("pdh.dll")]static extern int PdhCloseQuery(IntPtr query);
            IntPtr query,counter;
            int samples;
            internal double Value=Double.NaN;
            internal static GpuCounter Open()
            {
                var g=new GpuCounter();
                try{
                    if(PdhOpenQueryW(null,IntPtr.Zero,out g.query)!=0)return null;
                    if(PdhAddEnglishCounterW(g.query,"\\GPU Engine(*)\\Utilization Percentage",IntPtr.Zero,out g.counter)!=0){g.Dispose();return null;}
                    return g;
                }catch(Exception){return null;}
            }
            internal void Sample()
            {
                if(query==IntPtr.Zero)return;
                if(PdhCollectQueryData(query)!=0)return;
                if(++samples<2)return;
                uint bytes=0,count;
                PdhGetFormattedCounterArrayW(counter,0x200|0x8000,ref bytes,out count,IntPtr.Zero);
                if(bytes==0)return;
                var buffer=Marshal.AllocHGlobal((int)bytes);
                try{
                    if(PdhGetFormattedCounterArrayW(counter,0x200|0x8000,ref bytes,out count,buffer)!=0)return;
                    var engines=new Dictionary<string,double>();
                    int stride=IntPtr.Size+16;
                    for(int i=0;i<count;i++){
                        var at=IntPtr.Add(buffer,i*stride);
                        string name=Marshal.PtrToStringUni(Marshal.ReadIntPtr(at))??"";
                        int status=Marshal.ReadInt32(at,IntPtr.Size);
                        if(status!=0 && status!=1)continue;
                        double v=BitConverter.Int64BitsToDouble(Marshal.ReadInt64(at,IntPtr.Size+8));
                        // "pid_1234_luid_0x..._phys_0_eng_0_engtype_3D" -> "luid_0x..._phys_0_engtype_3D"
                        int luid=name.IndexOf("luid_",StringComparison.Ordinal),type=name.IndexOf("engtype_",StringComparison.Ordinal);
                        int eng=name.IndexOf("_eng_",StringComparison.Ordinal);
                        string key=(luid>=0 && eng>luid?name.Substring(luid,eng-luid):"")+(type>=0?name.Substring(type):"");
                        double sum;engines.TryGetValue(key,out sum);engines[key]=sum+v;
                    }
                    Value=engines.Count==0?0:Math.Max(0,Math.Min(1,engines.Values.Max()/100));
                }finally{Marshal.FreeHGlobal(buffer);}
            }
            public void Dispose(){if(query!=IntPtr.Zero){PdhCloseQuery(query);query=IntPtr.Zero;}}
        }

        // ---------------- Notifications, storage ----------------
        void ReadNotes()
        {
            notes.Clear();notesProblem=null;
            if(!notificationsAllowed){notesProblem="Turn on Windows notifications for the island to list them here.";return;}
            if(!NotificationHistory.Available){notesProblem="Notification history is not available.";return;}
            try{
                var hidden=NotificationHistory.Hidden();
                foreach(var toast in NotificationHistory.Read(0,12)){
                    if(hidden.Contains(toast.Order))continue;
                    notes.Add(new IslandDashboardData.Note{App=toast.Row.App,Title=toast.Row.Title,Body=toast.Row.Body,When=toast.Arrived});
                    if(notes.Count==3)break;
                }
            }catch(Exception){notesProblem="Notification history could not be read.";}
        }
        void ReadDrives()
        {
            drives.Clear();
            try{
                foreach(var drive in DriveInfo.GetDrives()){
                    if(drive.DriveType!=DriveType.Fixed || !drive.IsReady)continue;
                    string letter=drive.Name.TrimEnd('\\');
                    string label=String.IsNullOrWhiteSpace(drive.VolumeLabel)?"Local disk":drive.VolumeLabel;
                    drives.Add(new IslandDashboardData.Drive{Name=label+" ("+letter+")",Total=drive.TotalSize,Used=drive.TotalSize-drive.TotalFreeSpace});
                    if(drives.Count==3)break;
                }
            }catch(Exception){}
        }
    }
}
