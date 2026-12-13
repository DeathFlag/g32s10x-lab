#include "transport.hpp"
#include "assets.hpp"
#include "audio.hpp"
#include <shellapi.h>
#include <condition_variable>

namespace hub {
constexpr wchar_t name[]=L"THE HUB · 音乐助手";
constexpr wchar_t instance[]=L"Local\\THE_HUB_Music_v3";
std::atomic<bool> quit=false;
std::atomic<int> status=1;
std::atomic<unsigned> mode=0,selectionRevision=0;
std::mutex selection;
wstring endpoint;
Assets *assets=new Assets;
std::ofstream diagnostics;
constexpr UINT trayMessage=WM_APP+10;
UINT taskbar=0;
NOTIFYICONDATAW tray{};
HWND window=nullptr;
void icon(HWND h){
    tray.cbSize=sizeof(tray);tray.hWnd=h;tray.uID=1;
    tray.uFlags=NIF_ICON|NIF_MESSAGE|NIF_TIP;
    tray.uCallbackMessage=trayMessage;
    tray.hIcon=LoadIconW(nullptr,IDI_APPLICATION);
    wcscpy_s(tray.szTip,name);
    Shell_NotifyIconW(NIM_ADD,&tray);
}
LRESULT CALLBACK handler(HWND h,UINT msg,WPARAM w,LPARAM l){
    if(msg==taskbar&&taskbar){icon(h);return 0;}
    if(msg==trayMessage&&(l==WM_RBUTTONUP||l==WM_LBUTTONUP)){
        HMENU m=CreatePopupMenu();
        int s=status.load();
        AppendMenuW(m,MF_GRAYED,0,s==0?(raised(running)?L"网易云音乐 · 副屏代发":L"网易云音乐 · 独立同步"):s==3?L"旧控制台正在使用设备":
                    s==12?L"网易云事件源失效 · 等待重新播放":s==6?L"投屏接口占用":
                    s==11?L"等待网易云播放":L"正在等待 THE HUB 2.25");
        AppendMenuW(m,MF_SEPARATOR,0,nullptr);
        auto option=[&](UINT cmd,bool on,const wchar_t *label){
            AppendMenuW(m,MF_STRING|(on?MF_CHECKED:MF_UNCHECKED),cmd,label);
        };
        option(1,mode==0,L"板载 USB 频谱");
        option(2,mode==2,L"仅网易云进程频谱");
        auto dev=outputs();
        wstring selected;
        {std::scoped_lock guard(selection);selected=endpoint;}
        for(size_t i=0;i<dev.size();i++)
            option(100+UINT(i),mode==1&&selected==dev[i].first,(L"输出频谱 · "+dev[i].second).c_str());
        AppendMenuW(m,MF_SEPARATOR,0,nullptr);
        option(4,assets->online,L"联网补充缺少的素材");
        option(5,false,L"刷新当前曲目素材");
        AppendMenuW(m,MF_GRAYED,0,raised(running)?L"在音乐页点「投屏」返回副屏":L"投屏请先返回板端首页");
        option(3,false,L"退出");
        POINT pt;GetCursorPos(&pt);SetForegroundWindow(h);
        int id=TrackPopupMenu(m,TPM_RETURNCMD|TPM_RIGHTBUTTON,pt.x,pt.y,0,h,nullptr);
        DestroyMenu(m);
        if(id==1)mode=0;
        if(id==2)mode=2;
        if(id>=100&&size_t(id-100)<dev.size()){
            std::scoped_lock guard(selection);endpoint=dev[id-100].first;mode=1;++selectionRevision;
        }
        if(id==4)assets->online=!assets->online;
        if(id==5)++assets->refresh;
        if(id==3)PostMessageW(h,WM_CLOSE,0,0);
        return 0;
    }
    if(msg==WM_CLOSE){quit=true;DestroyWindow(h);return 0;}
    if(msg==WM_DESTROY){Shell_NotifyIconW(NIM_DELETE,&tray);PostQuitMessage(0);return 0;}
    return DefWindowProcW(h,msg,w,l);
}

struct Transfer {
    Bytes data;
    uint32_t checksum=0,off=0;
    uint8_t op=0;
    void begin(uint8_t type,const Bytes& src){
        op=type;data=src;checksum=crc(data);off=0;
    }
    unsigned next(Link& link,uint32_t gen){
        uint32_t n=std::min(2048U,uint32_t(data.size())-off);
        // Keep a final short packet at either negotiated speed.
        if((32+n)%link.packetSize==0)--n;
        Bytes body;append(body,off);append(body,uint32_t(data.size()));append(body,checksum);
        body.insert(body.end(),data.begin()+off,data.begin()+off+n);
        unsigned ack=link.send(op,gen,body);
        off+=n;if(off==data.size())data.clear();
        return ack;
    }
};

void worker(){
    winrt::init_apartment();
    Source source;
    Link link;
    Spectrum audio;
    DWORD report=0,lastPoll=0,connectAt=0;
    unsigned autoGen=0,refresh=assets->refresh;
    bool reachable=true;
    auto trace=[&](bool force=false){
        DWORD now=GetTickCount();
        if(!diagnostics.is_open()||(!force&&now-report<500))return;
        report=now;
        diagnostics<<now<<","<<status<<","<<source.track.gen<<","<<source.track.id<<","
                   <<source.at(now)<<","<<source.playing<<","<<link.tx<<","<<link.rx<<","
                   <<link.art<<","<<link.words<<","<<mode<<","<<assets->jobs<<","<<requests<<","<<link.packetSize;
        std::scoped_lock guard(assets->lock);
        for(auto *v:{&assets->result.picture,&assets->result.words,&assets->result.meta})
            diagnostics<<","<<int(v->state)<<","<<v->failures;
        diagnostics<<std::endl;
    };
    while(!quit){
        source.poll();
        int err=link.discover(source.valid);
        if(err==11&&source.fault)err=12;
        if(err){
            status=err;trace(true);link.close();
            for(int i=0;i<12&&!quit;i++){
                Sleep(100);source.poll();
                if((err==11||err==12)&&source.valid)break;
            }
            continue;
        }
        // A USB handshake can span a load timeout or a track change.
        source.poll();lastPoll=GetTickCount();
        uint32_t gen=0,change=0,last=0,bands=0;
        unsigned ack=64,requestedMode=0,revision=0;
        bool asked=false,jpg=false,lrc=false,online=assets->online,restored=false;
        Transfer transfer;
        while(!quit&&ack){
            DWORD now=GetTickCount();
            if(!lastPoll||now-lastPoll>=80){source.poll();lastPoll=now;}
            auto &t=source.track;
            if(!source.valid||!t.gen){
                status=source.fault?12:11;
                link.send(10,gen,{});ack=0;trace(true);break;
            }
            unsigned selected=mode.load();
            if(gen!=t.gen||requestedMode!=selected||revision!=selectionRevision){
                std::scoped_lock guard(selection);
                revision=selectionRevision;audio.select(t.gen?selected:0,t.pid,endpoint);
            }
            if(gen!=t.gen){
                gen=t.gen;assets->clear();asked=jpg=lrc=false;transfer={};
            }
            if(online!=assets->online||refresh!=assets->refresh){
                refresh=assets->refresh;online=assets->online;assets->clear();
                asked=jpg=lrc=false;transfer={};
            }
            if(online&&now-connectAt>=2000){
                connectAt=now;bool up=connected();
                restored|=up&&!reachable;reachable=up;
            }
            bool dirty=change!=source.change||requestedMode!=selected;
            if(dirty||!last||now-last>=1100){
                ack=link.state(source,uint8_t(selected),!autoGen);
                if(!ack)break;
                autoGen=gen;last=now;change=source.change;requestedMode=selected;
                status=0;trace(dirty);
            }
            if(!(ack&4)&&!asked){
                asked=true;assets->request(t,ack,restored);restored=false;
            }
            {
                std::scoped_lock guard(assets->lock);
                auto& r=assets->result;
                if(r.t.gen==gen){
                    if((t.title.empty()&&!r.t.title.empty())||(!t.duration&&r.t.duration)||(t.cover.empty()&&!r.t.cover.empty())){
                        t=r.t;++source.change;continue;
                    }
                    if(transfer.data.empty()){
                        if(!lrc&&!r.lrc.empty()&&(!(ack&2)||(r.manual&&!(ack&8)))){
                            transfer.begin(8,r.lrc);lrc=true;
                        }else if(!jpg&&!r.jpg.empty()&&!(ack&1)){
                            transfer.begin(7,r.jpg);jpg=true;
                        }else if(r.done&&online&&t.id){
                            bool failed=r.picture.state==Outcome::network||r.words.state==Outcome::network||
                                        r.meta.state==Outcome::network;
                            if(r.due(now)||(restored&&failed))asked=false;
                            else restored=false;
                        }
                    }
                }
            }
            if(selected&&now-bands>=55){
                Bytes v;
                if(audio.read(v)){ack=link.send(9,gen,v);bands=now;if(!ack)break;}
            }
            if(!transfer.data.empty()){
                ack=transfer.next(link,gen);trace(transfer.data.empty());Sleep(2);
            }else {trace();Sleep(selected?17:40);}
        }
        audio.select(0,0,L"");
        if(quit&&ack)link.send(10,gen,{});
        link.close();assets->clear();
        if(!quit)Sleep(240);
    }
    winrt::uninit_apartment();
}
} // namespace hub

