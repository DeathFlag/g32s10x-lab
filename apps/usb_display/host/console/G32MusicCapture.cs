// Windows 10 build 20348+ process loopback. Captures only the selected process
// tree. Framing on stdout: uint32 byte count, then stereo PCM S16 / 48000 Hz.
// No audio rendering, files, volume setters, device changes or network access.
// API reference: Microsoft Windows-classic-samples / ApplicationLoopback.
using System;
using System.IO;
using System.Runtime.InteropServices;
using System.Threading;

[ComImport, Guid("1CB9AD4C-DBFA-4C32-B178-C2F568A703B2"), InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
public interface IAudioClient {
    [PreserveSig] int Initialize(int mode,uint flags,long duration,long period,ref WaveFormat format,IntPtr session);
    [PreserveSig] int GetBufferSize(out uint frames);
    [PreserveSig] int GetStreamLatency(out long latency);
    [PreserveSig] int GetCurrentPadding(out uint frames);
    [PreserveSig] int IsFormatSupported(int mode,IntPtr format,out IntPtr closest);
    [PreserveSig] int GetMixFormat(out IntPtr format);
    [PreserveSig] int GetDevicePeriod(out long normal,out long minimum);
    [PreserveSig] int Start();
    [PreserveSig] int Stop();
    [PreserveSig] int Reset();
    [PreserveSig] int SetEventHandle(IntPtr handle);
    [PreserveSig] int GetService(ref Guid iid,[MarshalAs(UnmanagedType.IUnknown)] out object service);
}
[ComImport, Guid("C8ADBD64-E71E-48A0-A4DE-185C395CD317"), InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
public interface IAudioCaptureClient {
    [PreserveSig] int GetBuffer(out IntPtr data,out uint frames,out uint flags,out ulong device,out ulong qpc);
    [PreserveSig] int ReleaseBuffer(uint frames);
    [PreserveSig] int GetNextPacketSize(out uint frames);
}
[ComImport, Guid("72A22D78-CDE4-431D-B8CC-843A71199B6D"), InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
public interface IActivateAudioInterfaceAsyncOperation {
    [PreserveSig] int GetActivateResult(out int result,[MarshalAs(UnmanagedType.IUnknown)] out object audio);
}
[ComVisible(true), Guid("41D949AB-9862-444A-80F6-C261334DA5EB"), InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
public interface IActivateAudioInterfaceCompletionHandler {
    [PreserveSig] int ActivateCompleted(IActivateAudioInterfaceAsyncOperation operation);
}
[ComVisible(true), Guid("94EA2B94-E9CC-49E0-C0FF-EE64CA8F5B90"), InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
public interface IAgileObject {}
[StructLayout(LayoutKind.Sequential,Pack=2)]
public struct WaveFormat { public ushort tag,channels; public uint rate,bytes; public ushort align,bits,extra; }
[StructLayout(LayoutKind.Sequential)]
public struct Activation { public uint type,pid,mode; }
[StructLayout(LayoutKind.Explicit,Size=24)]
public struct Variant { [FieldOffset(0)] public ushort vt; [FieldOffset(8)] public uint size; [FieldOffset(16)] public IntPtr data; }

[ComVisible(true), ClassInterface(ClassInterfaceType.None)]
public class Capture : IActivateAudioInterfaceCompletionHandler, IAgileObject {
    [DllImport("Mmdevapi.dll",ExactSpelling=true,CharSet=CharSet.Unicode)]
    static extern int ActivateAudioInterfaceAsync(string path,ref Guid iid,ref Variant parameters,
        IActivateAudioInterfaceCompletionHandler handler,out IActivateAudioInterfaceAsyncOperation operation);
    readonly ManualResetEvent ready=new ManualResetEvent(false);
    readonly AutoResetEvent samples=new AutoResetEvent(false);
    IAudioClient client;
    IAudioCaptureClient capture;
    int result=unchecked((int)0x80004005);
    volatile bool stopped;
    string stage="activate", failure="";
    static void Check(int hr) { if(hr<0)Marshal.ThrowExceptionForHR(hr); }
    public int ActivateCompleted(IActivateAudioInterfaceAsyncOperation operation) {
        try {
            stage="activation result";int hr;object value;Check(operation.GetActivateResult(out hr,out value));Check(hr);
            client=(IAudioClient)value;
            WaveFormat format=new WaveFormat{tag=1,channels=2,rate=48000,bytes=192000,align=4,bits=16,extra=0};
            stage="initialize";Check(client.Initialize(0,0x80060000U,0,0,ref format,IntPtr.Zero));
            Guid iid=new Guid("C8ADBD64-E71E-48A0-A4DE-185C395CD317");object service;
            stage="capture service";Check(client.GetService(ref iid,out service));capture=(IAudioCaptureClient)service;
            stage="event handle";Check(client.SetEventHandle(samples.SafeWaitHandle.DangerousGetHandle()));
            result=0;
        } catch(Exception e) { result=Marshal.GetHRForException(e);failure=stage+": "+e.Message; }
        finally { ready.Set(); }
        return 0;
    }
    void Run(uint pid) {
        IActivateAudioInterfaceAsyncOperation op=null;IntPtr memory=Marshal.AllocHGlobal(12);
        try {
            Activation activation=new Activation{type=1,pid=pid,mode=0};Marshal.StructureToPtr(activation,memory,false);
            Variant variant=new Variant{vt=65,size=12,data=memory};Guid iid=new Guid("1CB9AD4C-DBFA-4C32-B178-C2F568A703B2");
            Check(ActivateAudioInterfaceAsync("VAD\\Process_Loopback",ref iid,ref variant,this,out op));
            if(!ready.WaitOne(4000))throw new TimeoutException("Process loopback activation timeout");
            if(result<0)throw new COMException(failure,result);
            Thread input=new Thread(delegate(){try{while(Console.OpenStandardInput().ReadByte()!=-1){}}catch{}finally{stopped=true;}});
            input.IsBackground=true;input.Start();
            Stream output=Console.OpenStandardOutput();byte[] buffer=new byte[262144];
            Check(client.Start());
            while(!stopped) {
                samples.WaitOne(100);uint next;Check(capture.GetNextPacketSize(out next));
                while(next>0&&!stopped) {
                    IntPtr data;uint frames,flags;ulong device,qpc;
                    Check(capture.GetBuffer(out data,out frames,out flags,out device,out qpc));
                    try {
                        int size=checked((int)frames*4);if(size>buffer.Length)throw new InvalidDataException("Audio packet too large");
                        if((flags&2)!=0)Array.Clear(buffer,0,size);else if(size>0)Marshal.Copy(data,buffer,0,size);
                        byte[] header=BitConverter.GetBytes(size);output.Write(header,0,4);output.Write(buffer,0,size);
                    } finally { Check(capture.ReleaseBuffer(frames)); }
                    Check(capture.GetNextPacketSize(out next));
                }
            }
        } finally {
            if(client!=null){client.Stop();}
            if(capture!=null)Marshal.ReleaseComObject(capture);
            if(client!=null)Marshal.ReleaseComObject(client);
            if(op!=null)Marshal.ReleaseComObject(op);
            Marshal.FreeHGlobal(memory);GC.KeepAlive(this);
        }
    }
    [MTAThread] static int Main(string[] args) {
        Console.OutputEncoding=System.Text.Encoding.UTF8;
        uint pid;
        if(args.Length!=1||!uint.TryParse(args[0],out pid)||pid==0)return 2;
        try { new Capture().Run(pid);return 0; }
        catch(Exception e){Console.Error.WriteLine("Music capture: "+e.GetType().Name+" 0x"+Marshal.GetHRForException(e).ToString("X8")+" "+e.Message);return 1;}
    }
}
