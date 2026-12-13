#pragma once
#include "transport.hpp"
#include <mmdeviceapi.h>
#include <audioclient.h>
#include <audioclientactivationparams.h>
#include <functiondiscoverykeys_devpkey.h>
#include <complex>
#include <numbers>
#pragma comment(lib,"mmdevapi")
#pragma comment(lib,"uuid")

namespace hub {
using winrt::com_ptr;
inline std::vector<std::pair<wstring,wstring>> outputs(){
    std::vector<std::pair<wstring,wstring>> out;
    com_ptr<IMMDeviceEnumerator> devices;
    com_ptr<IMMDeviceCollection> list;
    UINT n=0;
    if(FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator),nullptr,CLSCTX_ALL,IID_PPV_ARGS(devices.put())))||
       FAILED(devices->EnumAudioEndpoints(eRender,DEVICE_STATE_ACTIVE,list.put()))||
       FAILED(list->GetCount(&n)))return out;
    for(UINT i=0;i<n;i++){
        com_ptr<IMMDevice> d;
        com_ptr<IPropertyStore> props;
        LPWSTR id=nullptr;PROPVARIANT v{};
        if(SUCCEEDED(list->Item(i,d.put()))&&SUCCEEDED(d->GetId(&id))&&
           SUCCEEDED(d->OpenPropertyStore(STGM_READ,props.put()))&&
           SUCCEEDED(props->GetValue(PKEY_Device_FriendlyName,&v))&&v.vt==VT_LPWSTR)
            out.emplace_back(id,v.pwszVal);
        PropVariantClear(&v);CoTaskMemFree(id);
    }
    return out;
}
struct Activated : winrt::implements<Activated,IActivateAudioInterfaceCompletionHandler> {
    HANDLE signal=CreateEvent(nullptr,TRUE,FALSE,nullptr);
    ~Activated(){CloseHandle(signal);}
    com_ptr<IAudioClient> client;
    HRESULT __stdcall ActivateCompleted(IActivateAudioInterfaceAsyncOperation *op) noexcept override{
        HRESULT result=E_FAIL;com_ptr<IUnknown> p;
        if(SUCCEEDED(op->GetActivateResult(&result,p.put()))&&SUCCEEDED(result)&&p)
            p->QueryInterface(IID_PPV_ARGS(client.put()));
        SetEvent(signal);return S_OK;
    }
};

