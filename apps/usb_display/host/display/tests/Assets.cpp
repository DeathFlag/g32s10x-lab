// Included only by Assets.py in a private directory. No production entry point.
#include "assets.hpp"
#include <winusb.h>
#include <hidsdi.h>
#include <bcrypt.h>
#include <cstdio>
#include <cassert>
extern "C" unsigned hub_sync_receive(const uint8_t*,uint32_t,uint32_t);
extern "C" void snapshot(unsigned,unsigned*);
using namespace hub;
static unsigned opens,clears,pans,expireAt,oldTicket,latePackets;
static unsigned first[9],second[9];
static Resources oldJob;
static Bytes delayed[3];
static BYTE ackBytes[7];
static unsigned pendingAcks, staleAcks, matchedAcks;
static bool header,body;
static BOOL txPipe(WINUSB_INTERFACE_HANDLE writer,UCHAR ep,PUCHAR p,ULONG n,PULONG sent,LPOVERLAPPED){
    assert(writer==WINUSB_INTERFACE_HANDLE(73)&&ep==1&&n>=2&&p[0]==175);
    *sent=n;
    if(p[1]!=0x70){
        if(p[1]==104||p[1]==105){assert(!header);header=true;}
        else if(p[1]==103){assert(header);body=true;}
        else if(p[1]==102){assert(header&&body);header=body=false;++pans;}
        else assert(p[1]==32); // no keys, no page changes
        return TRUE;
    }
    unsigned mask=hub_sync_receive(p,n,clk);
    assert(mask&64);
    if(p[2]==6)assert(!(p[36]&4));
    if(p[2]>=6&&p[2]<=8&&!expireAt)delayed[p[2]-6].assign(p,p+n);
    if(p[2]==10){
        ++clears;
        if(!expireAt){
            expireAt=clk;
            assert(loadAt && clk-loadAt>=12000 && clk-loadAt<=12200);
        }
    }
    BYTE b[7]={0,128,0x53,p[12],p[13],BYTE(mask),3};
    assert(!pendingAcks);
    pendingAcks=3;
    memcpy(ackBytes,b,7);
    return TRUE;
}
static BOOL ackRead(HANDLE,LPVOID p,DWORD n,LPDWORD got,LPOVERLAPPED){
    assert(n==7 && pendingAcks);
    memcpy(p,ackBytes,n);
    // Give the real Wire loop a previous token and a wrong-protocol ACK.
    // Both signal failure if accepted. Only the last reply is current.
    auto bytes=static_cast<BYTE*>(p);
    if(pendingAcks==3){bytes[3]^=1;bytes[5]=0;++staleAcks;}
    else if(pendingAcks==2){bytes[6]=2;bytes[5]=0;++staleAcks;}
    else ++matchedAcks;
    --pendingAcks;
    *got=n;
    return TRUE;
}
#define WinUsb_WritePipe txPipe
#define ReadFile ackRead
#include "ipc.hpp"
#undef ReadFile
#include "video.hpp"
static Message request;
static Reply reply;
static bool sentReply;
static BOOL memoryPeek(HANDLE,LPVOID,DWORD,LPDWORD,LPDWORD n,LPDWORD){*n=sizeof(request);return TRUE;}
static BOOL memoryRead(HANDLE,LPVOID p,DWORD n,LPDWORD got,LPOVERLAPPED){
    assert(n==sizeof(request));memcpy(p,&request,n);*got=n;return TRUE;
}
static BOOL memoryWrite(HANDLE,LPCVOID p,DWORD n,LPDWORD got,LPOVERLAPPED){
    assert(n==sizeof(reply));memcpy(&reply,p,n);*got=n;sentReply=true;return TRUE;
}
#define PeekNamedPipe memoryPeek
#define ReadFile memoryRead
#define WriteFile memoryWrite
#include "broker.hpp"
#undef ReadFile
#undef WriteFile
static Broker* bridge;
static Video* video;
static panel::Frame* frame;
static BOOL exchangePacket(HANDLE h,LPVOID msg,DWORD n,LPVOID out,DWORD m,LPDWORD got,LPOVERLAPPED){
    assert(h==HANDLE(42)&&n==sizeof(request)&&m==sizeof(reply));
    memcpy(&request,msg,n);
    if(request.op==5)bridge->seq=0;
    sentReply=false;
    bridge->step();
    assert(sentReply);
    memcpy(out,&reply,m);*got=m;return TRUE;
}
#define TransactNamedPipe exchangePacket
#include "transport.hpp"
namespace hub {
std::atomic<bool> quit=false;
std::atomic<int> status=1;
std::atomic<unsigned> mode=0,selectionRevision=0;
std::mutex selection;
wstring endpoint;
Assets *assets=new Assets;
std::ofstream diagnostics;
struct Spectrum{void select(unsigned s,unsigned,const wstring&){assert(!s);}bool read(Bytes&){abort();}};
unsigned lastVideo,lastNote,panAtExpiry;
bool replayed,verified;
void logSample(const char* label){
    unsigned o[9];snapshot(clk,o);
    printf("case=%d t_ms=%lu %s sid=%u gen=%u song=%u pos=%u flags=%u jpg=%u lines=%u jpeg_crc=%08x verse1_crc=%08x epoch=%u video=%u\n",
        scenario,clk-50000,label,o[0],o[1],o[2],o[3],o[4],o[5],o[6],o[7],o[8],assets->epoch.load(),pans);
}
void advance(DWORD ms){
    clk+=ms;
    if(clk-lastVideo>=1000){
        lastVideo=clk;
        frame->pixels[0]=clk;
        unsigned before=pans;
        video->submit(*frame,1);
        assert(pans==before+1);
    }
    unsigned o[9];snapshot(clk,o);
    if(!first[0]&&clk>=52000){
        assert(o[0]&&o[1]==1&&o[2]==123&&o[3]==2000&&o[5]>2048&&o[6]==3&&o[7]&&o[8]);
        memcpy(first,o,sizeof(o));
        oldTicket=assets->epoch;oldJob=assets->result;
        assert(!oldJob.jpg.empty()&&!oldJob.lrc.empty());
        logSample("A-confirmed");
    }
    if(expireAt&&!panAtExpiry){
        assert(first[0]&&!o[0]&&pans);panAtExpiry=pans;
        logSample("expired");
    }
    if(expireAt && (!o[0]||scenario!=25)){
        for(auto value:o)assert(!value);
        assert(assets->result.jpg.empty()&&assets->result.lrc.empty());
    }
    if(scenario==25&&clk>=69000){
        if(!second[0]){
            assert(o[0]&&o[0]!=first[0]&&o[1]==2&&o[2]==456&&o[5]>2048&&o[6]==4);
            assert(o[7]!=first[7]&&o[8]!=first[8]&&(o[4]&1));
            memcpy(second,o,sizeof(o));logSample("B-confirmed");
        }
        assert(o[7]==second[7]&&o[8]==second[8]&&o[2]==456);
        if(clk>=70200&&clk<71900)assert(!(o[4]&1));
        if(clk>=72200&&clk<73900)assert(!(o[4]&1)&&o[3]==8000);
        if(clk>=74500)assert((o[4]&1)&&o[3]>8000);
    }
    if(!replayed&&clk>=71000){
        replayed=true;
        assert(late&&expireAt&&oldTicket!=assets->epoch);
        assets->load(oldJob,0,oldTicket);
        assert(assets->result.t.gen==(scenario==25?2u:0u));
        for(auto& data:delayed){
            assert(!data.empty()&&!hub_sync_receive(data.data(),unsigned(data.size()),clk));++latePackets;
        }
        logSample("stale-A-rejected");
    }
    if(clk-lastNote>=(clk<76000?1000:5000)){lastNote=clk;logSample("sample");}
    if(clk>=132000){
        assert(expireAt&&replayed&&latePackets==3&&clk-expireAt>=65000&&pans>panAtExpiry+62);
        assert(!requests&&bridge->rejected==0);
        if(scenario==25)assert(opens==2&&second[0]&&paused&&sought&&resumed&&o[3]>64000);
        else assert(opens==1&&!o[0]);
        logSample("post65");verified=true;quit=true;
    }
}
#define Sleep advance
#include "worker.inc"
#undef Sleep
}
int main(int argc,char** argv){
    setvbuf(stdout,nullptr,_IONBF,0);
    _set_error_mode(_OUT_TO_STDERR);
    assert(argc==2);scenario=atoi(argv[1]);
    Gdiplus::GdiplusStartupInput input;
    ULONG_PTR token;
    assert(Gdiplus::GdiplusStartup(&token,&input,nullptr)==Gdiplus::Ok);
    winrt::init_apartment();
    Wire wire;
    wire.usb=WINUSB_INTERFACE_HANDLE(73);wire.packetSize=512;
    assets->online=false;
    auto image=std::make_unique<panel::Frame>();frame=image.get();
    frame->width=panel::W;frame->height=panel::H;
    Video sender(wire);video=&sender;
    Broker broker(wire);bridge=&broker;
    worker();
    assert(verified&&clears==opens);
    wire.usb=nullptr;
    assert(matchedAcks && !pendingAcks && staleAcks==2*matchedAcks);
    printf("MI_01 rejected=%u accepted=%u\n",staleAcks,matchedAcks);
    printf("PASS case=%d opens=%u clears=%u stale=%u video=%u->%u writers=1 keys=0 net=%u observed_ms=%lu\n",
        scenario,opens,clears,latePackets,panAtExpiry,pans,requests.load(),clk-expireAt);
    Gdiplus::GdiplusShutdown(token);
}
