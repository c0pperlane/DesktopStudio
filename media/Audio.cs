using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.IO.MemoryMappedFiles;
using System.Runtime.InteropServices;
using System.Threading;
using Microsoft.Win32.SafeHandles;

namespace DesktopStudio.Media
{
    [ComImport, Guid("BCDE0395-E52F-467C-8E3D-C4579291692E")]
    class MMDeviceEnumerator {}
    [Guid("A95664D2-9614-4F35-A746-DE8DB63617E6"), InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
    interface IDevices
    {
        void EnumAudioEndpoints(int flow,int mask,out IDeviceCollection devices);
        void GetDefaultAudioEndpoint(int flow,int role,out IDevice device);
        void GetDevice([MarshalAs(UnmanagedType.LPWStr)] string id,out IDevice device);
        void RegisterEndpointNotificationCallback(INotices notices);
        void UnregisterEndpointNotificationCallback(INotices notices);
    }
    [Guid("0BD7A1BE-7A1A-44DB-8397-CC5392387B5E"), InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
    interface IDeviceCollection {void GetCount(out uint count); void Item(uint index,out IDevice device);}
    [Guid("D666063F-1587-4E43-81F1-B948E807363F"), InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
    interface IDevice
    {
        void Activate(ref Guid id,int context,IntPtr data,[MarshalAs(UnmanagedType.IUnknown)] out object obj);
        void OpenPropertyStore(int mode,out IProperties props);
        void GetId([MarshalAs(UnmanagedType.LPWStr)] out string id);
        void GetState(out int state);
    }
    [StructLayout(LayoutKind.Sequential)] public struct PropertyKey {public Guid fmt; public uint id;}
    [StructLayout(LayoutKind.Explicit, Size=24)] struct Variant
    {
        [FieldOffset(0)]public ushort vt;
        [FieldOffset(8)]public IntPtr ptr;
    }
    [Guid("886D8EEB-8CF2-4446-8D02-CDBA1DBDCF99"), InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
    interface IProperties
    {
        void GetCount(out uint count);void GetAt(uint idx,out PropertyKey key);
        void GetValue(ref PropertyKey key,out Variant value);
        void SetValue(ref PropertyKey key, ref Variant value);void Commit();
    }
    [ComVisible(true), Guid("7991EEC9-7E89-4D85-8390-6C703CEC60C0"), InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
    public interface INotices
    {
        void OnDeviceStateChanged([MarshalAs(UnmanagedType.LPWStr)]string id, uint state);
        void OnDeviceAdded([MarshalAs(UnmanagedType.LPWStr)]string id);
        void OnDeviceRemoved([MarshalAs(UnmanagedType.LPWStr)]string id);
        void OnDefaultDeviceChanged(int flow,int role,[MarshalAs(UnmanagedType.LPWStr)]string id);
        void OnPropertyValueChanged([MarshalAs(UnmanagedType.LPWStr)]string id,PropertyKey key);
    }
    [Guid("1CB9AD4C-DBFA-4c32-B178-C2F568A703B2"), InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
    interface IAudioClient
    {
        void Initialize(int shareMode, uint flags,long duration,long periodicity,IntPtr fmt,IntPtr session);
        void GetBufferSize(out uint frames);
        void GetStreamLatency(out long latency);
        void GetCurrentPadding(out uint frames);
        void IsFormatSupported(int shareMode,IntPtr format, out IntPtr closest);
        void GetMixFormat(out IntPtr fmt);
        void GetDevicePeriod(out long def, out long min);
        void Start(); void Stop(); void Reset(); void SetEventHandle(IntPtr ev);
        void GetService(ref Guid id,[MarshalAs(UnmanagedType.IUnknown)]out object service);
    }
    [Guid("C8ADBD64-E71E-48A0-A4DE-185C395CD317"), InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
    interface ICapture
    {
        void GetBuffer(out IntPtr data,out uint frames,out uint flags,out ulong position,out ulong qpc);
        void ReleaseBuffer(uint frames);
        void GetNextPacketSize(out uint frames);
    }

    sealed class Spectrum
    {
        internal const int Size=1024, Bands=32, Wave=128;
        readonly float[] samples=new float[Size];
        readonly double[] real=new double[Size],imag=new double[Size], window=new double[Size];
        int position;
        public Spectrum() {for(int i=0;i<Size;i++)window[i]=.5-.5*Math.Cos(2*Math.PI*i/(Size-1));}
        public void Clear(){Array.Clear(samples,0,samples.Length);position=0;}
        public void Push(float value){samples[position]=value;position=(position+1)&(Size-1);}
        public void Frame(int rate,byte[] values,byte[] wave)
        {
            for(int i=0;i<Size;i++){real[i]=samples[(position+i)&(Size-1)]*window[i];imag[i]=0;}
            for(int i=1,j=0;i<Size;i++)
            {
                int bit=Size>>1;
                while((j&bit)!=0){j^=bit;bit>>=1;}j^=bit;
                if(i<j){double a=real[i];real[i]=real[j];real[j]=a;}
            }
            for(int step=2;step<=Size;step<<=1)
            {
                int half=step>>1;
                double theta=-2*Math.PI/step, baseR=Math.Cos(theta),baseI=Math.Sin(theta);
                for(int i=0;i<Size;i+=step)
                {
                    double wr=1,wi=0;
                    for(int j=0;j<half;j++)
                    {
                        int a=i+j,b=a+half;
                        double xr=real[b]*wr-imag[b]*wi, xi=real[b]*wi+imag[b]*wr;
                        real[b]=real[a]-xr; imag[b]=imag[a]-xi;real[a]+=xr;imag[a]+=xi;
                        double next=wr*baseR-wi*baseI;wi=wr*baseI+wi*baseR;wr=next;
                    }
                }
            }
            for(int b=0;b<Bands;b++)
            {
                int lo=Math.Max(1,(int)(30*Math.Pow(16000.0/30,b/(double)Bands)*Size/rate));
                int hi=Math.Min(Size/2,Math.Max(lo+1,(int)(30*Math.Pow(16000.0/30,(b+1)/(double)Bands)*Size/rate)));
                double peak=0;
                for(int i=lo;i<hi;i++)peak=Math.Max(peak,Math.Sqrt(real[i]*real[i]+imag[i]*imag[i])*4/Size);
                double db=20*Math.Log10(Math.Max(.0001,peak));
                values[b]=(byte)Math.Round(255*Math.Max(0,Math.Min(1,(db+60)/60)));
            }
            for(int i=0;i<Wave;i++)
                wave[i]=(byte)Math.Round(127.5+127.5*Math.Max(-1,Math.Min(1,samples[(position+i*Size/Wave)&(Size-1)])));
        }
    }

    [ComVisible(true),ClassInterface(ClassInterfaceType.None)]
    sealed class EndpointNotices:INotices
    {
        readonly Action reset;
        readonly string selected;
        public EndpointNotices(Action reset,string selected){this.reset=reset;this.selected=selected;}
        public void OnDeviceStateChanged(string id,uint state) { if(selected==id) reset(); }
        public void OnDeviceAdded(string id) {if(selected==id)reset();}
        public void OnDeviceRemoved(string id){if(selected==id)reset();}
        public void OnDefaultDeviceChanged(int flow,int role,string id){if(selected.Length==0 && flow==0 && role==1)reset();}
        public void OnPropertyValueChanged(string id,PropertyKey key){}
    }

    sealed class AudioCapture : IDisposable
    {
        readonly string device; readonly int fps; readonly double gain,smoothing;
        readonly Action<string> status;
        readonly ManualResetEvent stop = new ManualResetEvent(false);
        readonly AutoResetEvent reset = new AutoResetEvent(false);
        readonly Thread thread;
        byte[] bytes=new byte[65536];
        static readonly Guid CaptureId=typeof(ICapture).GUID;
        static readonly Guid AudioId=typeof(IAudioClient).GUID;
        static void Release(object o) {if(o!=null && Marshal.IsComObject(o))Marshal.ReleaseComObject(o);}
        [DllImport("ole32.dll")] static extern int PropVariantClear(ref Variant value);

        public static List<Dictionary<string,string>> Devices()
        {
            var list=new List<Dictionary<string,string>>();
            var enumerator=(IDevices)new MMDeviceEnumerator();IDeviceCollection coll=null;
            try
            {
                enumerator.EnumAudioEndpoints(0,1,out coll);
                uint n;coll.GetCount(out n);
                for(uint i=0;i<n;i++)
                {
                    IDevice d=null; IProperties p=null;
                    try
                    {
                        coll.Item(i,out d);string id;d.GetId(out id);string name=id;
                        d.OpenPropertyStore(0,out p);
                        var key=new PropertyKey {fmt=new Guid("a45c254e-df1c-4efd-8020-67d146a850e0"),id=14}; Variant value;
                        p.GetValue(ref key,out value);
                        try{if(value.vt==31 && value.ptr!=IntPtr.Zero)name=Marshal.PtrToStringUni(value.ptr);}finally{PropVariantClear(ref value);}
                        list.Add(new Dictionary<string,string>{{"id",id},{"name",name}});
                    }
                    finally {Release(p); Release(d);}
                }
            }
            finally{Release(coll);Release(enumerator);}
            return list;
        }

        public AudioCapture(string device,int fps,double gain,double smoothing,Action<string> status)
        {
            this.device=device;this.fps=fps;this.gain=gain;this.smoothing=smoothing;this.status=status;
            thread=new Thread(Run){IsBackground=true,Name="Desktop Studio audio"};
            thread.SetApartmentState(ApartmentState.MTA);thread.Start();
        }
        void SignalReset(){try{reset.Set();}catch(ObjectDisposedException){}}
        void Run()
        {
            IDevices enumerator=null;EndpointNotices notices=null;bool registered=false;
            try
            {
                using(var map=MemoryMappedFile.CreateOrOpen("Local\\DesktopStudio.Audio."+Process.GetCurrentProcess().Id,256))
                using(var view=map.CreateViewAccessor())
                {
                    enumerator=(IDevices)new MMDeviceEnumerator();notices=new EndpointNotices(SignalReset,device);
                    enumerator.RegisterEndpointNotificationCallback(notices);registered=true;
                    int seq=0;
                    while(!stop.WaitOne(0))
                    {
                        try{Capture(enumerator,view,ref seq);}
                        catch(Exception e)
                        {
                            status("Audio unavailable: "+e.Message);
                            Blank(view, ref seq);
                            if(WaitHandle.WaitAny(new WaitHandle[]{stop,reset})==0)break;
                        }
                    }
                }
            }
            catch(Exception e){status("Audio unavailable: "+e.Message);}
            finally {if(registered)try{enumerator.UnregisterEndpointNotificationCallback(notices);}catch(COMException){} Release(enumerator);}
        }
        static void Publish(MemoryMappedViewAccessor view,byte[] bands,byte[] wave,ref int seq)
        {
            view.Write(0,++seq);
            view.WriteArray<byte>(4,bands,0,bands.Length);
            view.WriteArray<byte>(36,wave,0,wave.Length);
            Thread.MemoryBarrier();view.Write(0,++seq);
        }
        static void Blank(MemoryMappedViewAccessor view,ref int seq)
        {
            byte[] wave=new byte[Spectrum.Wave];
            for(int i=0;i<wave.Length;i++)wave[i]=128;
            Publish(view,new byte[Spectrum.Bands],wave,ref seq);
        }
        void Capture(IDevices enumerator,MemoryMappedViewAccessor view, ref int seq)
        {
            IDevice endpoint=null;IAudioClient client=null; ICapture capture=null; IntPtr fmt=IntPtr.Zero;bool started=false;
            using(var signal=new AutoResetEvent(false))
            try
            {
                if(String.IsNullOrEmpty(device)) enumerator.GetDefaultAudioEndpoint(0,1,out endpoint);
                else enumerator.GetDevice(device,out endpoint);
                Guid id=AudioId;object obj;endpoint.Activate(ref id,23,IntPtr.Zero,out obj);client=(IAudioClient)obj;
                client.GetMixFormat(out fmt);
                int tag=(ushort)Marshal.ReadInt16(fmt),channels=(ushort)Marshal.ReadInt16(fmt,2),rate=Marshal.ReadInt32(fmt,4);
                int align=(ushort)Marshal.ReadInt16(fmt,12),bits=(ushort)Marshal.ReadInt16(fmt,14);
                if(tag==0xfffe)tag=Marshal.ReadInt32(fmt,24);
                if(!(tag==3 && bits==32) && !(tag==1 && (bits==16 || bits==24 || bits==32)))
                    throw new NotSupportedException("Unsupported endpoint mix format.");
                client.Initialize(0,0x20000|0x40000,0,0,fmt,IntPtr.Zero);
                client.SetEventHandle(signal.SafeWaitHandle.DangerousGetHandle());id=CaptureId;
                client.GetService(ref id,out obj); capture=(ICapture)obj; client.Start(); started=true;
                status("Listening");var fft=new Spectrum();var timer=Stopwatch.StartNew();
                byte[] bands=new byte[Spectrum.Bands],wave=new byte[Spectrum.Wave];
                var waits=new WaitHandle[]{stop,reset,signal};bool hasAudio=false;
                var lastSound=Stopwatch.StartNew();var filtered=new byte[Spectrum.Bands];
                Blank(view,ref seq);
                while(true)
                {
                    int which=WaitHandle.WaitAny(waits,hasAudio ? 250 : Timeout.Infinite);
                    if(which==0 || which==1)break;
                    if(which==WaitHandle.WaitTimeout){Blank(view, ref seq);hasAudio=false;fft.Clear();Array.Clear(filtered,0,filtered.Length);continue;}
                    uint count; capture.GetNextPacketSize(out count); bool got=false, audible=false;
                    while(count>0)
                    {
                        IntPtr p;uint frames,flags;ulong pos,qpc;
                        capture.GetBuffer(out p,out frames,out flags,out pos,out qpc);
                        try
                        {
                            bool silent=(flags&2)!=0 || p==IntPtr.Zero;
                            int size=checked((int)(frames*align));
                            if(!silent){if(bytes.Length<size)bytes=new byte[size];Marshal.Copy(p,bytes,0,size);}
                            for(int f=0;f<frames;f++)
                            {
                                double sum=0;
                                if(!silent)for(int ch=0;ch<channels;ch++)
                                {
                                    int offset=f*align+ch*(bits/8);
                                    if(tag==3)sum+=BitConverter.ToSingle(bytes,offset);
                                    else if(bits==16)sum+=BitConverter.ToInt16(bytes,offset)/32768.0;
                                    else if(bits==32)sum+=BitConverter.ToInt32(bytes,offset)/2147483648.0;
                                    else sum+=((bytes[offset]<<8)|(bytes[offset+1]<<16)|(bytes[offset+2]<<24))/2147483648.0;
                                }
                                double sample=sum*gain/channels;
                                if(Double.IsNaN(sample) || Double.IsInfinity(sample))sample=0;
                                if(Math.Abs(sample)>.0001)audible=true;
                                fft.Push((float)sample);
                            }
                            got|=frames>0;
                        }
                        finally {capture.ReleaseBuffer(frames);}
                        capture.GetNextPacketSize(out count);
                    }
                    if(got)
                    {
                        if(audible){lastSound.Restart();hasAudio=true;}
                        if(!hasAudio)continue;
                        if(lastSound.ElapsedMilliseconds>=200)
                        {
                            Blank(view,ref seq);hasAudio=false;fft.Clear();Array.Clear(filtered,0,filtered.Length);continue;
                        }
                        if(timer.Elapsed.TotalMilliseconds>=1000.0/fps)
                        {
                            fft.Frame(rate,bands,wave);
                            double decay=Math.Pow(smoothing,timer.Elapsed.TotalSeconds*30.0);
                            for(int i=0;i<bands.Length;i++)
                                filtered[i]=(byte)Math.Round(Math.Max(bands[i],filtered[i]*decay+bands[i]*(1-decay)));
                            Publish(view,filtered,wave,ref seq);timer.Restart();
                        }
                    }
                }
                Blank(view, ref seq);
            }
            finally
            {
                if(started)try{client.Stop();}catch(COMException){}
                if(fmt!=IntPtr.Zero)Marshal.FreeCoTaskMem(fmt);
                Release(capture);Release(client);Release(endpoint);
            }
        }
        public void Dispose()
        {
            stop.Set();
            if(thread.Join(1500)){stop.Dispose();reset.Dispose();}
        }
    }
}