// One current window only, independent channels, Hann window and 4x padding.
struct Spectrum {
    using Bin=std::complex<float>;
    static constexpr unsigned N=8192,window=2048;
    std::mutex lock;
    Bytes current;
    std::jthread thread;
    unsigned selected=0,pid=0;
    wstring endpoint;
    std::vector<Bin> x=std::vector<Bin>(N);
    std::array<short,2*window> ring{};
    void analyze(unsigned cursor){
        float peak[32]{};
        for(unsigned ch=0;ch<2;ch++){
            std::fill(x.begin(),x.end(),Bin{});
            for(unsigned j=0;j<window;j++){
                float h=.5f-.5f*cosf(2*std::numbers::pi_v<float>*j/(window-1));
                x[j]=ring[2*((cursor+j)%window)+ch]*(h/32768.f);
            }
            for(unsigned i=1,j=0;i<N;i++){
                unsigned bit=N>>1;
                for(;j&bit;bit>>=1)j^=bit;
                j^=bit;
                if(i<j)std::swap(x[i],x[j]);
            }
            for(unsigned width=2;width<=N;width*=2){
                Bin step=std::polar(1.f,-2*std::numbers::pi_v<float>/width);
                for(unsigned j=0;j<N;j+=width){
                    Bin w(1.f);
                    for(unsigned k=0;k<width/2;k++){
                        Bin a=x[j+k],b=w*x[j+k+width/2];
                        x[j+k]=a+b;x[j+k+width/2]=a-b;w*=step;
                    }
                }
            }
            unsigned k=8;
            for(int i=0;i<32;i++){
                float edge=45*powf(16000.f/45,(i+1)/32.f)*N/48000.f;
                for(;k<edge;k++)peak[i]=std::max(peak[i],std::norm(x[k]));
            }
        }
        Bytes data;append(data,GetTickCount());
        for(float p:peak){
            float db=10*log10f(std::max(1.e-10f,p*(16.f/(window*window))));
            data.push_back(uint8_t(std::clamp((db+65)*4.25f,0.f,255.f)));
        }
        std::scoped_lock guard(lock);current=std::move(data);
    }
    void capture(std::stop_token stop){
        com_ptr<IAudioClient> client;
        if(selected==2){
            AUDIOCLIENT_ACTIVATION_PARAMS a{};
            a.ActivationType=AUDIOCLIENT_ACTIVATION_TYPE_PROCESS_LOOPBACK;
            a.ProcessLoopbackParams.TargetProcessId=pid;
            a.ProcessLoopbackParams.ProcessLoopbackMode=PROCESS_LOOPBACK_MODE_INCLUDE_TARGET_PROCESS_TREE;
            PROPVARIANT args{};args.vt=VT_BLOB;args.blob={sizeof(a),(BYTE*)&a};
            auto callback=winrt::make_self<Activated>();
            com_ptr<IActivateAudioInterfaceAsyncOperation> op;
            if(FAILED(ActivateAudioInterfaceAsync(VIRTUAL_AUDIO_DEVICE_PROCESS_LOOPBACK,__uuidof(IAudioClient),
                                                 &args,callback.get(),op.put())))return;
            for(int i=0;i<80&&!stop.stop_requested();i++)
                if(WaitForSingleObject(callback->signal,40)==WAIT_OBJECT_0){client=callback->client;break;}
        }else{
            com_ptr<IMMDeviceEnumerator> devices;com_ptr<IMMDevice> device;
            if(FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator),nullptr,CLSCTX_ALL,IID_PPV_ARGS(devices.put())))||
               FAILED(devices->GetDevice(endpoint.c_str(),device.put()))||
               FAILED(device->Activate(__uuidof(IAudioClient),CLSCTX_ALL,nullptr,client.put_void())))return;
        }
        WAVEFORMATEX format{WAVE_FORMAT_PCM,2,48000,192000,4,16,0};
        DWORD flags=AUDCLNT_STREAMFLAGS_LOOPBACK|AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM|AUDCLNT_STREAMFLAGS_EVENTCALLBACK;
        com_ptr<IAudioCaptureClient> reader;
        winrt::handle ready(CreateEventW(nullptr,FALSE,FALSE,nullptr));
        if(!client||FAILED(client->Initialize(AUDCLNT_SHAREMODE_SHARED,flags,0,0,&format,nullptr))||
           FAILED(client->SetEventHandle(ready.get()))||FAILED(client->GetService(IID_PPV_ARGS(reader.put())))||
           FAILED(client->Start()))return;
        unsigned cursor=0,last=0;
        ring.fill(0);
        while(!stop.stop_requested()){
            if(WaitForSingleObject(ready.get(),70)!=WAIT_OBJECT_0)continue;
            UINT n=0;bool any=false;
            while(SUCCEEDED(reader->GetNextPacketSize(&n))&&n){
                BYTE *raw=nullptr;DWORD mask=0;
                if(FAILED(reader->GetBuffer(&raw,&n,&mask,nullptr,nullptr)))return;
                for(UINT i=0;i<n;i++){
                    if(mask&AUDCLNT_BUFFERFLAGS_SILENT)ring[2*cursor]=ring[2*cursor+1]=0;
                    else memcpy(&ring[2*cursor],raw+4*i,4);
                    cursor=(cursor+1)%window;
                }
                reader->ReleaseBuffer(n);any=true;
            }
            if(any&&GetTickCount()-last>=55){analyze(cursor);last=GetTickCount();}
        }
        client->Stop();
    }
    void select(unsigned kind,unsigned target,const wstring& id){
        if(selected==kind&&pid==target&&endpoint==id)return;
        thread=std::jthread{};
        current.clear();selected=kind;pid=target;endpoint=id;
        if(kind)thread=std::jthread([this](std::stop_token stop){
            winrt::init_apartment();
            while(!stop.stop_requested()){
                capture(stop);
                for(int i=0;i<20&&!stop.stop_requested();i++)Sleep(50);
            }
            winrt::uninit_apartment();
        });
    }
    bool read(Bytes& b){
        std::scoped_lock guard(lock);
        if(current.empty())return false;
        b.swap(current);return GetTickCount()-little(b.data())<200;
    }
    ~Spectrum(){thread=std::jthread{};}
};
}
