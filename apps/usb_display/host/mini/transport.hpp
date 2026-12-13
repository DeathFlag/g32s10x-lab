#pragma once
#include "source.hpp"
#include "../display/ipc.hpp"

namespace hub {
struct Link : Wire {
    HANDLE pipe=INVALID_HANDLE_VALUE;
    ~Link(){close();}
    void close(){
        if(pipe!=INVALID_HANDLE_VALUE)CloseHandle(pipe);
        pipe=INVALID_HANDLE_VALUE;
        Wire::close();
    }
    int discover(bool needBulk){
        close();
        if(raised(hold))return 3;
        if(!raised(running))return connect(needBulk);
        if(!needBulk)return 11;
        pipe=CreateFileW(address().c_str(),GENERIC_READ|GENERIC_WRITE,0,nullptr,OPEN_EXISTING,
            FILE_FLAG_OVERLAPPED|SECURITY_SQOS_PRESENT|SECURITY_IDENTIFICATION,nullptr);
        DWORD messages=PIPE_READMODE_MESSAGE;
        if(pipe==INVALID_HANDLE_VALUE||!peer(pipe,false)||!SetNamedPipeHandleState(pipe,&messages,nullptr,nullptr))return 6;
        if(BCryptGenRandom(nullptr,(PUCHAR)&sid,4,BCRYPT_USE_SYSTEM_PREFERRED_RNG)||!sid)return 9;
        return send(5,0,{})?0:10;
    }
    unsigned send(uint8_t op,uint32_t gen,const Bytes& body){
        if(pipe==INVALID_HANDLE_VALUE){
            if(op!=10&&(raised(running)||raised(hold))){Wire::send(10,gen,{});return 0;}
            return Wire::send(op,gen,body);
        }
        if(body.size()>sizeof(Message::body))return 0;
        Message m{sid,gen,++seq,op,ULONG(body.size())};
        if(!body.empty())memcpy(m.body,body.data(),body.size());
        Reply r{};OVERLAPPED ov{};ov.hEvent=signal;ResetEvent(signal);DWORD n=0;
        if(!TransactNamedPipe(pipe,&m,sizeof(m),&r,sizeof(r),&n,&ov)){
            if(GetLastError()!=ERROR_IO_PENDING)return 0;
            if(WaitForSingleObject(signal,1600)!=WAIT_OBJECT_0){
                CancelIoEx(pipe,&ov);GetOverlappedResult(pipe,&ov,&n,TRUE);return 0;
            }
            if(!GetOverlappedResult(pipe,&ov,&n,TRUE))return 0;
        }
        if(n!=sizeof(r)||r.session!=sid||r.gen!=gen||r.seq!=seq||!(r.mask&64)||
           (r.mps!=64&&r.mps!=512))return 0;
        packetSize=r.mps;tx+=20+m.len;rx+=7;
        if(op==7)art+=m.len-12;
        if(op==8)words+=m.len-12;
        return r.mask;
    }
    unsigned state(const Source& src,uint8_t mode,bool open){
        auto& t=src.track;
        string title=utf8(t.title),artist=utf8(t.artist),album=utf8(t.album);
        uint32_t now=GetTickCount();
        Bytes b;append(b,t.id);append(b,src.at(now));append(b,t.duration);append(b,now);
        b.insert(b.end(),{uint8_t(unsigned(src.playing)|(src.valid<<1)|((open&&pipe==INVALID_HANDLE_VALUE)<<2)),mode,
                          uint8_t(title.size()),uint8_t(artist.size()),uint8_t(album.size())});
        for(auto *s:{&title,&artist,&album})b.insert(b.end(),s->begin(),s->end());
        // v3 metadata padding is fixed at 64 for compatibility with 2.24.
        if((20+b.size())%64==0)b.push_back(0);
        return send(6,t.gen,b);
    }
};
}
