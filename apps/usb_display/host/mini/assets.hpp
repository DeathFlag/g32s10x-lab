#pragma once
#include "source.hpp"
#include <gdiplus.h>
#include <shlwapi.h>
#include <winhttp.h>
#include <condition_variable>
#include <winrt/Windows.Networking.Connectivity.h>
#pragma comment(lib,"gdiplus")
#pragma comment(lib,"shlwapi")
#pragma comment(lib,"winhttp")

namespace hub {
inline Bytes fileBytes(const fs::path& p,size_t bound){
    std::ifstream f(p,std::ios::binary|std::ios::ate);
    if(!f||f.tellg()<=0||size_t(f.tellg())>bound)return {};
    Bytes data(size_t(f.tellg()));
    f.seekg(0);if(!f.read((char*)data.data(),data.size()))return {};
    return data;
}
inline Bytes jpeg(const Bytes& data){
    if(data.empty())return {};
    winrt::com_ptr<IStream> in,out;
    in.attach(SHCreateMemStream(data.data(),UINT(data.size())));
    if(!in||FAILED(CreateStreamOnHGlobal(nullptr,TRUE,out.put())))return {};
    Gdiplus::Bitmap src(in.get(),FALSE);
    UINT w=src.GetWidth(),h=src.GetHeight();
    if(!w||!h||uint64_t(w)*h>8000000)return {};
    Gdiplus::Bitmap target(256,256,PixelFormat24bppRGB);
    {
        Gdiplus::Graphics g(&target);
        g.SetInterpolationMode(Gdiplus::InterpolationModeHighQualityBicubic);
        int side=std::min(w,h);
        if(g.DrawImage(&src,Gdiplus::Rect(0,0,256,256),int(w-side)/2,int(h-side)/2,side,side,
                       Gdiplus::UnitPixel)!=Gdiplus::Ok)return {};
    }
    CLSID encoder={0x557cf401,0x1a04,0x11d3,{0x9a,0x73,0,0,0xf8,0x1e,0xf3,0x2e}};
    if(target.Save(out.get(),&encoder,nullptr)!=Gdiplus::Ok)return {};
    STATSTG st{};if(FAILED(out->Stat(&st,STATFLAG_NONAME))||st.cbSize.QuadPart>98304)return {};
    Bytes result(st.cbSize.LowPart);
    ULONG count=0;out->Seek({},STREAM_SEEK_SET,nullptr);
    if(FAILED(out->Read(result.data(),ULONG(result.size()),&count))||count!=result.size())return {};
    return result;
}

struct InternetHandle {
    HINTERNET h;
    ~InternetHandle(){if(h)WinHttpCloseHandle(h);}
};
enum class Outcome { pending, ready, absent, network, malformed, disabled, device, cache };
inline std::atomic<unsigned> requests{0};
inline thread_local Outcome failure=Outcome::network;
inline bool connected(){
    using namespace winrt::Windows::Networking::Connectivity;
    try{
        auto p=NetworkInformation::GetInternetConnectionProfile();
        return p&&p.GetNetworkConnectivityLevel()==NetworkConnectivityLevel::InternetAccess;
    }catch(...){return true;}
}
inline Bytes get(const wstring& host,const wstring& path,size_t limit){
    failure=Outcome::network;
    InternetHandle session{WinHttpOpen(L"Mozilla/5.0",WINHTTP_ACCESS_TYPE_NO_PROXY,nullptr,nullptr,0)};
    if(!session.h)return {};
    WinHttpSetTimeouts(session.h,1600,1800,2000,3200);
    InternetHandle conn{WinHttpConnect(session.h,host.c_str(),INTERNET_DEFAULT_HTTPS_PORT,0)};
    if(!conn.h)return {};
    InternetHandle req{WinHttpOpenRequest(conn.h,L"GET",path.c_str(),nullptr,L"https://music.163.com/",
                                         nullptr,WINHTTP_FLAG_SECURE|WINHTTP_FLAG_ESCAPE_DISABLE)};
    DWORD off=WINHTTP_DISABLE_COOKIES|WINHTTP_DISABLE_REDIRECTS|WINHTTP_DISABLE_AUTHENTICATION;
    if(!req.h||!WinHttpSetOption(req.h,WINHTTP_OPTION_DISABLE_FEATURE,&off,sizeof(off)))return {};
    ++requests;
    if(!WinHttpSendRequest(req.h,nullptr,0,nullptr,0,0,0)||!WinHttpReceiveResponse(req.h,nullptr))return {};
    DWORD status=0,count=sizeof(status);
    if(!WinHttpQueryHeaders(req.h,WINHTTP_QUERY_STATUS_CODE|WINHTTP_QUERY_FLAG_NUMBER,nullptr,&status,
                           &count,nullptr))return {};
    if(status!=200){
        if((status==404||status==410)&&host!=L"music.163.com")failure=Outcome::absent;
        return {};
    }
    Bytes data;uint8_t buf[16384];
    DWORD start=GetTickCount();
    while(GetTickCount()-start<6500&&WinHttpReadData(req.h,buf,sizeof(buf),&count)){
        if(!count){failure=Outcome::malformed;return data;}
        if(data.size()+count>limit){failure=Outcome::malformed;return {};}
        data.insert(data.end(),buf,buf+count);
    }
    return {};
}
inline JsonObject api(const wstring& path){
    auto b=get(L"music.163.com",path,1024*1024);
    if(b.empty())return nullptr;
    return JsonObject::Parse(to_hstring(std::string_view((char*)b.data(),b.size())));
}
inline Bytes cover(string url){
    failure=Outcome::malformed;
    auto start=url.find("://");
    if(start==string::npos)return {};
    url.erase(0,start+3);
    auto slash=url.find('/');
    if(slash==string::npos)return {};
    string host=url.substr(0,slash),path=url.substr(slash);
    if(host.size()!=16||host[0]!='p'||host[1]<'1'||host[1]>'9'||host.substr(2)!=".music.126.net"||
       path.size()>340||path.find_first_not_of("/abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789=_-.")!=string::npos)return {};
    return get(wstring(to_hstring(host)),wstring(to_hstring(path))+L"?imageView&thumbnail=256y256&type=jpg&quality=80",4194304);
}
struct ResourceState {
    Outcome state=Outcome::pending;
    unsigned failures=0;
    DWORD retry=0;
    void finish(Outcome value,DWORD now){
        state=value;
        if(value==Outcome::network||value==Outcome::malformed){
            // Six network attempts, two parse attempts. No periodic negative lookup.
            retry=now+(3000U<<std::min(failures,4U));++failures;
        }
    }
    bool due(DWORD now)const{
        return ((state==Outcome::network&&failures<6)||(state==Outcome::malformed&&failures<2))
            &&int32_t(now-retry)>=0;
    }
};
struct Resources {
    Track t;
    Bytes jpg,lrc;
    ResourceState picture,words,meta;
    bool done=false,manual=false;
    bool due(DWORD now)const{return done&&(picture.due(now)||words.due(now)||meta.due(now));}
    void retry(DWORD now,bool restored){
        for(auto *item:{&picture,&words,&meta}){
            if(restored&&item->state==Outcome::network)*item={};
            else if(item->due(now))item->state=Outcome::pending;
        }
    }
};
struct Assets {
    std::mutex lock;
    Resources result;
    std::atomic<unsigned> epoch{0},refresh{0},jobs{0};
    std::atomic<bool> online{true};
    std::condition_variable wake;
    Resources pending;
    unsigned nextMask=0;
    std::once_flag workers;
    void clear(){
        std::scoped_lock guard(lock);
        ++epoch;result={};pending={};
    }
    void request(const Track& track,unsigned have,bool restored=false){
        std::call_once(workers,[this]{
            for(int i=0;i<2;i++)std::thread([this]{
                winrt::init_apartment();
                for(;;){
                    std::unique_lock guard(lock);
                    wake.wait(guard,[this]{return pending.t.gen!=0;});
                    auto job=std::exchange(pending,{});
                    unsigned mask=nextMask,ticket=epoch;
                    guard.unlock();
                    load(std::move(job),mask,ticket);
                }
            }).detach();
        });
        std::scoped_lock guard(lock);
        if(result.t.gen!=track.gen)result={};
        result.retry(GetTickCount(),restored);
        result.t=track;result.done=false;
        ++epoch;++jobs;pending=result;nextMask=have;wake.notify_one();
    }
    void load(Resources r,unsigned have,unsigned ticket){
        auto& track=r.t;
        auto publish=[&](){
            std::scoped_lock guard(lock);
            if(epoch!=ticket)return false;
            result=r;return true;
        };
        auto run=[&](ResourceState& item,auto fetch){
            if(item.state!=Outcome::pending||epoch!=ticket)return;
            Outcome value=Outcome::malformed;
            try{value=fetch();}catch(...){}
            item.finish(value,GetTickCount());
        };
        auto cache=localDir()/L"G32_Console/music"/std::to_wstring(track.id);
        auto id=std::to_wstring(track.id);
        try{
            if(have&1)r.picture.state=Outcome::device;
            if(have&8)r.words.state=Outcome::device;
            if(track.local){
                auto path=track.file;path.replace_extension(L".lrc");
                if(localMedia(track.file))r.lrc=fileBytes(path,49152);
                if(!(have&1))r.jpg=jpeg(flac(track,true));
                r.words.state=r.lrc.empty()?Outcome::absent:Outcome::cache;
                if(!(have&1))r.picture.state=r.jpg.empty()?Outcome::absent:Outcome::cache;
                r.meta.state=Outcome::cache;
            }else if(track.id){
                if(r.words.state==Outcome::pending){
                    r.lrc=fileBytes(cache.wstring()+L".override.lrc",49152);
                    r.manual=!r.lrc.empty();
                    if(!r.manual&&!(have&2))r.lrc=fileBytes(cache.wstring()+L".lrc",49152);
                    if(!r.lrc.empty())r.words.state=Outcome::cache;
                    else if(have&2)r.words.state=Outcome::device;
                }
                if(r.picture.state==Outcome::pending){
                    r.jpg=jpeg(fileBytes(cache.wstring()+L".cover",4194304));
                    if(!r.jpg.empty())r.picture.state=Outcome::cache;
                }
                if(!publish())return;
                run(r.meta,[&]{
                    if(!track.title.empty()&&(!track.cover.empty()||r.picture.state!=Outcome::pending))
                        return Outcome::cache;
                    if(!online)return Outcome::disabled;
                    auto o=api(L"/api/song/detail/?id="+id+L"&ids=%5B"+id+L"%5D");
                    if(!o)return failure;
                    auto song=o.GetNamedArray(L"songs").GetObjectAt(0);
                    auto t=details(song);
                    if(t.id!=track.id)return Outcome::malformed;
                    if(!t.title.empty()){track.title=t.title;track.artist=t.artist;track.album=t.album;}
                    if(t.duration&&t.duration<=86400000)track.duration=t.duration;
                    if(!t.cover.empty())track.cover=t.cover;
                    if(track.cover.empty()&&r.picture.state==Outcome::pending){
                        if(!song.HasKey(L"album")||!song.GetNamedObject(L"album").HasKey(L"picUrl"))
                            return Outcome::malformed;
                        r.picture.state=Outcome::absent;
                    }
                    return Outcome::ready;
                });
                if(!publish())return;
                run(r.picture,[&]{
                    if(!online)return Outcome::disabled;
                    if(track.cover.empty())return r.meta.state;
                    r.jpg=jpeg(cover(track.cover));
                    return r.jpg.empty()?failure:Outcome::ready;
                });
                if(!publish())return;
                run(r.words,[&]{
                    if(!online)return Outcome::disabled;
                    auto o=api(L"/api/song/lyric?id="+id+L"&lv=-1&kv=-1&tv=-1");
                    if(!o)return failure;
                    if(o.HasKey(L"code")&&field(o,L"code")!="200")return Outcome::network;
                    if(o.GetNamedBoolean(L"nolyric",false)||o.GetNamedBoolean(L"uncollected",false))
                        return Outcome::absent;
                    auto data=o.GetNamedObject(L"lrc");
                    string text=to_string(data.GetNamedString(L"lyric"));
                    if(text.find_first_not_of(" \t\r\n")==string::npos)return Outcome::absent;
                    if(text.size()>49152||text.find('\0')!=string::npos)return Outcome::malformed;
                    r.lrc.assign(text.begin(),text.end());return Outcome::ready;
                });
            }
        }catch(...){
            for(auto *item:{&r.picture,&r.words,&r.meta})
                if(item->state==Outcome::pending)item->finish(Outcome::malformed,GetTickCount());
        }
        r.done=true;publish();
    }
};
}