int WINAPI wWinMain(HINSTANCE module,HINSTANCE,PWSTR,int){
    using namespace hub;
    int n=0;auto args=CommandLineToArgvW(GetCommandLineW(),&n);
    if(n>1&&wstring(args[1])==L"--exit"){
        HWND h=FindWindowW(L"HubMusicSync3",name);
        if(h)PostMessageW(h,WM_CLOSE,0,0);
        return 0;
    }
    HANDLE guard=CreateMutexW(nullptr,TRUE,instance);
    if(!guard||GetLastError()==ERROR_ALREADY_EXISTS)return 0;
    winrt::init_apartment(winrt::apartment_type::single_threaded);
    for(int i=1;i<n;i++){
        wstring arg=args[i];
        if(arg==L"--diagnostics"&&i+1<n)diagnostics.open(fs::path(args[++i]),std::ios::app);
        if(arg==L"--app")mode=2;
        if(arg==L"--offline")assets->online=false;
        if(arg==L"--output"&&i+1<n){endpoint=args[++i];mode=1;}
    }
    LocalFree(args);
    Gdiplus::GdiplusStartupInput init;
    ULONG_PTR token;Gdiplus::GdiplusStartup(&token,&init,nullptr);
    WNDCLASSW cls{};cls.hInstance=module;cls.lpfnWndProc=handler;cls.lpszClassName=L"HubMusicSync3";
    RegisterClassW(&cls);taskbar=RegisterWindowMessageW(L"TaskbarCreated");
    window=CreateWindowW(cls.lpszClassName,name,0,0,0,0,0,nullptr,nullptr,module,nullptr);
    if(!window)return 1;
    icon(window);
    std::thread sync(worker);
    MSG m;
    while(GetMessageW(&m,nullptr,0,0)>0){TranslateMessage(&m);DispatchMessageW(&m);}
    quit=true;sync.join();
    // A slow request must never hold up tray exit. All process-local handles
    // and in-flight requests are reclaimed by Windows on termination.
    ExitProcess(0);
}
