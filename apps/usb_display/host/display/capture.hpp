#pragma once
#include "video.hpp"
#include "chart_guard.hpp"
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Graphics.Capture.h>
#include <winrt/Windows.Graphics.DirectX.Direct3D11.h>
#include <windows.graphics.directx.direct3d11.interop.h>
#include <d3d11.h>
#include <atomic>
#include <mutex>
#include <thread>
#pragma comment(lib,"windowsapp")
#pragma comment(lib,"d3d11")
namespace hub {
namespace wgc=winrt::Windows::Graphics::Capture;
namespace dx=winrt::Windows::Graphics::DirectX;
using CaptureSize=winrt::Windows::Graphics::SizeInt32;
struct Snapshot {
    int width{},height{};
    int64_t stamp{};
    std::vector<ULONG> pixels;
};
inline void validateSize(CaptureSize s){
    if(s.Width<1 || s.Height<1 || s.Width>8192 || s.Height>8192 ||
       int64_t(s.Width)*s.Height>16777216) throw E_INVALIDARG;
}
// BGRA8 SDR, top down, opaque output. Fixed point, centre-aligned bilinear fit.
inline void fit(const Snapshot& src,Frame& dst,unsigned rotation){
    const int w=(rotation&1)?H:W,h=(rotation&1)?W:H;
    const int x=src.width,y=src.height;
    validateSize({x,y});
    if(src.pixels.size()!=size_t(x)*y) throw E_INVALIDARG;
    int a=std::max(1,std::min(w,h*x/y)),b=std::max(1,std::min(h,w*y/x));
    dst.width=w; dst.height=h;
    std::fill_n(dst.pixels,N,0UL);
    auto coord=[](int i,int in,int out){
        return std::clamp(int((2LL*i+1)*128*in/out)-128,0,(in-1)*256);
    };
    auto mix=[](ULONG l,ULONG r,unsigned t){
        constexpr ULONG rb=0xff00ff,g=0xff00;
        return ((((l&rb)*(256-t)+(r&rb)*t)>>8)&rb) | ((((l&g)*(256-t)+(r&g)*t)>>8)&g);
    };
    for(int j=0;j<b;++j){
        int v=coord(j,y,b);
        auto top=src.pixels.data()+(v>>8)*x;
        auto bottom=top+((v>>8)+1<y?x:0);
        auto dest=dst.pixels+((h-b)/2+j)*w+(w-a)/2;
        for(int i=0;i<a;++i){
            int u=coord(i,x,a),p=u>>8,q=std::min(p+1,x-1);
            dest[i]=mix(mix(top[p],top[q],u&255),mix(bottom[p],bottom[q],u&255),v&255);
        }
    }
}
enum class EndReason { live, stopped, closed, denied, lost, timeout, failed, locked, busy, expired };
struct Selection {
    wgc::GraphicsCaptureItem item{nullptr};
    std::atomic<EndReason> reason{};
    MirrorProgress progress;
    unsigned chartId{};
    unsigned link{};
    bool live() const {return reason==EndReason::live;}
    void cancel(EndReason r){
        auto expected=EndReason::live;
        reason.compare_exchange_strong(expected,r);
    }
};
using Target=std::shared_ptr<Selection>;
struct FrameSlot {
    std::mutex guard;
    std::shared_ptr<Snapshot> latest;
    unsigned number=0,dropped=0;
    bool unread=false;
    std::atomic<long> error{};
    std::atomic<unsigned> resized{},captured{},clipped{};
    std::atomic<long long> captureUs{};
    void publish(const Target& target,std::shared_ptr<Snapshot> pixels){
        std::lock_guard lock(guard);
        if(!target->live() || (latest && pixels->stamp<=latest->stamp))return;
        if(unread)++dropped;
        unread=true;
        latest=std::move(pixels);
        if(!++number)++number;
    }
};
struct CaptureDevice {
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> ctx;
    ComPtr<ID3D11Texture2D> staging;
    dx::Direct3D11::IDirect3DDevice bridge{nullptr};
    CaptureDevice(){
        HRESULT hr=E_FAIL;
        for(auto type:{D3D_DRIVER_TYPE_HARDWARE,D3D_DRIVER_TYPE_WARP}){
            hr=D3D11CreateDevice(nullptr,type,nullptr,D3D11_CREATE_DEVICE_BGRA_SUPPORT,nullptr,0,
                                 D3D11_SDK_VERSION,&device,nullptr,&ctx);
            if(SUCCEEDED(hr))break;
        }
        check(hr);
        ComPtr<IDXGIDevice> gpu;
        check(device.As(&gpu));
        winrt::com_ptr<IInspectable> out;
        check(CreateDirect3D11DeviceFromDXGIDevice(gpu.Get(),out.put()));
        bridge=out.as<dx::Direct3D11::IDirect3DDevice>();
    }
    std::shared_ptr<Snapshot> copy(wgc::Direct3D11CaptureFrame const& frame,const Target& target){
        auto size=frame.ContentSize();
        auto access=frame.Surface().as<::Windows::Graphics::DirectX::Direct3D11::IDirect3DDxgiInterfaceAccess>();
        ComPtr<ID3D11Texture2D> tex;
        check(access->GetInterface(IID_PPV_ARGS(&tex)));
        D3D11_TEXTURE2D_DESC desc{};
        tex->GetDesc(&desc);
        if(desc.Format!=DXGI_FORMAT_B8G8R8A8_UNORM)throw E_INVALIDARG;
        // DWM can still return an old-sized surface after Recreate. Never read
        // padding or interpret its clipped content as a complete new image.
        if(desc.Width!=UINT(size.Width) || desc.Height!=UINT(size.Height))return {};
        if(!staging){
            desc.Width=size.Width;desc.Height=size.Height;
            desc.Usage=D3D11_USAGE_STAGING;desc.BindFlags=desc.MiscFlags=0;
            desc.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
            check(device->CreateTexture2D(&desc,nullptr,&staging));
        }
        D3D11_BOX box{0,0,0,UINT(size.Width),UINT(size.Height),1};
        ctx->CopySubresourceRegion(staging.Get(),0,0,0,0,tex.Get(),0,&box);
        auto data=std::make_shared<Snapshot>();
        data->width=size.Width;data->height=size.Height;
        data->stamp=frame.SystemRelativeTime().count();
        data->pixels.resize(size_t(size.Width)*size.Height);
        D3D11_MAPPED_SUBRESOURCE map{};
        auto start=seconds();
        for(;;){
            if(!target->live())throw E_ABORT;
            auto hr=ctx->Map(staging.Get(),0,D3D11_MAP_READ,D3D11_MAP_FLAG_DO_NOT_WAIT,&map);
            if(hr!=DXGI_ERROR_WAS_STILL_DRAWING){check(hr);break;}
            if(seconds()-start>.4)throw DXGI_ERROR_DEVICE_HUNG;
            ctx->Flush();Sleep(1);
        }
        for(int i=0;i<size.Height;++i)
            memcpy(data->pixels.data()+i*size.Width,static_cast<BYTE*>(map.pData)+i*map.RowPitch,size.Width*4);
        ctx->Unmap(staging.Get(),0);
        return data;
    }
};
// No USB handles or UI pointers cross into WGC. One writer, one replaceable CPU slot.
inline void recordFrames(const Target& target,FrameSlot& slot){
    if(!wgc::GraphicsCaptureSession::IsSupported())throw E_NOTIMPL;
    auto item=target->item;
    auto closed=item.Closed(winrt::auto_revoke,[weak=std::weak_ptr<Selection>(target)](auto&&,auto&&){
        if(auto selected=weak.lock())selected->cancel(EndReason::closed);
    });
    auto size=item.Size();validateSize(size);
    CaptureDevice gpu;
    constexpr auto format=dx::DirectXPixelFormat::B8G8R8A8UIntNormalized;
    auto pool=wgc::Direct3D11CaptureFramePool::CreateFreeThreaded(gpu.bridge,format,2,size);
    auto session=pool.CreateCaptureSession(item);
    session.IsCursorCaptureEnabled(false);
    if(target->chartId && (!chartGuard.visible() || size.Width!=480 || size.Height!=854 ||
                          target->chartId!=chartGuard.current()))throw E_ACCESSDENIED;
    if(target->live())session.StartCapture();
    double resizing=0,accessCheck=0;
    while(target->live()){
        if(resizing && seconds()-resizing>2)throw E_INVALIDARG;
        if(seconds()>=accessCheck){
            if(!wgc::GraphicsCaptureSession::IsSupported())throw E_ACCESSDENIED;
            accessCheck=seconds()+1;
        }
        check(gpu.device->GetDeviceRemovedReason());
        double begin=seconds();
        auto frame=pool.TryGetNextFrame();
        if(!frame){Sleep(5);continue;}
        auto content=frame.ContentSize();
        validateSize(content);
        if(target->chartId && (content.Width!=480 || content.Height!=854))throw E_ACCESSDENIED;
        if(content.Width!=size.Width || content.Height!=size.Height){
            if(!resizing)resizing=seconds();
            frame.Close();frame=nullptr;gpu.staging.Reset();
            size=content;
            pool.Recreate(gpu.bridge,format,2,size);
            ++slot.resized;
            continue;
        }
        auto data=gpu.copy(frame,target);
        frame.Close();
        if(!data){++slot.clipped;if(!resizing)resizing=seconds();continue;}
        if(target->chartId && (!chartGuard.visible() || target->chartId!=chartGuard.current() ||
                              !ChartGuard::matches(data->pixels,target->chartId)))throw E_ACCESSDENIED;
        resizing=0;
        slot.captureUs+=static_cast<long long>((seconds()-begin)*1e6);
        ++slot.captured;
        slot.publish(target,std::move(data));
    }
    session.Close();pool.Close();
}
struct MirrorSource {
    Target target;
    std::shared_ptr<FrameSlot> slot=std::make_shared<FrameSlot>();
    std::unique_ptr<Frame> image=std::make_unique<Frame>();
    Request req{version,board,0,1,0};
    const unsigned& rotation;
    unsigned angle=4;
    double convertMs=0;
    unsigned converted=0;
    std::thread producer;
    explicit MirrorSource(Target pick,const unsigned& turn):target(std::move(pick)),rotation(turn){
        image->epoch=1;image->stage=Stage::awaitingFrame;
    }
    void begin(){
        producer=std::thread([selected=target,s=slot]{
            HRESULT hr=RoInitialize(RO_INIT_MULTITHREADED);
            if(SUCCEEDED(hr)){
                try{recordFrames(selected,*s);}
                catch(const winrt::hresult_error& e){hr=e.code();}
                catch(HRESULT e){hr=e;}
                catch(...){hr=E_FAIL;}
                RoUninitialize();
            }
            if(FAILED(hr) && selected->live()){
                s->error=hr;
                selected->cancel(hr==E_ACCESSDENIED?EndReason::denied:EndReason::failed);
            }
        });
    }
    bool fetch(){
        std::shared_ptr<Snapshot> data;
        unsigned id;
        {
            std::lock_guard lock(slot->guard);
            if(!target->live() || !slot->latest || (!slot->unread && angle==rotation))return false;
            slot->unread=false;
            data=slot->latest;id=slot->number;
            image->dropped=slot->dropped;
        }
        double start=seconds();
        fit(*data,*image,rotation);
        convertMs+=(seconds()-start)*1000; ++converted;
        if(!target->live())return false;
        angle=rotation;image->stage=Stage::ready;
        req.last=image->sequence=id;
        return true;
    }
    void close(){
        target->cancel(EndReason::stopped);
        if(producer.joinable()){
            if(WaitForSingleObject(producer.native_handle(),750)==WAIT_OBJECT_0)producer.join();
            else producer.detach(); // isolated, cancelled, never owns a writer
        }
        std::lock_guard lock(slot->guard);
        slot->latest.reset();
        slot->unread=false;
        req.last=0;
    }
    ~MirrorSource(){close();}
};
} // namespace hub
