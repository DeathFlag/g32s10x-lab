// Production stream(), watchDriver(), Desktop::fetch(), encoder and Lease. Only I/O and time are modeled.
#define NOMINMAX
#include <windows.h>
#include <winusb.h>
#include <cassert>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <filesystem>
#include <iostream>
#include "panel.hpp"
#include "lease.hpp"
using namespace panel;
static unsigned ms, polls, starts, pans, writes, watches, parkAt, frames, firstAt, received, leases;
static unsigned scenario, limit;
static Lease lease;
static bool failWrite, useMusic;
static ULONG expectedPixel;
static BOOL fakeIo(HANDLE,DWORD code,LPVOID data,DWORD in,LPVOID dst,DWORD capacity,LPDWORD n,LPOVERLAPPED){
    auto r=static_cast<Request*>(data);
    assert(code==panel::poll && in==sizeof(Request) && r->protocol==version && capacity==sizeof(Frame));
    if(!lease.online(ms)) ++leases;
    assert(lease.accept(42,ms));
    ++polls;
    if(r->watch) ++watches;
    auto f=static_cast<Frame*>(dst);
    *n=headerBytes;
    f->protocol=version;
    f->epoch=1;
    f->error=0;
    f->sequence=0;
    f->stage=Stage::awaitingFrame;
    if(scenario==9){*n=0;return TRUE;}
    if(scenario==10){f->protocol--;return TRUE;}
    if(scenario==3 && ms<13000){f->stage=Stage::initFailed;f->error=E_FAIL;return TRUE;}
    if(scenario==11 && ms<13000){f->stage=Stage::reportFailed;f->error=E_FAIL;return TRUE;}
    if(scenario==12 && ms<13000){f->stage=Stage::awaitingChain;return TRUE;}
    if(scenario==13 && ms<13000){f->stage=Stage::awaitingMode;return TRUE;}
    if(scenario==16||scenario==20||scenario==21) f->stage=Stage::awaitingChain;
    if(ms<firstAt) return TRUE;
    if((scenario==17||scenario==22) && ms>=2000){
        f->epoch=2;
        if(ms<15500) return TRUE;
    }
    if((scenario==4||scenario==5||scenario==6)&&ms>=2000){
        f->epoch=2;
        if(ms<6500){
            f->stage=scenario==4?Stage::chainFailed:scenario==5?Stage::disabled:Stage::awaitingFrame;
            if(scenario==4)f->error=E_FAIL;
            return TRUE;
        }
    }
    f->sequence=1;
    f->stage=Stage::ready;
    if(r->watch || (r->epoch==f->epoch && r->last==f->sequence))return TRUE;
    f->width=W;f->height=H;
    f->pixels[0]=expectedPixel=f->epoch*0x00112233;
    *n=sizeof(Frame);
    ++received;
    return TRUE;
}
static BOOL fakeWrite(WINUSB_INTERFACE_HANDLE,BYTE,PUCHAR p,ULONG count,PULONG n,LPOVERLAPPED){
    ++writes;
    *n=count;
    if(count==4 && p[2]==31 && p[3]==1)++starts;
    if(count==2 && p[0]==175 && p[1]==102){
        assert(received && ms>=firstAt && !useMusic);
        if(scenario>=4 && scenario<=6)assert(ms<2000||ms>=6500);
        if(scenario==17||scenario==22)assert(ms<2000||ms>=15500);
        if(failWrite){SetLastError(ERROR_WRITE_FAULT);return FALSE;}
        ++pans;
    }
    return TRUE;
}
static BOOL emptyHid(HANDLE,LPVOID,DWORD,LPDWORD,LPOVERLAPPED){SetLastError(ERROR_NO_DATA);return FALSE;}
static BOOL clockMs(LARGE_INTEGER* v){v->QuadPart=ms;return TRUE;}
static BOOL frequency(LARGE_INTEGER* v){v->QuadPart=1000;return TRUE;}
#define WinUsb_WritePipe fakeWrite
#define ReadFile emptyHid
static auto realTime=QueryPerformanceCounter;
static auto realHz=QueryPerformanceFrequency;
#define QueryPerformanceCounter clockMs
#define QueryPerformanceFrequency frequency
#define Sleep(x) (ms+=(x))
#include "video.hpp"
#undef ReadFile
#define DeviceIoControl fakeIo
static hub::Wire* observed=nullptr;
static BOOL checkReset(HANDLE event){
    if(observed) assert(observed->file==INVALID_HANDLE_VALUE && !observed->usb &&
        observed->hid==INVALID_HANDLE_VALUE && WaitForSingleObject(event,0)==WAIT_OBJECT_0);
    return ResetEvent(event);
}
#define ResetEvent checkReset
#define HUB_STREAM_TEST
#include "display.cpp"
struct StubBroker {
    Wire& wire;
    unsigned session=0,opens=0,accepted=0,rejected=0,generation=0;
    void step(){
        useMusic=(scenario==7 && ms>=2000 && ms<9000)
            || (scenario==16 && ms%6000>=3000 && ms%6000<5000)
            || (scenario==19 && ms<10000) || (scenario==21 && ms>=3000 && ms<5000)
            || (scenario==22 && ms<13000);
        BYTE page[7]={0,128,0x48,0x42,BYTE(useMusic),0x47,0x32};
        wire.notice(page);
        session=useMusic?2:0;
    }
};
static bool transmitting(){
    return owner==Owner::desktop||owner==Owner::shared||owner==Owner::stationary;
}
static void test(unsigned k,unsigned delay,unsigned end){
    scenario=k;firstAt=delay;limit=end;
    ms=polls=starts=pans=writes=watches=parkAt=frames=received=leases=0;
    owner=Owner::claiming;failWrite=(k==8);useMusic=false;lease.clear();
    Desktop desk;
    unsigned totalJpeg=0,totalRaw=0,parks=0;
    bool seenMusic=false,seenDisable=false,seenWaiting=false,invalid=false;
    auto stop=[&]{
        if(!pans)assert(!transmitting());
        if(ms<firstAt)assert(!pans && !writes);
        if(owner==Owner::music)seenMusic=true;
        if(owner==Owner::disabled)seenDisable=true;
        if(owner==Owner::first)seenWaiting=true;
        return ms>=limit;
    };
    auto note=[&](const char* tag,auto...){
        if(!strcmp(tag,"first-usb"))assert(pans && !transmitting());
    };
    try{
        while(!stop()){
            Wire wire;wire.packetSize=512;
            StubBroker broker{wire};
            Video video(wire);
            bool park=stream(desk,wire,video,broker,stop,note);
            totalJpeg+=unsigned(video.jpegs);
            totalRaw+=unsigned(video.raw);
            frames+=video.seq;
            if(video.seq)assert(video.last[0]==expectedPixel);
            if(!park)break;
            ++parks;
            parkAt=ms;
            video.invalidate();wire.close();
            if(!watchDriver(desk,stop,[]{return scenario!=18 || ms<11000;},note))break;
        }
    }catch(HRESULT hr){
        assert(!pans && !transmitting());
        if(k==8)assert(hr==E_HANDLE);
        else assert((k==9||k==10)&&hr==HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));
        invalid=true;
    }
    assert(leases==1 && lease.online(ms));
    if(end==30000 || k>=16){
        assert(!invalid);
        if(k==2||k==16||k==18||k==20||k==21){
            assert(!pans && !frames && !writes && !starts && !transmitting() && watches>0);
            assert(parks==1 && parkAt>=8000 && parkAt<=8300);
        }
        if(k==17||k==22){
            assert(parkAt>=10000 && parkAt<=10300 && parks==1 && received==2);
            assert(totalJpeg==(k==17?2u:1u) && totalRaw==totalJpeg);
        }
        if(k==18)assert(ms>=11000 && ms<13000);
        if(k==19)assert(seenMusic && !parks && starts==1 && totalJpeg==1 && totalRaw==1);
    }
    else if(k==8||k==9||k==10)assert(invalid);
    else if(k==2)assert(!invalid && !pans && !frames && !writes && !starts && parks==1 && parkAt>=8000 &&
                        parkAt<=8300 && watches>=4 && watches<20 && owner==Owner::timeout);
    else{
        assert(!invalid && totalJpeg>=1 && totalRaw>=1 && owner==Owner::stationary);
        if(k<2)assert(seenWaiting && frames==2 && starts==1 && !watches && received==1);
        if(k==3||(k>=11&&k!=14))assert(parks==1 && watches>3 && watches<22 && received==1 && starts==1);
        if(k>=4&&k<=6)assert(received==2 && starts==2 && totalJpeg==2 && totalRaw==2 && parks==(k==6?0u:1u));
        if(k==5)assert(seenDisable);
        if(k==7)assert(seenMusic && totalJpeg==2 && totalRaw==2 && received==1);
        if(k==14)assert(received==1 && !parks && frames==2 && pans>230);
    }
    printf("PASS case=%u first=%u end=%u polls=%u rx=%u jpeg=%u rgb=%u PAN=%u writes=%u leases=%u parks=%u at=%u watch=%u state=%u rejected=%d\n",
        k,firstAt,ms,polls,received,totalJpeg,totalRaw,pans,writes,leases,parks,parkAt,watches,unsigned(owner.load()),int(invalid));
}
// Run.py imports the direct-writer branch of the real helper's Link::discover.
// Only the event names and the acquired resource are replaced by private handles.
struct FileHelper : Wire {
    HANDLE active;
    bool raised(const wchar_t* event) {
        assert(event==hold || event==running);
        return event==running && WaitForSingleObject(active,0)==WAIT_OBJECT_0;
    }
    int connect(bool needBulk) {
        assert(needBulk);
        file=CreateFileW(L"ownership.fixture",GENERIC_READ|GENERIC_WRITE,0,nullptr,OPEN_ALWAYS,FILE_ATTRIBUTE_NORMAL,nullptr);
        return file==INVALID_HANDLE_VALUE?6:0;
    }
    #include "Direct.inc"
};
int main(){
    setvbuf(stdout,nullptr,_IONBF,0);
    CoInitializeEx(nullptr,COINIT_MULTITHREADED);
    test(0,200,12000);test(1,5000,12000);test(2,30000,16000);test(3,13000,17000);
    for(unsigned i=4;i<=10;i++)test(i,200,12000);
    for(unsigned i=11;i<=13;i++)test(i,13000,17000);
    test(14,200,65000);test(15,14500,18000);
    test(2,60000,30000);
    for(unsigned k:{20u,21u,16u})test(k,60000,30000);
    test(17,200,19000);
    test(18,60000,30000);
    test(19,200,14000);
    test(22,200,19000); // Valid while on music, then invalid before any USB write.
    // Real kernel handles, private file + event surrogate, no device, no shared IPC.
    Wire ownerPort;
    FileHelper helper;
    HANDLE active=CreateEventW(nullptr,TRUE,TRUE,nullptr);
    auto claim=[](){return CreateFileW(L"ownership.fixture",GENERIC_READ|GENERIC_WRITE,
        0,nullptr,OPEN_ALWAYS,FILE_ATTRIBUTE_NORMAL,nullptr);};
    ownerPort.file=claim();
    helper.active=active;
    assert(helper.discover(true)==11 && helper.file==INVALID_HANDLE_VALUE);
    assert(active && ownerPort.file!=INVALID_HANDLE_VALUE && claim()==INVALID_HANDLE_VALUE);
    assert(GetLastError()==ERROR_SHARING_VIOLATION);
    LARGE_INTEGER begin{},end{},hz{};
    realTime(&begin);
    observed=&ownerPort;
    releaseWriter(ownerPort,active);
    observed=nullptr;
    realTime(&end);
    assert(ownerPort.file==INVALID_HANDLE_VALUE && WaitForSingleObject(active,0)==WAIT_TIMEOUT);
    assert(helper.discover(true)==0);
    assert(helper.file!=INVALID_HANDLE_VALUE && claim()==INVALID_HANDLE_VALUE);
    helper.close();CloseHandle(active);
    realHz(&hz);
    printf("PASS release=close-before-reset helper=exclusive surrogate=file+event kernel_us=%.3f physical_USB=UNTESTED\n",
            (end.QuadPart-begin.QuadPart)*1e6/hz.QuadPart);
    assert(DeleteFileW(L"ownership.fixture"));
    CoUninitialize();
}
