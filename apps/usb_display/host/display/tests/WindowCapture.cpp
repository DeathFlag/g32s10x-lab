// Interactive test. No picker, monitor, device enumeration, USB, clock or actual assistant.
// The only accepted source is the exact popup just created by this thread.
#ifdef NDEBUG
#error Assertions required
#endif
#define NOMINMAX
#include "wire.hpp"
#include <cassert>
#include <cstdio>
#include <psapi.h>
#include <pdh.h>
#include <pdhmsg.h>
#pragma comment(lib,"pdh")
static unsigned pans=0,headers=0,lastId=0,commands=0;
static std::vector<BYTE> received;
static BOOL receiveMock(WINUSB_INTERFACE_HANDLE h,UCHAR ep,PUCHAR p,ULONG n,PULONG count,LPOVERLAPPED){
    assert(!h && ep==1 && n>=2 && *p==175);
    if(p[1]==104 || p[1]==105){
        assert(n==7 || n==18);
        unsigned id=0;for(unsigned i=n-4;i<n;++i)id=id*256+p[i];
        assert(id==++lastId);
        if(!headers)assert(n==7 && p[2]==3);
        ++headers;received.clear();
    }else if(p[1]==103){
        unsigned off=(p[2]<<16)|(p[3]<<8)|p[4],len=(p[5]<<16)|(p[6]<<8)|p[7];
        assert(received.size()==off && len+8<=n);received.insert(received.end(),p+8,p+8+len);
    }else if(p[1]==102){
        assert(!received.empty());
        if(!pans)assert(received[0]==255 && received[1]==216 && received.back()==217);
        ++pans;
    }else{assert(p[1]==32 && p[2]!=48 && p[2]!=50);++commands;}
    *count=n;return TRUE;
}
#define WinUsb_WritePipe receiveMock
#include "display.cpp"
#undef WinUsb_WritePipe
#include <windows.graphics.capture.interop.h>
static int serial=1;
static void block(HDC dc,int x,int y,int w,int h,COLORREF c){
    RECT r{x,y,x+w,y+h};auto b=CreateSolidBrush(c);FillRect(dc,&r,b);DeleteObject(b);
}
static LRESULT CALLBACK draw(HWND h,UINT m,WPARAM w,LPARAM l){
    if(m!=WM_PAINT)return DefWindowProcW(h,m,w,l);
    PAINTSTRUCT ps{};auto dc=BeginPaint(h,&ps);RECT r{};GetClientRect(h,&r);
    int x=r.right,y=r.bottom;
    block(dc,0,0,x,y,RGB(10,20,30));
    COLORREF colors[]={RGB(255,0,0),RGB(0,255,0),RGB(0,0,255),RGB(255,255,0)};
    for(int i=0;i<4;++i){
        block(dc,i&1?x-40:0,i&2?y-40:0,40,40,colors[i]);
        block(dc,x*i/4,65,x/4,54,colors[i]);
    }
    SetTextColor(dc,RGB(255,255,255));SetBkMode(dc,TRANSPARENT);
    TextOutW(dc,12,125,L"THE HUB 0123456789",18);
    block(dc,(serial*13)%(x-35),155,35,26,RGB(239,220,208));
    EndPaint(h,&ps);
    return 0;
}
static void pump(){
    MSG msg{};
    while(PeekMessageW(&msg,nullptr,0,0,PM_REMOVE)){TranslateMessage(&msg);DispatchMessageW(&msg);}
}
static void sample(const Snapshot& s){
    auto p=[&](int x,int y){return s.pixels[y*s.width+x]&0xffffff;};
    auto a=p(18,18),b=p(s.width-18,18),c=p(18,s.height-18),d=p(s.width-18,s.height-18);
    int text=0;for(int y=125;y<149;y++)for(int x=10;x<185;++x)text+=p(x,y)>0x888888;
    printf("sample=%dx%d stamp=%lld corners=%06lx/%06lx/%06lx/%06lx glyphs=%d\n",
           s.width,s.height,(long long)s.stamp,a,b,c,d,text);
    assert(a==0xff0000 && b==0xff00 && c==255 && d==0xffff00 && text>40);
    for(int i=0;i<4;++i)assert(p(s.width*(2*i+1)/8,80)==(i==0?a:i==1?b:i==2?c:d));
}
static double cpu(){
    FILETIME a,b,c,d;GetProcessTimes(GetCurrentProcess(),&a,&b,&c,&d);
    auto ticks=[](FILETIME t){return double((uint64_t(t.dwHighDateTime)<<32)|t.dwLowDateTime);};
    return (ticks(c)+ticks(d))/1e7;
}
static void resources(const char* step){
    PROCESS_MEMORY_COUNTERS_EX p{};DWORD handles=0;
    GetProcessMemoryInfo(GetCurrentProcess(),(PROCESS_MEMORY_COUNTERS*)&p,sizeof p);
    GetProcessHandleCount(GetCurrentProcess(),&handles);
    printf("%s handles=%lu private_KiB=%zu working_KiB=%zu GDI=%lu\n",step,handles,p.PrivateUsage/1024,p.WorkingSetSize/1024,GetGuiResources(GetCurrentProcess(),GR_GDIOBJECTS));
}
struct Gpu {
    PDH_HQUERY q{};PDH_HCOUNTER count{};
    Gpu(){
        wstring path=L"\\GPU Engine(*)\\Utilization Percentage";
        if(!PdhOpenQueryW(nullptr,0,&q) && !PdhAddEnglishCounterW(q,path.c_str(),0,&count))PdhCollectQueryData(q);
    }
    void read(){
        DWORD bytes=0,n=0;
        if(count && !PdhCollectQueryData(q) && PdhGetFormattedCounterArrayW(count,PDH_FMT_DOUBLE,&bytes,&n,nullptr)==PDH_MORE_DATA){
            std::vector<BYTE> buffer(bytes);
            auto data=(PDH_FMT_COUNTERVALUE_ITEM_W*)buffer.data();
            double peak=0;
            if(!PdhGetFormattedCounterArrayW(count,PDH_FMT_DOUBLE,&bytes,&n,data)){
                auto prefix=L"pid_"+std::to_wstring(GetCurrentProcessId())+L"_";
                DWORD matched=0;
                for(DWORD i=0;i<n;++i)if(wstring(data[i].szName).starts_with(prefix)){
                    ++matched;peak=std::max(peak,data[i].FmtValue.doubleValue);
                }
                if(!matched){puts("GPU counter unavailable (no matching instance)");return;}
                n=matched;
                printf("GPU engines=%lu max_engine_interval_avg=%.3f%%\n",n,peak);return;
            }
        }
        puts("GPU counter unavailable");
    }
    ~Gpu(){if(q)PdhCloseQuery(q);}
};
struct SimBroker {
    HWND h;MirrorSource& src;
    unsigned session=0,opens=0,accepted=0,rejected=0,generation=0;
    double begin=seconds(),next=0;
    int mode=0;
    bool moved=false,checked=false,large=false,closed=false,occluded=false;
    int64_t previousStamp=0;
    HWND cover=nullptr;
    void step(){
        pump();double t=seconds()-begin;
        if(t<next || closed)return;
        next=t+.032;
        if(gpu && ((sampled==0 && t>1.3) || (sampled==1 && t>2.5))){
            printf("during t=%.3f ",t);gpu->read();++sampled;resources("running");
        }
        if(t>.55 && !moved){
            moved=true;SetWindowPos(h,nullptr,85,80,0,0,SWP_NOSIZE|SWP_NOACTIVATE|SWP_NOZORDER);
            cover=CreateWindowExW(WS_EX_TOOLWINDOW|WS_EX_NOACTIVATE,L"STATIC",L"",WS_POPUP|WS_VISIBLE|SS_BLACKRECT,
                      90,85,130,100,nullptr,nullptr,GetModuleHandleW(nullptr),nullptr);
        }
        if(t>1.05 && cover){DestroyWindow(cover);cover=nullptr;}
        if(t>1.1 && !large){large=true;SetWindowPos(h,nullptr,0,0,400,240,SWP_NOMOVE|SWP_NOZORDER|SWP_NOACTIVATE);}
        if(t>.65 && t<2.5){++serial;InvalidateRect(h,nullptr,FALSE);UpdateWindow(h);}
        {
            std::lock_guard lock(src.slot->guard);
            auto frame=src.slot->latest;
            if(frame && (!checked || (large && frame->width==400 && mode<2) || (cover && mode==0 && frame->stamp>previousStamp && t>.72))){
                sample(*frame);checked=true;
                previousStamp=frame->stamp;
                if(cover && t>.72){mode=1;occluded=true;puts("PASS updated frame during test overlay");}
                if(frame->width==400)mode=2;
            }
        }
        if(t>3.3 && closeSource){DestroyWindow(h);closed=true;}
    }
    bool closeSource=false;
    Gpu* gpu=nullptr;
    int sampled=0;
};
static int perform(int round,Controls& ctl,Gpu& gpu){
    headers=pans=commands=lastId=0;serial=1;
    HWND h=CreateWindowExW(WS_EX_TOOLWINDOW|WS_EX_NOACTIVATE,L"HubOwnedCapture71",L"THE HUB · Synthetic 71B",
          WS_POPUP|WS_VISIBLE,50,50,320,210,nullptr,nullptr,GetModuleHandleW(nullptr),nullptr);
    DWORD pid=0;
    assert(h && GetWindowThreadProcessId(h,&pid)==GetCurrentThreadId() && pid==GetCurrentProcessId());
    UpdateWindow(h);pump();
    auto factory=winrt::get_activation_factory<wgc::GraphicsCaptureItem,IGraphicsCaptureItemInterop>();
    wgc::GraphicsCaptureItem item{nullptr};
    auto hr=factory->CreateForWindow(h,winrt::guid_of<wgc::GraphicsCaptureItem>(),winrt::put_abi(item));
    printf("round=%d CreateForWindow(own)=0x%08lx\n",round,hr);check(hr);
    assert(item.DisplayName()==L"THE HUB · Synthetic 71B");
    assert(!ctl.allowVideo && !ctl.get().video() && !ctl.get().mirroring());
    struct NotInstalled {
        unsigned attempts=0,withdrawals=0;
        bool open(){++attempts;return false;}
        void withdraw(){++withdrawals;}
    } absent;
    assert(!startSharing(ctl,nullptr) && !ctl.allowVideo && !openSource(absent,ctl,{}));
    SourcePicker picker;
    assert(WTSRegisterSessionNotification(h,NOTIFY_FOR_THIS_SESSION));
    WTSUnRegisterSessionNotification(h);
    auto old=startSharing(ctl,item);assert(old);
    picker.cancel(ctl,EndReason::stopped);assert(!old->live() && !ctl.allowVideo);
    auto target=startSharing(ctl,item);
    endSharing(ctl,old,EndReason::closed);
    assert(selectedSource(ctl)==target && target->live());
    assert(openSource(absent,ctl,target) && !absent.attempts && absent.withdrawals==1);
    puts("PASS selection cancel=no capture openSource private_open=0");
    assert(target && ctl.allowVideo && ctl.get().video() && ctl.get().adapter==hub::Adapter::absent);
    Wire port;port.packetSize=round%2?64:512;port.automatic=true;port.rotation=round/2;
    MirrorSource source(target,port.rotation);Video video(port);SimBroker broker{h,source};
    broker.closeSource=round==7;
    broker.gpu=&gpu;
    broker.begin=seconds();
    double start=seconds(),usage=cpu();
    auto result=sendMirror(source,port,video,broker,[&]{return seconds()-start>(round==7?5:3.3);},
                           []{return true;},[](auto...){});
    double elapsed=seconds()-start;
    printf("end=%d hr=%08lx MPS=%u turn=%u resize=%u elapsed=%.3f capture=%u converted=%u dropped=%u capture_ms=%.3f fit_ms=%.3f encoded=%lu encode_ms=%.3f jpeg=%llu rgb=%llu patches=%llu packets=%u write_ms=%.3f bytes=%llu PAN=%u commands=%u capture_fps=%.2f video_fps=%.2f cpu_one_core=%.1f%%\n",
           int(result),source.slot->error.load(),port.packetSize,port.rotation,source.slot->resized.load(),elapsed,
           source.slot->captured.load(),source.converted,source.image->dropped,source.slot->captureUs.load()/1000.,
           source.convertMs,video.seq,video.encodeMs,video.jpegs,video.raw,video.patches,video.packets,
           video.writeMs,video.bytes,pans,commands,source.slot->captured.load()/elapsed,video.seq/elapsed,(cpu()-usage)*100/elapsed);
    printf("clipped_discarded=%u\n",source.slot->clipped.load());
    endSharing(ctl,target,result);
    assert(!ctl.allowVideo && !ctl.get().mirroring() && !source.slot->latest);
    puts("retired");
    if(broker.cover)DestroyWindow(broker.cover);
    if(IsWindow(h))DestroyWindow(h);
    puts("test window destroyed");
    return broker.checked && broker.occluded && broker.mode==2 && video.seq>=3 && video.jpegs && video.raw && pans>headers &&
           video.seq==headers && commands==12 && source.slot->resized && result==(round==7?EndReason::closed:EndReason::stopped)?0:4;
}
int main()try{
    _set_error_mode(_OUT_TO_STDERR);
    setvbuf(stdout,nullptr,_IONBF,0);
    check(RoInitialize(RO_INIT_MULTITHREADED));
    SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    printf("admin=%d console=%d supported=%d no_lab=1 no_device=1\n",IsUserAnAdmin(),inputSession(),wgc::GraphicsCaptureSession::IsSupported());
    assert(!IsUserAnAdmin());
    WNDCLASSW cls{};cls.lpszClassName=L"HubOwnedCapture71";cls.lpfnWndProc=draw;cls.hInstance=GetModuleHandleW(nullptr);
    assert(RegisterClassW(&cls));
    HANDLE idle=CreateEventW(nullptr,TRUE,FALSE,nullptr),stop=CreateEventW(nullptr,TRUE,FALSE,nullptr);
    Controls ctl{idle,stop};
    ctl.update([](State& s){s.board=Board::present;s.hid=Hid::ready;s.bulk=Bulk::bound;
        s.adapter=hub::Adapter::absent;s.music.status=Music::missing;});
    resources("start");
    Gpu gpu;
    for(int i=0;i<8;++i){
        int rc=perform(i,ctl,gpu);puts("scope released");pump();Sleep(250);resources("released");if(rc)return rc;
    }
    CloseHandle(idle);CloseHandle(stop);puts("PASS WGC -> simulated USB");
    return 0;
}catch(const winrt::hresult_error& e){printf("winrt hr=%08lx\n",long(e.code()));return 5;}
 catch(HRESULT e){printf("hr=%08lx\n",e);return 6;}
