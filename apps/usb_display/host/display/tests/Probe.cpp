// Windows guest diagnostics. No screen capture, input injection or audio policy changes.
#include "wire.hpp"
#include "panel.hpp"
#include <mmdeviceapi.h>
#include <endpointvolume.h>
#include <wrl/client.h>
#include <mmsystem.h>
#include <cstdio>
#include <cwchar>
#include <cmath>
#pragma comment(lib,"winmm.lib")
using namespace hub;
using Microsoft::WRL::ComPtr;
static int usb(){
    Wire port;
    int code=port.connect(true,true);
    printf("serial=ad100 MI_01 HE/HD/HB + MI_00 WinUSB connect=%d\n",code);
    if(code)return code;
    UCHAR speed=0;
    ULONG n=sizeof(speed);
    if(!WinUsb_QueryDeviceInformation(port.usb,DEVICE_SPEED,&n,&speed))return 20;
    printf("DEVICE_SPEED=%u MPS=%u rotation=%u music=%u\n",speed,port.packetSize,port.rotation,unsigned(port.music));
    UCHAR raw[4096]{};
    WINUSB_SETUP_PACKET get{0x80,6,0x0200,0,9};
    if(!WinUsb_ControlTransfer(port.usb,get,raw,9,&n,nullptr)||n!=9)return 21;
    get.Length=USHORT(raw[2]+raw[3]*256u);
    if(get.Length>sizeof(raw)||get.Length<9||!WinUsb_ControlTransfer(port.usb,get,raw,get.Length,&n,nullptr)||n!=get.Length)return 21;
    printf("configuration bytes=%lu interfaces=%u\n",n,raw[4]);
    for(ULONG i=0;i+1<n;){
        unsigned len=raw[i],type=raw[i+1];
        if(len<2||i+len>n)return 22;
        if(type==4&&len>=9)printf("MI_%02u alt=%u class=%02x subclass=%02x\n",raw[i+2],raw[i+3],raw[i+5],raw[i+6]);
        if(type==5&&len>=7)printf("  EP=%02x type=%u MPS=%u interval=%u\n",raw[i+2],raw[i+3]&3,raw[i+4]+256*raw[i+5],raw[i+6]);
        i+=len;
    }
    return 0;
}
static int digitizer(){
    GUID guid; HidD_GetHidGuid(&guid);
    auto path=pathFor(guid,L"vid_a108&pid_ad13&mi_04&col04");
    if(path.empty())return 23;
    HANDLE h=CreateFileW(path.c_str(),0,FILE_SHARE_READ|FILE_SHARE_WRITE,nullptr,OPEN_EXISTING,0,nullptr);
    if(h==INVALID_HANDLE_VALUE)return 24;
    BYTE data[]={4,0};
    bool ok=HidD_GetFeature(h,data,sizeof(data));
    CloseHandle(h);
    printf("MI_04 feature=%u,%u\n",data[0],data[1]);
    return ok&&data[0]==4&&data[1]==1?0:25;
}
static int topology(){
    UINT32 paths=0,modes=0;
    auto rc=GetDisplayConfigBufferSizes(QDC_ONLY_ACTIVE_PATHS,&paths,&modes);
    if(rc)return rc;
    std::vector<DISPLAYCONFIG_PATH_INFO> p(paths);
    std::vector<DISPLAYCONFIG_MODE_INFO> m(modes);
    rc=QueryDisplayConfig(QDC_ONLY_ACTIVE_PATHS,&paths,p.data(),&modes,m.data(),nullptr);
    if(rc)return rc;
    unsigned hubPaths=0;
    for(UINT32 i=0;i<paths;i++){
        auto& s=p[i].sourceInfo;auto& t=p[i].targetInfo;
        DISPLAYCONFIG_ADAPTER_NAME a{};
        DISPLAYCONFIG_SOURCE_DEVICE_NAME b{};
        DISPLAYCONFIG_TARGET_DEVICE_NAME c{};
        a.header={DISPLAYCONFIG_DEVICE_INFO_GET_ADAPTER_NAME,sizeof(a),t.adapterId,0};
        b.header={DISPLAYCONFIG_DEVICE_INFO_GET_SOURCE_NAME,sizeof(b),s.adapterId,s.id};
        c.header={DISPLAYCONFIG_DEVICE_INFO_GET_TARGET_NAME,sizeof(c),t.adapterId,t.id};
        if(DisplayConfigGetDeviceInfo(&a.header)||DisplayConfigGetDeviceInfo(&b.header)||DisplayConfigGetDeviceInfo(&c.header))return 26;
        wstring id=a.adapterDevicePath;
        CharUpperBuffW(id.data(),DWORD(id.size()));
        bool hubPath=id.find(L"ROOT#THEHUBDISPLAY#0000#")!=wstring::npos;
        hubPaths+=hubPath;
        if(s.modeInfoIdx>=modes)return 27;
        auto& q=m[s.modeInfoIdx].sourceMode;
        printf("tick=%llu hub=%d gdi=%ls pos=%ld,%ld source=%ux%u rotation=%u scaling=%u hz=%u/%u adapter=%ls target=%ls\n",
            GetTickCount64(),int(hubPath),b.viewGdiDeviceName,q.position.x,q.position.y,q.width,q.height,
            unsigned(t.rotation),unsigned(t.scaling),t.refreshRate.Numerator,t.refreshRate.Denominator,a.adapterDevicePath,c.monitorDevicePath);
    }
    auto path=pathFor(panel::interfaceId,nullptr);
    printf("tick=%llu paths=%u hubPaths=%u privateInterface=%ls\n",GetTickCount64(),paths,hubPaths,path.c_str());
    return hubPaths>1?28:0;
}
static int audio(){
    ComPtr<IMMDeviceEnumerator> e;
    if(FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator),nullptr,CLSCTX_ALL,IID_PPV_ARGS(&e))))return 30;
    for(int i=0;i<3;i++){
        ComPtr<IMMDevice> dev;
        LPWSTR id=nullptr;
        if(SUCCEEDED(e->GetDefaultAudioEndpoint(eRender,ERole(i),&dev))&&SUCCEEDED(dev->GetId(&id))){
            printf("default role=%d id=%ls\n",i,id);CoTaskMemFree(id);
        }else printf("default role=%d unavailable\n",i);
    }
    ComPtr<IMMDeviceCollection> list; UINT n=0;
    if(FAILED(e->EnumAudioEndpoints(eRender,DEVICE_STATE_ACTIVE,&list))||FAILED(list->GetCount(&n)))return 31;
    for(UINT i=0;i<n;i++){
        ComPtr<IMMDevice> d;ComPtr<IAudioEndpointVolume> v;LPWSTR id=nullptr;
        if(FAILED(list->Item(i,&d))||FAILED(d->GetId(&id)))return 32;
        float scalar=0,db=0;BOOL mute=FALSE;
        if(FAILED(d->Activate(__uuidof(IAudioEndpointVolume),CLSCTX_ALL,nullptr,&v))||
            FAILED(v->GetMasterVolumeLevelScalar(&scalar))||FAILED(v->GetMasterVolumeLevel(&db))||
            FAILED(v->GetMute(&mute)))return 33;
        printf("endpoint=%ls scalar=%.10f dB=%.8f mute=%d\n",id,scalar,db,mute);
        CoTaskMemFree(id);
    }
    return 0;
}
static int tone(int seconds){
    if(seconds<1||seconds>7200)return 40;
    int selected=-1;
    for(UINT i=0;i<waveOutGetNumDevs();i++){
        WAVEOUTCAPSW c{};
        if(!waveOutGetDevCapsW(i,&c,sizeof(c))&&wcsstr(c.szPname,L"G32 USB Audio")){
            if(selected!=-1)return 41;
            selected=int(i);
        }
    }
    if(selected<0)return 42;
    HWAVEOUT h{};
    WAVEFORMATEX fmt{WAVE_FORMAT_PCM,2,48000,192000,4,16,0};
    if(waveOutOpen(&h,UINT(selected),&fmt,0,0,CALLBACK_NULL))return 43;
    std::vector<short> pcm(96000);
    for(int i=0;i<48000;i++)pcm[2*i]=pcm[2*i+1]=short(327*sin(i*6.283185307179586/64));
    WAVEHDR hdr{};
    hdr.lpData=(LPSTR)pcm.data();hdr.dwBufferLength=192000;hdr.dwFlags=WHDR_BEGINLOOP|WHDR_ENDLOOP;hdr.dwLoops=seconds;
    printf("start=%llu G32 waveOut=%d seconds=%d\n",GetTickCount64(),selected,seconds);
    if(waveOutPrepareHeader(h,&hdr,sizeof(hdr))||waveOutWrite(h,&hdr,sizeof(hdr)))return 44;
    ULONGLONG stop=GetTickCount64()+seconds*1000+8000;
    while(!(hdr.dwFlags&WHDR_DONE)&&GetTickCount64()<stop)Sleep(100);
    bool done=(hdr.dwFlags&WHDR_DONE)!=0;
    waveOutReset(h);waveOutUnprepareHeader(h,&hdr,sizeof(hdr));waveOutClose(h);
    printf("stop=%llu done=%u\n",GetTickCount64(),unsigned(done));
    return done?0:45;
}
int wmain(int argc,wchar_t** argv){
    CoInitializeEx(nullptr,COINIT_MULTITHREADED);
    wstring arg=argc>=2?argv[1]:L"";
    int rc=arg==L"usb"?usb():arg==L"hid"?digitizer():arg==L"paths"?topology():arg==L"audio"?audio():
        arg==L"tone"&&argc==3?tone(_wtoi(argv[2])):99;
    CoUninitialize();
    return rc;
}
