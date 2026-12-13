#pragma once
#define NOMINMAX
#include <windows.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Data.Json.h>
#include <algorithm>
#include <atomic>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>
#include <mutex>
#include <thread>
#include <array>
#include <cmath>
#include <memory>
#include <utility>

namespace hub {
namespace fs=std::filesystem;
using Bytes=std::vector<uint8_t>;
using std::string;
using std::wstring;
using namespace winrt::Windows::Data::Json;
using winrt::to_string;
using winrt::to_hstring;
inline fs::path localDir(){
    wchar_t path[MAX_PATH]={};
    GetEnvironmentVariableW(L"LOCALAPPDATA",path,MAX_PATH);
    return path;
}
inline uint32_t little(const uint8_t *p){
    uint32_t n;memcpy(&n,p,4);return n;
}
inline string utf8(string s){
    if(s.size()>140){
        size_t n=140;
        while(n&&(uint8_t(s[n])&192)==128)--n;
        s.resize(n);
    }
    for(auto &c:s)if(uint8_t(c)<32)c=' ';
    return s;
}
struct Track {
    string key,title,artist,album,cover;
    fs::path file;
    uint32_t id=0,duration=0,pid=0,gen=0;
    bool local=false;
};
inline uint32_t decimal(const string& s){
    if(s.empty()||s.size()>10||s.find_first_not_of("0123456789")!=string::npos)return 0;
    auto n=strtoull(s.c_str(),nullptr,10);
    return n>0&&n<UINT32_MAX?uint32_t(n):0;
}
inline string field(JsonObject const& o,const wchar_t *name){
    if(!o.HasKey(name))return {};
    auto v=o.GetNamedValue(name);
    if(v.ValueType()==JsonValueType::Number)return to_string(v.Stringify());
    return v.ValueType()==JsonValueType::String?to_string(v.GetString()):"";
}
inline Track details(JsonObject o){
    if(o.HasKey(L"track"))o=o.GetNamedObject(L"track");
    Track t;
    t.key=field(o,L"id");t.id=decimal(t.key);
    t.duration=decimal(field(o,L"duration"));t.title=field(o,L"name");
    if(o.HasKey(L"artists")){
        for(auto const& a:o.GetNamedArray(L"artists")){
            if(!t.artist.empty())t.artist+=" / ";
            t.artist+=field(a.GetObject(),L"name");
        }
    }
    if(o.HasKey(L"album")){
        auto a=o.GetNamedObject(L"album");
        t.album=field(a,L"name");t.cover=field(a,L"picUrl");
    }
    return t;
}

// Only metadata blocks of the file confirmed by the current local load.
// No directory search, UNC path, playlist database or audio-frame read.
inline bool localMedia(const fs::path& file){
    auto path=file.wstring();
    if(path.size()<7||path.substr(1,2)!=L":\\"||!iswalpha(path[0])||
       path.find(L':',2)!=wstring::npos||GetDriveTypeW(path.substr(0,3).c_str())!=DRIVE_FIXED)return false;
    for(auto ext:{L".flac",L".mp3",L".wav",L".m4a",L".ogg",L".aac",L".ape",L".wma"})
        if(!_wcsicmp(file.extension().c_str(),ext))return true;
    return false;
}
inline Bytes flac(Track& t,bool wantPicture){
    if(!localMedia(t.file)||_wcsicmp(t.file.extension().c_str(),L".flac"))return {};
    std::ifstream f(t.file,std::ios::binary);
    char magic[4];if(!f.read(magic,4)||memcmp(magic,"fLaC",4))return {};
    unsigned budget=8<<20;
    for(int i=0;i<64;i++){
        uint8_t h[4];if(!f.read((char*)h,4))break;
        unsigned n=(h[1]<<16)|(h[2]<<8)|h[3],kind=h[0]&127;
        if(n>budget)break;
        budget-=n;
        if((kind==0&&n==34)||(kind==4&&n<262144)||(wantPicture&&kind==6&&n<=4194304)){
            Bytes b(n);
            if(!n||!f.read((char*)b.data(),n))break;
            if(kind==0){
                uint64_t packed=0;
                for(int j=10;j<18;j++)packed=(packed<<8)|b[j];
                uint32_t rate=uint32_t(packed>>44);
                if(rate)t.duration=uint32_t((packed&0xfffffffffULL)*1000/rate);
            }else if(kind==4&&n>=8){
                size_t off=little(b.data())+4ULL;
                if(off+4>n)continue;
                unsigned count=little(&b[off]);off+=4;
                while(count--&&off+4<=n){
                    unsigned len=little(&b[off]);off+=4;
                    if(len>n-off)break;
                    string s((char*)b.data()+off,len);off+=len;
                    if(!_strnicmp(s.c_str(),"TITLE=",6))t.title=s.substr(6);
                    if(!_strnicmp(s.c_str(),"ARTIST=",7))t.artist=s.substr(7);
                    if(!_strnicmp(s.c_str(),"ALBUM=",6))t.album=s.substr(6);
                }
            }else if(kind==6&&n>=32){
                size_t pos=4;
                for(int j=0;j<2&&pos+4<=n;j++)pos+=4ULL+_byteswap_ulong(little(&b[pos]));
                if(pos+20<=n&&_byteswap_ulong(little(&b[pos+16]))==n-pos-20)
                    return Bytes(b.begin()+pos+20,b.end());
            }
        }else f.seekg(n,std::ios::cur);
        if(h[0]&128)break;
    }
    return {};
}

// Elog substitution and event names from the MIT adapter (see NOTICE).
class Source {
    fs::path log=localDir()/L"NetEase/CloudMusic/cloudmusic.elog";
    uint64_t offset=0,identity=0;
    string carry,instance;
    bool skip=false,pending=false;
    uint32_t pendingPosition=0,pendingSince=0,latest=0,bufferAt=0;
    bool buffering=false,resume=false,haveTick=false;
    std::array<string,8> retired{};
    unsigned cursor=0;
    void retire(){
        if(!instance.empty())retired[cursor++%retired.size()]=instance;
        instance.clear();
    }
    void cancel(){
        pending=false;loaded={};pendingPosition=0;
    }
    void invalidate(){
        if(valid){position=at(GetTickCount());++change;}
        valid=playing=buffering=false;fault=true;
    }
    void expire(uint32_t now){
        if(pending&&now-pendingSince>=12000){cancel();invalidate();retire();}
        if(!valid)return;
        // A silent pause is normal. Only advancing clocks have an expected end.
        if((buffering&&now-bufferAt>=120000)||
           (playing&&now-anchor>=
            (track.duration?track.duration-std::min(position,track.duration)+2200U:86400000U)))
            invalidate();
    }
    Track candidate,loaded;
    uint32_t acceptedPid=0,lastCheck=0,birth=0;
    bool alive(uint32_t pid,uint32_t at){
        if(pid!=acceptedPid||GetTickCount()-lastCheck>=1000){
            acceptedPid=0;
            HANDLE h=OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION,FALSE,pid);
            if(!h)return false;
            wchar_t path[2048];DWORD n=2048;
            FILETIME created{},ended{},k{},u{},now{};
            if(QueryFullProcessImageNameW(h,0,path,&n)&&!_wcsicmp(fs::path(path).filename().c_str(),L"cloudmusic.exe")&&
               GetProcessTimes(h,&created,&ended,&k,&u)){
                GetSystemTimeAsFileTime(&now);
                auto stamp=[](FILETIME v){return (uint64_t(v.dwHighDateTime)<<32)|v.dwLowDateTime;};
                lastCheck=GetTickCount();birth=lastCheck-uint32_t((stamp(now)-stamp(created))/10000);
                acceptedPid=pid;
            }
            CloseHandle(h);
        }
        return pid&&pid==acceptedPid&&int32_t(at-birth)>=-1000;
    }
    void clear(){
        ended();cancel();candidate={};
    }
    void ended(){
        // Completion of the outgoing instance may follow a new load.
        retire();track={};playing=valid=buffering=false;position=0;++change;
    }
    void event(const string& s){
        auto mark=s.find("【playing】,");
        if(mark==string::npos&&s.find("exitApp")==string::npos)return;
        unsigned pid=0,tick=0;
        if(sscanf_s(s.c_str(),"[%u:%*u:%*u/%*u:%u:",&pid,&tick)!=2||
           GetTickCount()-tick>24*3600000U||!alive(pid,tick))return;
        if(haveTick&&int32_t(tick-latest)<0)return;
        latest=tick;haveTick=true;
        expire(tick);
        if(mark==string::npos){if(pid==track.pid||pid==loaded.pid)clear();return;}
        auto value=[&](){
            auto first=s.find('{',mark),last=s.rfind('}');
            return JsonObject::Parse(to_hstring(s.substr(first,last-first+1)));
        };
        if(s.find("\"checkPlayPrivilege\"",mark)!=string::npos||
           s.find("\"playOneTrackInPlayingList\"",mark)!=string::npos){
            auto t=details(value());
            if(t.id){candidate=std::move(t);candidate.pid=pid;}
        }else if(s.find("\"native播放资源load完成，开始播放\"",mark)!=string::npos){
            auto o=value();
            string key=field(o,L"songId");
            bool file=field(o,L"type")=="0"&&o.HasKey(L"path");
            if(key.empty()||key.size()>256){cancel();invalidate();return;}
            loaded={};pending=true;pendingPosition=0;pendingSince=tick;
            if(!file&&decimal(key)){
                if(candidate.pid==pid&&key==candidate.key)loaded=candidate;
                else if(track.pid==pid&&key==track.key)loaded=track;
                loaded.id=decimal(key);
                uint32_t len=decimal(field(o,L"songDuration"));if(len)loaded.duration=len;
            }else if(file){
                loaded.file=wstring(to_hstring(field(o,L"path")));
                loaded.local=true;
            }
            loaded.key=key;loaded.pid=pid;
        }else if(auto i=s.find("\"native播放state\",",mark);i!=string::npos){
            auto v=s.find(',',i);
            if(v+4>=s.size()||s[v+3]!='"'||s.find('"',v+4)==string::npos){invalidate();return;}
            int state=s[v+1]-'0';
            auto token=s.substr(v+4,s.find('"',v+4)-(v+4));
            if(token.empty()||token.size()>512||std::find(retired.begin(),retired.end(),token)!=retired.end())return;
            bool next=pending&&loaded.pid==pid&&token!=instance&&token.starts_with(loaded.key+"_");
            if(next&&(state==0||state==3)){cancel();return;}
            if(next&&state==1){
                pending=false;
                if(!loaded.id&&!loaded.local){clear();return;}
                retire();instance=token;track=loaded;track.gen=++generation;
                fault=buffering=false;
                position=pendingPosition;anchor=tick;valid=playing=true;++change;
            }else if(track.pid==pid&&instance==token){
                if(state==0||state==3){ended();return;}
                if(state!=1&&state!=2){invalidate();return;}
                if(state==1)cancel();
                if(!valid&&state==2)return;
                position=at(tick);
                if(!valid&&track.duration&&position>=track.duration)return;
                anchor=tick;playing=state==1;valid=true;buffering=fault=false;++change;
            }
        }else if(track.pid==pid||(pending&&loaded.pid==pid)){
            if(valid&&!instance.empty()&&pid==track.pid&&!pending){
                if(s.find("\"PlayerBuffering\",\""+instance+"\"",mark)!=string::npos){
                    if(!buffering){resume=playing;position=at(tick);anchor=bufferAt=tick;
                        playing=false;buffering=true;++change;}
                    return;
                }
                if(buffering&&s.find("\"PlayerBufferingEnd\",\""+instance+"\"",mark)!=string::npos){
                    playing=resume;buffering=false;anchor=tick;++change;return;
                }
            }
            if(auto seek=s.find("\"setPlayingPosition\",",mark);seek!=string::npos){
                char *end=nullptr;
                auto start=s.c_str()+s.find(',',seek)+1;
                double ms=strtod(start,&end)*1000.;
                if(end!=start&&ms>=0&&ms<=86400000){
                    // NetEase restores the position between load and state=1.
                    // Do not advance this anchor while the decoder is starting.
                    if(pending&&loaded.pid==pid){pendingPosition=uint32_t(ms+.5);return;}
                    // A seek carries no instance. It must never restore lost identity.
                    if(pending||!valid||instance.empty()||pid!=track.pid)return;
                    if(track.duration&&ms>track.duration+1000.)return;
                    position=uint32_t(ms+.5);anchor=tick;++change;
                }
            }else if(track.pid==pid&&!instance.empty()&&s.find(instance+"native播放结束")!=string::npos)ended();
        }
    }
    uint32_t generation=0,parsed=0;
public:
    Track track;
    uint32_t change=0,position=0,anchor=0;
    bool playing=false,valid=false,fault=false;
    uint32_t at(uint32_t tick)const{
        uint32_t p=position+(playing&&valid?std::max(0,int32_t(tick-anchor)):0);
        return track.duration?std::min(p,track.duration):p;
    }
    void poll(){
        HANDLE h=CreateFileW(log.c_str(),GENERIC_READ,FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,
                             nullptr,OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL,nullptr);
        if(h==INVALID_HANDLE_VALUE){if(track.pid||pending)clear();fault=true;offset=identity=0;return;}
        BY_HANDLE_FILE_INFORMATION st{};
        if(!GetFileInformationByHandle(h,&st)){CloseHandle(h);clear();fault=true;return;}
        uint64_t id=(uint64_t(st.nFileIndexHigh)<<32)|st.nFileIndexLow;
        uint64_t end=(uint64_t(st.nFileSizeHigh)<<32)|st.nFileSizeLow;
        if(id!=identity||end<offset||end-offset>8388608){
            if(identity)fault=true;clear();identity=id;offset=end>8388608?end-8388608:0;skip=offset!=0;carry.clear();
        }
        LARGE_INTEGER start{};start.QuadPart=offset;
        if(offset<end&&SetFilePointerEx(h,start,nullptr,FILE_BEGIN)){
            std::array<uint8_t,32768> bytes;
            DWORD n;
            while(offset<end&&ReadFile(h,bytes.data(),DWORD(std::min<uint64_t>(end-offset,bytes.size())),&n,nullptr)&&n){
                offset+=n;
                for(DWORD i=0;i<n;++i){
                    unsigned b=bytes[i];
                    char c=char((((b>>4)^((b+8)&15))*16+(b>>6)*4+(~(b>>4)&3))&255);
                    if(c=='\n'){
                        if(!skip)try{event(carry);}catch(...){
                            if(carry.find("native播放资源load")!=string::npos){cancel();invalidate();}
                        }
                        carry.clear();skip=false;
                    }else if(carry.size()>=524288)skip=true;
                    else if(!skip)carry+=c;
                }
            }
        }
        CloseHandle(h);
        if(offset<end){clear();fault=true;return;}
        if((track.pid&&!alive(track.pid,GetTickCount()))||
           (pending&&!alive(loaded.pid,GetTickCount()))){clear();fault=false;}
        if(track.gen&&track.gen!=parsed){
            parsed=track.gen;
            if(track.local&&localMedia(track.file)){
                flac(track,false);
                if(track.title.empty())track.title=to_string(track.file.stem().wstring());
            }
            if(track.duration>86400000)track.duration=0;
        }
        expire(GetTickCount());
    }
};
}
