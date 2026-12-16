#pragma once
#include "inventory.hpp"
#include <atomic>
#include <mutex>
#include <functional>
#include <memory>
#include <thread>
namespace hub {
struct Selection;
struct Controls {
    HANDLE idle,stop;
    std::shared_ptr<Selection> selected; // protected by guard
    HANDLE clockActive=CreateEventW(nullptr,TRUE,FALSE,L"Local\\TheHubClock6");
    ~Controls(){if(clockActive) CloseHandle(clockActive);}
    std::weak_ptr<Selection> retiring; // guarded, never retains the capture item
    std::weak_ptr<Selection> cleanupOwner; // separate from picker status
    std::mutex guard;
    State state;
    std::atomic<bool> rescan{true}, changed{}, refresh{true}, allowVideo{}, servicing{};
    std::atomic<unsigned> generation{};
    std::atomic<Bulk> bulk{};
    std::function<void(const char*,unsigned)> shareEvent;
    bool paused() const {return WaitForSingleObject(idle,0)==WAIT_OBJECT_0;}
    bool ended(DWORD ms=0)const{return WaitForSingleObject(stop,ms)==WAIT_OBJECT_0;}
    template<class F> void update(F f){
        std::lock_guard lock(guard);
        f(state);
        allowVideo=state.video() && state.bulk!=Bulk::missing && !servicing && !paused() && !ended();
    }
    State get(std::shared_ptr<Selection>* source=nullptr){
        std::lock_guard lock(guard);
        if(source)*source=selected;
        State s=state;
        if(s.bulk==Bulk::bound && bulk!=Bulk::unknown) s.bulk=bulk.load();
        return s;
    }
};
inline Time civil() {
    SYSTEMTIME local{};
    FILETIME encoded{};
    GetLocalTime(&local);
    SystemTimeToFileTime(&local,&encoded);
    return {GetTickCount64(), ((int64_t(encoded.dwHighDateTime)<<32)|encoded.dwLowDateTime)/10000000};
}
// Each shared HID collection handle has its own read queue. Never reuse the
// sender's Wire (or flush the music client's queue) to wait for a clock ACK.
struct ClockWorker : Link {
    Controls& ui;
    explicit ClockWorker(Controls& controls):ui(controls){}
    Physical board;

    HANDLE file=INVALID_HANDLE_VALUE, event=CreateEventW(nullptr,TRUE,FALSE,nullptr);
    Tick poll=0;
    unsigned epoch=0;
    void close(){
        if(file!=INVALID_HANDLE_VALUE) CloseHandle(file);
        file=INVALID_HANDLE_VALUE;
        if(ui.clockActive) ResetEvent(ui.clockActive);
        reset();
        ui.bulk=Bulk::unknown;
    }
    ~ClockWorker(){close();CloseHandle(event);}
    void open(){
        GUID id{};
        HidD_GetHidGuid(&id);
        auto path=pathFor(id,L"vid_a108&pid_ad13&mi_01");
        hid=Hid::unavailable;
        if(path.empty() || !event || !ui.clockActive) return;
        SetEvent(ui.clockActive);
        if(ui.paused()){ResetEvent(ui.clockActive);return;}
        file=CreateFileW(path.c_str(),GENERIC_READ|GENERIC_WRITE,FILE_SHARE_READ|FILE_SHARE_WRITE,
             nullptr,OPEN_EXISTING,FILE_FLAG_OVERLAPPED,nullptr);
        if(file==INVALID_HANDLE_VALUE){ResetEvent(ui.clockActive);return;}
        wchar_t serial[64]{};
        HIDD_ATTRIBUTES attr{sizeof(attr)};
        if(!HidD_GetAttributes(file,&attr) || attr.VendorID!=0xa108 || attr.ProductID!=0xad13 ||
           !HidD_GetSerialNumberString(file,serial,sizeof(serial)) || wcscmp(serial,L"ad100")){
            close();board.board=Board::wrong;return;
        }
        opened=GetTickCount64();
        hid=Hid::waiting;
    }
    bool io(Report& p,bool write,DWORD wait) {
        OVERLAPPED ov{};
        ov.hEvent=event;
        ResetEvent(event);
        DWORD n=0;
        bool success=(write?WriteFile(file,p.data(),7,&n,&ov):ReadFile(file,p.data(),7,&n,&ov))!=0;
        if(!success && GetLastError()==ERROR_IO_PENDING){
            if(WaitForSingleObject(event,wait)!=WAIT_OBJECT_0) CancelIoEx(file,&ov);
            success=GetOverlappedResult(file,&ov,&n,TRUE)!=0;
        }
        if(!success && GetLastError()!=ERROR_OPERATION_ABORTED){
            if(!write || GetLastError()==ERROR_DEVICE_NOT_CONNECTED){
                ui.allowVideo=false;
                ++ui.generation;
            }
        }
        return success && n==7;
    }
    void publish() {
        ui.update([&](State& s){
            s.board=board.board;
            s.hid=hid;
            s.bindings=board.all;
            s.bulk=board.board!=Board::present?Bulk::unknown:board.bound?Bulk::bound:Bulk::missing;
            s.paused=ui.paused();
            s.publishClock(clock,GetTickCount64());
        });
    }
    void loop(){
        while(!ui.ended()){
            bool pause=ui.paused();
            bool reset=epoch!=ui.generation || (pause && hid!=Hid::paused) || (!pause && hid==Hid::paused);
            if(reset){
                epoch=ui.generation;
                close();
                board={};
                poll=0;
                publish();
            }
            if(ui.rescan.exchange(false) || GetTickCount64()>=poll){
                auto found=physical();
                if(found.board!=Board::present || !found.hid) close();
                board=found;
                if(pause) hid=Hid::paused;
                else if(board.board==Board::present){
                    if(!board.hid) hid=Hid::unavailable;
                    else if(file==INVALID_HANDLE_VALUE) open();
                }
                poll=GetTickCount64()+1500;
                publish();
            }
            if(file==INVALID_HANDLE_VALUE){ui.ended(180);continue;}
            // Drain the current queue before a write. New arrivals while the
            // write is outstanding are checked on the next pass.
            bool drained=false;
            for(int i=0;i<48 && epoch==ui.generation && !ui.paused();++i){
                Report p{};
                if(!io(p,false,i?0:100)){drained=true;break;}
                if(epoch==ui.generation) receive(clock.session,GetTickCount64(),p);
            }
            if(epoch!=ui.generation || ui.paused() || ui.ended()) continue;
            auto t=civil();
            if(ready(t.ms)){
                if(drained){
                    ui.update([&](State& s){
                        s.consume(clock,t.ms);
                        s.publishClock(clock,t.ms);
                    });
                    // Sample again after the UI lock. Never reuse the civil
                    // second of the event that originally queued this write.
                    clock.tick(civil(),ui.changed.exchange(false),[&](Report p){
                        return !ui.paused() && epoch==ui.generation && !ui.ended() && io(p,true,250);
                    });
                }
            }else if(hid==Hid::waiting && t.ms-opened>4500){
                close();hid=Hid::unavailable;
            }
            publish();
        }
    }
};
} // namespace hub
