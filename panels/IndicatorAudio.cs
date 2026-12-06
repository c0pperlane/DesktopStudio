using System;
using System.Runtime.InteropServices;

namespace DesktopStudio.Panels
{
    [ComImport,Guid("BCDE0395-E52F-467C-8E3D-C4579291692E")]
    class EndpointEnumerator {}
    [ComImport,Guid("A95664D2-9614-4F35-A746-DE8DB63617E6"),InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
    interface IEndpointEnumerator
    {
        void EnumAudioEndpoints(int flow,uint state,out IntPtr collection);
        void GetDefaultAudioEndpoint(int flow,int role,out IOutputDevice device);
        void GetDevice([MarshalAs(UnmanagedType.LPWStr)]string id,out IOutputDevice device);
        void RegisterEndpointNotificationCallback(IOutputNotices sink);
        void UnregisterEndpointNotificationCallback(IOutputNotices sink);
    }
    [ComImport,Guid("D666063F-1587-4E43-81F1-B948E807363F"),InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
    interface IOutputDevice
    {
        void Activate(ref Guid id,int context,IntPtr parameters,[MarshalAs(UnmanagedType.IUnknown)] out object endpoint);
    }
    [ComImport,Guid("5CDF2C82-841E-4546-9722-0CF74078229A"),InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
    interface IOutputVolume
    {
        void RegisterControlChangeNotify(IVolumeNotice callback);
        void UnregisterControlChangeNotify(IVolumeNotice callback);
        void GetChannelCount(out uint count);
        void SetMasterVolumeLevel(float level,ref Guid source);
        void SetMasterVolumeLevelScalar(float level,ref Guid source);
        void GetMasterVolumeLevel(out float level);
        void GetMasterVolumeLevelScalar(out float level);
        void SetChannelVolumeLevel(uint channel,float level,ref Guid source);
        void SetChannelVolumeLevelScalar(uint channel,float level,ref Guid source);
        void GetChannelVolumeLevel(uint channel,out float level);
        void GetChannelVolumeLevelScalar(uint channel,out float level);
        void SetMute([MarshalAs(UnmanagedType.Bool)]bool mute,ref Guid source);
        void GetMute([MarshalAs(UnmanagedType.Bool)]out bool mute);
    }
    [StructLayout(LayoutKind.Sequential)] public struct OutputPropertyKey{public Guid Category;public int Id;}
    [ComVisible(true),Guid("7991EEC9-7E89-4D85-8390-6C703CEC60C0"),InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
    public interface IOutputNotices
    {
        void OnDeviceStateChanged([MarshalAs(UnmanagedType.LPWStr)]string id,uint state);
        void OnDeviceAdded([MarshalAs(UnmanagedType.LPWStr)]string id);
        void OnDeviceRemoved([MarshalAs(UnmanagedType.LPWStr)]string id);
        void OnDefaultDeviceChanged(int flow,int role,[MarshalAs(UnmanagedType.LPWStr)]string id);
        void OnPropertyValueChanged([MarshalAs(UnmanagedType.LPWStr)]string id,OutputPropertyKey key);
    }
    [ComVisible(true),Guid("657804FA-D6AD-4496-8A60-352752AF4F89"),InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
    public interface IVolumeNotice{void OnNotify(IntPtr data);}

    [ComVisible(true),ClassInterface(ClassInterfaceType.None)]
    public sealed class IndicatorNotices : IVolumeNotice,IOutputNotices
    {
        readonly Action<bool> changed;
        readonly int flow,role;
        public IndicatorNotices(Action<bool> change,int flow=0,int role=1){changed=change;this.flow=flow;this.role=role;}
        public void OnNotify(IntPtr data){changed(false);}
        public void OnDeviceStateChanged(string id,uint state){}
        public void OnDeviceAdded(string id){}
        public void OnDeviceRemoved(string id){}
        public void OnDefaultDeviceChanged(int flow,int role,string id){if(flow==this.flow && role==this.role)changed(true);}
        public void OnPropertyValueChanged(string id,OutputPropertyKey key){}
    }
    sealed class IndicatorAudio : IDisposable
    {
        IEndpointEnumerator enumerator;
        IOutputVolume volume;
        readonly IndicatorNotices notices;
        Guid context=Guid.NewGuid();
        bool subscribed;
        readonly int flow,role;
        // flow 0 with role 1 is the default playback device; flow 1 with role 2 the communications microphone.
        internal IndicatorAudio(Action<bool> changed,int flow=0,int role=1){this.flow=flow;this.role=role;notices=new IndicatorNotices(changed,flow,role);}
        internal void Connect()
        {
            Detach();
            if(enumerator==null)enumerator=(IEndpointEnumerator)new EndpointEnumerator();
            if(!subscribed){enumerator.RegisterEndpointNotificationCallback(notices);subscribed=true;}
            IOutputDevice device=null;
            try{
                enumerator.GetDefaultAudioEndpoint(flow,role,out device);
                Guid id=typeof(IOutputVolume).GUID;object obj;
                device.Activate(ref id,23,IntPtr.Zero,out obj);volume=(IOutputVolume)obj;
                volume.RegisterControlChangeNotify(notices);
            }catch{Detach();throw;}
            finally{if(device!=null)Marshal.ReleaseComObject(device);}
        }
        internal int Read(out bool mute)
        {
            if(volume==null)throw new InvalidOperationException("No default playback device is available.");
            float v;volume.GetMasterVolumeLevelScalar(out v);volume.GetMute(out mute);
            return IndicatorPanel.Percent(v*100);
        }
        internal void Set(int value)
        {
            if(volume==null)throw new InvalidOperationException("No default playback device is available.");
            volume.SetMasterVolumeLevelScalar(IndicatorPanel.Percent(value)/100f,ref context);
        }
        internal void SetMute(bool mute)
        {
            if(volume!=null)volume.SetMute(mute,ref context);
        }
        void Detach()
        {
            if(volume==null)return;
            try{volume.UnregisterControlChangeNotify(notices);}catch(COMException){}
            finally{Marshal.ReleaseComObject(volume);volume=null;}
        }
        public void Dispose()
        {
            Detach();
            if(enumerator!=null){
                if(subscribed)try{enumerator.UnregisterEndpointNotificationCallback(notices);}catch(COMException){}
                Marshal.ReleaseComObject(enumerator);enumerator=null;subscribed=false;
            }
        }
    }
}
