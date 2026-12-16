// Exercise the release sender with a one-slot deterministic producer and packet sink.
#ifdef NDEBUG
#error Assertions required
#endif
#define NOMINMAX
#include "wire.hpp"
#include <cassert>
#include <cstdio>
#include <functional>
#include <thread>
static std::vector<hub::Bytes> packets;
static unsigned pans;
static bool reject,late;
static std::function<void()> revoke;
static std::thread delayedIo;
static std::vector<double> times;
static double origin;
static BOOL sink(WINUSB_INTERFACE_HANDLE h,UCHAR ep,PUCHAR p,ULONG n,PULONG count,LPOVERLAPPED ov);
#define WinUsb_WritePipe sink
static BOOL mockResult(WINUSB_INTERFACE_HANDLE h,LPOVERLAPPED ov,PULONG count,BOOL wait){
    assert(!h && !wait && WaitForSingleObject(ov->hEvent,0)==WAIT_OBJECT_0);
    *count=ULONG(packets.back().size());return TRUE;
}
#define WinUsb_GetOverlappedResult mockResult
#include "display.cpp"
#undef WinUsb_WritePipe
static BOOL sink(WINUSB_INTERFACE_HANDLE h,UCHAR ep,PUCHAR p,ULONG n,PULONG count,LPOVERLAPPED ov){
    assert(!h && ep==1 && n>=2 && *p==175);
    if(reject && pans){SetLastError(ERROR_WRITE_FAULT);return FALSE;}
    packets.emplace_back(p,p+n);times.push_back(seconds()-origin);
    if(p[1]==102)++pans;
    if(late && pans==1 && p[1]==103){
        late=false;revoke();
        delayedIo=std::thread([ov]{Sleep(48);SetEvent(ov->hEvent);});
        SetLastError(ERROR_IO_PENDING);return FALSE;
    }
    *count=n;return TRUE;
}
static std::shared_ptr<Snapshot> chart(int id){
    auto data=std::make_shared<Snapshot>();
    data->stamp=id;data->width=W;data->height=H;
    data->pixels.assign(N,id==101?0xd52b28:0x0b8edb);
    for(unsigned y=0;y<H;++y)for(unsigned x=0;x<W;++x){
        auto& pixel=data->pixels[y*W+x];
        if((x<50 || x>W-50) && (y<50 || y>H-50))
            pixel=0x010101*unsigned((x<50?24:64)+(y<50?64:128)+(id==101?0:20));
        if(y>250 && y<280 && x>=100 && x<260)
            pixel=(id&(1<<((x-100)/20)))?0xffffff:0;
    }
    return data;
}
struct Source:MirrorSource {
    int id;
    Source(Target pick,Wire& wire,int serial):MirrorSource(pick,wire.rotation),id(serial){}
    void begin(){if(id)slot->publish(target,chart(id));}
};
struct Helper {
    unsigned session=1,opens=1,accepted=1,rejected=0,generation=2;
    void step(){}
};
static void exercise(const char* name,int id,int count,int fault,unsigned mps){
    packets.clear();times.clear();pans=0;reject=fault==4;late=fault==5;
    Wire wire;wire.automatic=true;wire.packetSize=mps;
    Video video(wire);Helper broker;
    auto pick=std::make_shared<Selection>();
    Source src(pick,wire,id);
    bool own=true;
    origin=seconds();
    revoke=[&]{pick->cancel(EndReason::denied);};
    auto result=sendMirror(src,wire,video,broker,[&]{
        if(fault==5 && pans==1 && src.slot->number==1){
            auto copy=chart(id);copy->pixels[1000]^=0xffffff;++copy->stamp;src.slot->publish(pick,copy);
        }
        if(seconds()-origin>10)throw E_FAIL;
        if(!id || fault==5 || int(video.jpegs+video.raw)<count || !pans)return false;
        if(fault==1)pick->cancel(EndReason::locked);
        if(fault==2)revoke();
        if(fault==3)own=false;
        if(fault==6)wire.busy=true;
        if(fault==7)pick->cancel(EndReason::closed);
        if(fault==8)wire.music=true;
        return true;
    },[&]{return own && !wire.busy;},[](auto...){});
    if(delayedIo.joinable())delayedIo.join();
    src.slot->publish(pick,chart(202));assert(!src.fetch() && !src.slot->latest);
    double elapsed=seconds()-origin;
    assert((fault==4)==video.failed);
    printf("scenario=%s serial=%d mps=%u end=%d ms=%.1f seq=%lu writes=%zu PAN=%u jpeg=%llu rgb=%llu error=%d late=discarded\n",
           name,id,mps,int(result),1000*elapsed,video.seq,packets.size(),pans,video.jpegs,video.raw,video.failed);
    if(!id){
        assert(packets.empty() && !pans && result==EndReason::timeout && elapsed>=8 && elapsed<8.31);return;
    }
    assert(pans && packets.at(6)[1]==104 && packets.at(6)[2]==3 && packets.at(6)[6]==1);
    bool cleaned=packets.back()==Bytes({175,32,4,86});
    assert(cleaned==(fault!=3 && fault!=4 && fault!=6));
    if(cleaned){
        assert(!video.base && video.repaint && packets[packets.size()-6]==Bytes({175,32,31,2}));
        for(int i=0;i<5;++i)assert(packets[packets.size()-5+i][2]==i);
    }
    for(const auto& p:packets)assert(p[1]!=32 || p[2]<5 || p[2]==31);
    if(fault==5)assert(!late && pans==1 && !video.failed && result==EndReason::denied);
    if(fault==4)assert(video.failed);
    std::ofstream out(std::string(name)+".wire",std::ios::binary);
    for(size_t i=0;i<packets.size();++i){
        unsigned len=unsigned(packets[i].size()),us=unsigned(times[i]*1e6);
        out.write((char*)&us,4);out.write((char*)&len,4);out.write((char*)packets[i].data(),len);
    }
    assert(out.good());
}
int main(){
    _set_error_mode(_OUT_TO_STDERR);setvbuf(stdout,nullptr,_IONBF,0);
    check(RoInitialize(RO_INIT_MULTITHREADED));assert(!IsUserAnAdmin());
    State s{};s.adapter=hub::Adapter::absent;s.board=Board::present;s.hid=Hid::ready;s.bulk=Bulk::bound;
    assert(!s.video());s.mirrorName=L"Test";assert(s.video());
    for(auto b:{Board::wrong,Board::absent,Board::multiple}){auto v=s;v.board=b;assert(!v.video());}
    auto v=s;v.hid=Hid::manual;assert(!v.video());v=s;v.paused=true;assert(!v.video());
    v=s;v.bulk=Bulk::missing;assert(!v.video());v=s;v.working=true;assert(!v.video());
    v=s;v.heldAfterRemoval=true;assert(!v.video());
    for(unsigned rot=0;rot<4;++rot){
        auto f=std::make_unique<Frame>();auto a=chart(101);fit(*a,*f,rot);
        assert(f->width==((rot&1)?H:W));
        if(rot&1)assert(f->pixels[0]==0 && f->pixels[f->width-1]==0);
        else assert(f->pixels[0]==a->pixels[0] && f->pixels[N-1]==a->pixels[N-1]);
        printf("fit rotation=%u size=%lux%lu centre=%06lx sides=%06lx/%06lx\n",rot,f->width,f->height,f->pixels[f->width*(f->height/2)+f->width/2],f->pixels[0],f->pixels[N-1]);
    }
    auto target=std::make_shared<Selection>();FrameSlot slot;
    auto a=chart(101);slot.publish(target,a);slot.publish(target,chart(202));slot.publish(target,a);
    assert(slot.number==2 && slot.dropped==1 && slot.latest->stamp==202);
    puts("PASS gates, one waiting frame, stale timestamp ignored");
    exercise("A",101,1,0,512);exercise("B",202,1,0,64);
    exercise("AR",101,2,0,64);exercise("BR",202,2,0,512);
    exercise("lock",101,1,1,512);exercise("revoke",101,1,2,64);
    exercise("handoff",101,1,3,512);exercise("failed",101,1,4,512);
    exercise("late",101,2,5,512);exercise("busy",101,1,6,64);
    exercise("closed",101,1,7,512);exercise("music",101,1,8,512);
    exercise("exit",101,1,0,64);exercise("pause",101,1,0,512);exercise("no-first",0,1,0,64);
    puts("PASS production sender with synthetic inputs");
}
