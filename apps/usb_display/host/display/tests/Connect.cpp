// Standalone simulated target. Do not include the live adapter, tray or sender.
#ifdef NDEBUG
#error Assertions are mandatory
#endif
#define NOMINMAX
#include "view.hpp"
#include <gdiplus.h>
#include <cassert>
#include <cstdio>
#include <filesystem>
#include <vector>
#include <fstream>
#pragma comment(lib,"gdiplus")
using namespace hub;
using namespace std::string_literals;
static unsigned total;
static std::string utf8(const wstring& s){
    int n=WideCharToMultiByte(CP_UTF8,0,s.c_str(),-1,nullptr,0,nullptr,nullptr);
    std::string r(n,0);
    WideCharToMultiByte(CP_UTF8,0,s.c_str(),-1,r.data(),n,nullptr,nullptr);
    r.pop_back();return r;
}
static const Report v3{0,128,72,69,3,71,50}, autoMode{0,128,72,68,1,71,50};
static Report ack(unsigned sec){return {0,128,72,65,(unsigned char)sec,71,50};}
static State basic(){
    State s{};
    s.board=Board::present;s.hid=Hid::ready;s.bindings=true;s.bulk=Bulk::bound;
    s.package=Package::absent;s.login=Startup::off;s.adapter=Adapter::absent;
    s.paths=0;
    return s;
}
static Proof positive(){return {true,true,true,true,true,true,true,true,true,true,true,true};}
struct Fake {
    State s=basic();
    int rc=0,uac=0,device=0,deploys=0,active=1,stopped=0,unregistered=0,cleaned=0;
    bool held=false,before=true,after=true,wrongNode=false,stopOK=true,external=false,copyOK=true;
    Fake(){s.package=positive().verdict();s.publisher=L"示例发布者（模拟）";}
    bool lock(){return !held;}
    State inspect(){return s;}
    bool verify(){return before;}
    int authorize(bool removing){
        ++uac;
        if(rc==1223) return rc;
        if(!after) return 13;
        ++device;
        if(external) s.login=Startup::foreign;
        if(rc==3010) s.adapter=Adapter::restart;
        if(rc==21) s.adapter=Adapter::pending;
        if(!rc && !wrongNode) s.adapter=removing?Adapter::absent:Adapter::ready;
        if(removing && !rc) return 0x43000000;
        if(removing && rc==21) return 0x45000000|rc;
        if(removing && rc==3010) return 0x44000000|rc;
        return rc;
    }
    bool deploy(){++deploys;return s.deployed=copyOK;}
    bool handoff(){assert(active==1 && s.deployed);--active;++active;return true;}
    bool stop(){++stopped;if(stopOK) active=0;return stopOK;}
    bool unregister(Startup expected){
        if(expected!=s.login || s.login==Startup::foreign) return false;
        if(s.login==Startup::on){++unregistered;s.login=Startup::off;}
        return true;
    }
    bool clean(){
        assert(!active && s.login==Startup::off);++cleaned;
        s.deployed=false;return true;
    }
};
static wstring describe(const State& s){
    return std::to_wstring(int(s.board))+L"/"+std::to_wstring(int(s.hid))+L"/"+
        std::to_wstring(int(s.clock))+L"/"+std::to_wstring(int(s.package))+L"/"+
        std::to_wstring(int(s.adapter))+L"/"+std::to_wstring(int(s.login))+L"/"+std::to_wstring(s.deployed);
}
static void record(const char* input,State initial,State s,int rc=0,int writes=0,Fake* f=nullptr,const char* retry="none"){
    s.result=f?rc:s.result;
    wstring text=wstring(usbText(s))+L" | "+timeText(s)+L" | "+adapterText(s,s.written?L"桌面帧已写入 USB":s.first?L"收到首帧，写入中":s.paths==0?L"等待系统启用":L"等待首帧")+L" | "+feedback(s);
    printf("PASS %03u initial=%s input=%s visible=%s calls(HID/UAC/device/deploy/stop/RunDelete/clean)=%d/%d/%d/%d/%d/%d/%d rc=%d end=%s retry=%s\n",
        ++total,utf8(describe(initial)).c_str(),input,utf8(text).c_str(),writes,f?f->uac:0,f?f->device:0,f?f->deploys:0,
        f?f->stopped:0,f?f->unregistered:0,f?f->cleaned:0,rc,utf8(describe(s)).c_str(),retry);
}
static int step(const char* name,Fake& f,Action a,int expected,bool confirm=true){
    auto start=f.s;
    int rc=operate(f,a,confirm);
    assert(rc==expected && f.active<=1);
    record(name,start,f.s,rc,0,&f,confirm?"explicit-only":"skipped");
    return rc;
}
static void render(const wchar_t* file,View v,double scale){
    const int width=int(std::lround(pageW*scale)),height=int(std::lround(pageH*scale));
    BITMAPINFO info{};
    info.bmiHeader={sizeof(BITMAPINFOHEADER),width,-height,1,32,BI_RGB};
    void* bits=nullptr;
    HDC dc=CreateCompatibleDC(nullptr);
    HBITMAP bmp=CreateDIBSection(dc,&info,DIB_RGB_COLORS,&bits,nullptr,0);
    assert(bmp && bits);
    auto old=SelectObject(dc,bmp);
    Canvas c{dc,scale};
    for(int i=Install;i<End;i++){
        auto a=v.item(i);
        auto r=c.rect(a.box);
        assert(r.left>=0 && r.top>=0 && r.right<=width && r.bottom<=height);
        for(int j=i+1;j<End;j++){
            RECT intersection{};
            auto b=c.rect(v.item(j).box);
            assert(!IntersectRect(&intersection,&r,&b));
        }
    }
    c.paint(v);GdiFlush();SelectObject(dc,old);
    {
        Gdiplus::Bitmap out(bmp,nullptr);
        CLSID png{0x557cf406,0x1a04,0x11d3,{0x9a,0x73,0,0,0xf8,0x1e,0xf3,0x2e}};
        assert(out.Save(file,&png)==Gdiplus::Ok);
    }
    DeleteObject(bmp);DeleteDC(dc);
    printf("render %s %dx%d GDI DIB only\n",utf8(file).c_str(),width,height);
}
static void protocol(){
    assert((encode(33365)==Report{0,162,1,9,16,5,229}));
    assert((encode(0)==Report{0,162,1,0,0,0,249}));
    assert((encode(86399)==Report{0,162,1,23,59,59,238}));
    printf("ID0 00 A2 01 09 10 05 E5 -> 80 48 41 05 47 32 / 00:00:00 F9 / 23:59:59 EE\n");
    for(auto now:{33365,0,86399,59}){
        Link l;std::vector<Report> writes;
        auto write=[&](Report p){writes.push_back(p);return true;};
        l.receive(0,1,v3);assert(l.ready(10));
        l.clock.tick({10,now},false,write);
        assert(l.clock.state==Sync::pending && writes.size()==1 && writes[0]==encode(now));
        auto good=ack(now%60);
        for(int j=0;j<7;j++){
            auto bad=good;bad[j]^=1;
            l.receive(0,50,bad);
            assert(l.clock.state==Sync::pending);
        }
        assert(l.receive(0,70,{0,128,83,4,2,64,3})==Channel::music);
        assert(!l.clock.ack(0,9,good) && !l.clock.ack(1,90,good));
        l.receive(0,300,good);
        assert(l.clock.state==Sync::ok && !l.clock.ack(0,301,good));
        l.clock.tick({1020,now+1},false,write);
        assert(writes.size()==1);
        State s=basic();s.clock=l.clock.state;
        record(now==59?"minute-boundary":now==86399?"midnight":now?"09:16:05-bad-fields-music-duplicate":"00:00:00",basic(),s,0,1);
    }
    for(bool writeOK:{false,true}){
        Clock sync;int n=0;
        for(unsigned i=0;i<=60000;i+=100)
            sync.tick({i,33365+i/100},false,[&](Report){++n;return writeOK;});
        assert(n==3 && sync.attempt==3 && sync.state==(writeOK?Sync::failed:Sync::writeError));
        State s=basic();s.clock=sync.state;
        record(writeOK?"timeout-0-2000-7000ms":"write-failure",basic(),s,0,n,nullptr,"halted-at-three");
        sync.request(61000);
        sync.tick({61000,33426},false,[&](Report p){++n;return p[5]==6;});
        assert(sync.ack(0,61100,ack(6)) && n==4);
        auto prior=s;s.clock=sync.state;record("manual-retry",prior,s,0,n,nullptr,"ACK+100ms");
    }
    for(int k=0;k<6;k++){
        Clock clock;int n=0;
        auto send=[&](Report){++n;return true;};
        clock.tick({100,7199},false,send);
        assert(clock.ack(0,101,ack(59)));
        int local[]={7200,7300,3600,10801,7201,86400+7200};
        Tick mono[]={1100,101100,1100,2100,2100,86401100};
        clock.tick({mono[k],local[k]},k==3||k==4,send);
        assert(n==2 && clock.ack(0,mono[k]+10,ack(local[k]%60)));
        clock.tick({mono[k]+11,local[k]},false,send);
        assert(n==2);
        auto s=basic();s.clock=clock.state;
        const char* names[]={"02:00","missed-due","rollback","timezone","resume","next-day"};
        record(names[k],basic(),s,0,n,nullptr,"once");
    }
    Clock clock;int n=0;
    auto send=[&](Report){++n;return true;};
    clock.tick({0,5},false,send);
    assert(!clock.ack(0,900,ack(5)));
    clock.disconnect();clock.tick({980,5},false,send);
    assert(n==1 && !clock.ack(0,990,ack(5)) && !clock.ack(1,995,ack(5)));
    clock.tick({1000,6},false,send);
    assert(n==2 && !clock.ack(0,1010,ack(6)) && clock.ack(1,1030,ack(6)));
    for(unsigned i=1;i<=8;i++){
        clock.disconnect();
        clock.tick({1000+i*1000,6+i},false,send);
        assert(clock.ack(i+1,1000+i*1000+50,ack(i+6)));
    }
    auto s=basic();s.clock=clock.state;
    record("detach-late-same-second-9-reopens",basic(),s,0,n,nullptr,"30ms/50ms");
}
static void discovery(){
    for(int i=0;i<14;i++){
        State s=basic();
        bool attached=i!=0,legacy=i==5,manual=i==6;
        if(!attached) s.board=Board::absent;
        if(i==1) s.board=Board::wrong;
        if(i==2) s.board=Board::multiple;
        if(i==3) s.paused=true;
        if(i==4) s.hid=Hid::unavailable;
        if(i==7) s.bulk=Bulk::missing;
        if(i==8 || i==9) s.bulk=Bulk::busy;
        if(i>=10) s.adapter=Adapter::ready;
        if(i==12) s.adapter=Adapter::unknown;
        Link l;int calls=0;
        if(s.board==Board::present && !s.paused && i!=4){
            auto p=v3;
            if(legacy) p[4]=0x83;
            if(i==13) p[4]=2;
            l.receive(l.clock.session,5,p);
            if(!manual) l.receive(l.clock.session,10,autoMode);
            if(l.ready(110)) l.clock.tick({110,33365},false,[&](Report packet){
                ++calls;assert(packet==encode(33365));return true;
            });
            l.receive(l.clock.session,140,ack(5));s.clock=l.clock.state;
            s.hid=l.hid;
        }else if(s.paused) s.hid=Hid::paused;
        else if(i!=4) s.hid=Hid::unknown;
        assert(calls==int(i>=6 && i!=13));
        assert((s.clock==Sync::ok)==bool(calls));
        assert(s.video()==(i==10 || i==11));
        assert(!s.eligible(Action::install));
        const char* inputs[]={"no-board/VDD/ToDesk","wrong-serial","two-boards","pause","HID-unavailable",
            "console-0x83","non-AUTO","missing-MI00","busy-MI00","music-direct","music-shared",
            "driver-ready","driver-blocked","wrong-protocol"};
        record(inputs[i],{},s,0,calls);
    }
    for(int i=0;i<4;i++){
        auto s=basic();
        if(i==1) s.package=Package::lab;
        if(i==2) s.package=Package::incomplete;
        if(i==3) s.board=Board::absent;
        Fake f;f.s=s;
        step(i==0?"bare-EXE":i==1?"unsigned-Lab":i==2?"incomplete":"waiting",f,Action::install,20);
        assert(!f.uac && !f.device);
    }
    assert(wakeExisting(true,false) && !wakeExisting(true,true) && !wakeExisting(false,false));
    assert(changeStartup(Startup::off,Startup::off,true) && changeStartup(Startup::on,Startup::on,false));
    assert(!changeStartup(Startup::on,Startup::foreign,false) && !changeStartup(Startup::off,Startup::foreign,true));
    auto s=basic();auto before=s;s.login=Startup::on;
    record("double-click-wake/login-quiet/opt-in",before,s);
    before=s;s.login=Startup::off;
    record("opt-out",before,s);
    before=s;s.login=Startup::foreign;
    View v{s,L""};assert(!v.item(Login).enabled);
    record("external-Run",before,s);
    auto empty=basic();empty.board=Board::absent;empty.hid=Hid::unknown;
    render(L"waiting.png",{empty,L""},1);
    s=basic();s.clock=Sync::ok;s.tries=1;
    record("hotplug-while-running",empty,s,0,1);
    render(L"basic.png",{s,L""},1);
    render(L"small.png",{s,L""},0.81);
    {
        State sharing=s;sharing.mirrorName=L"THE HUB · Synthetic 71B";sharing.extensionHeld=true;
        View active{sharing,L"镜像已写入 USB · 面板待确认"};
        assert(active.item(MirrorSelect).enabled && active.item(MirrorStop).enabled && !active.item(Install).enabled);
        assert(summary(sharing,L"").find(sharing.mirrorName)==wstring::npos);
        render(L"mirror.png",active,1);
        render(L"mirror-small.png",active,.81);
        render(L"mirror-dpi.png",active,1.5);
    }
    s.package=Package::trusted;s.publisher=L"示例发布者（模拟）";
    View ready{s,L""};assert(ready.item(Install).enabled);
    render(L"offer.png",ready,1.5);
    s.adapter=Adapter::ready;s.deployed=true;s.paths=1;s.first=true;s.written=true;s.bulk=Bulk::opened;
    render(L"details.png",{s,L"桌面帧已写入 USB",true,true},1.25);
    s.package=Package::untrusted;s.result=3010;s.adapter=Adapter::restart;s.written=s.first=false;
    render(L"restart.png",{s,L""},1);
}
static void fixture(){
    namespace fs=std::filesystem;
    auto path=fs::current_path()/L"独立 启动";
    fs::create_directory(path);
    auto fake=[&](fs::path p){
        fs::create_directories(p.parent_path());
        std::ofstream(p)<<"inert fixture";
    };
    fake(path/L"HubDisplay.exe");
    assert(discover(path)==Package::absent);
    fake(path/L"Display-Lab"/L"Driver"/L"hubidd.cat");
    fake(path/L"Signed.json");
    assert(discover(path)==Package::lab);
    fake(path/L"Official"/L"Signed.json");
    assert(discover(path)==Package::incomplete);
    for(auto& file:members(path/L"Official")) fake(file);
    assert(discover(path)==Package::checking);
    Fake f;f.s.package=discover(path);
    step("Unicode-path-self-asserted-signature",f,Action::install,20);
    assert(!f.uac);
    assert(!fs::exists(path/L"Run"));
    WindowState ui;
    assert(!ui.visible && !ui.exiting);
    ui.apply(UiCommand::open);assert(ui.visible);
    ui.apply(UiCommand::hide);assert(!ui.visible && !ui.exiting);
    auto s=basic();
    record("login-hidden-open-close-to-tray",{},s);
    ui.apply(UiCommand::open);ui.apply(UiCommand::pause);assert(ui.paused);
    auto old=s;s.paused=ui.paused;s.hid=Hid::paused;
    assert(!s.video() && !(View{s,L""}.item(Adjust).enabled));
    record("tray-to-console",old,s);
    ui.apply(UiCommand::resume);assert(!ui.paused);
    old=s;s=basic();record("tray-resume",old,s);
    ui.apply(UiCommand::quit);assert(!ui.visible && ui.exiting);
    record("explicit-exit",s,{});
    WindowState fresh;
    fresh.apply(UiCommand::open);
    assert(fresh.visible && !fresh.paused && !fresh.exiting);
    record("reopen-after-quit",{},basic());
    Link link;
    link.receive(0,10,v3);link.receive(0,11,autoMode);
    assert(link.ready(12) && link.hid==Hid::ready);
    link.clock.tick({12,5},false,[](Report){return true;});
    assert(!link.ready(3511) && !link.clock.ack(0,3512,ack(5)) && link.hid==Hid::waiting);
    old=s;s.hid=link.hid;record("protocol-expired",old,s,0,1);
    s.adapter=Adapter::ready;s.hid=Hid::ready;
    for(int stage=0;stage<4;stage++){
        old=s;
        s.paths=stage?1:0;s.first=stage>=2;s.written=stage==3;
        auto detail=summary(s,L"等待首帧");
        assert(detail.find(L"面板画面待核实")!=wstring::npos);
        assert((detail.find(L"已写")!=wstring::npos)==s.written);
        assert((detail.find(L"已收")!=wstring::npos)==s.first);
        assert((detail.find(L"路径 · 1")!=wstring::npos)==(s.paths==1));
        const char* phase[]={"foreign-virtual-only","path-only","first-buffer","USB-complete"};
        record(phase[stage],old,s);
    }
}
static void install(){
    const char* faults[]={"architecture","missing-file","redirect","no-release-policy","chain-offline","wrong-project",
        "test-catalog","INF-not-member","DLL-not-member","wrong-helper","wrong-version","mixed-files"};
    bool Proof::* flags[]={&Proof::platform,&Proof::complete,&Proof::safePaths,&Proof::release,&Proof::chain,
        &Proof::project,&Proof::catalog,&Proof::inf,&Proof::dll,&Proof::helper,&Proof::versions,&Proof::hashes};
    for(int i=0;i<12;i++){
        Fake f;auto p=positive();p.*flags[i]=false;f.s.package=p.verdict();
        step(faults[i],f,Action::install,20);assert(!f.uac && !f.device);
    }
    for(int i=0;i<10;i++){
        Fake f;auto& s=f.s;
        if(i==0) s.bindings=false;
        if(i==1) s.board=Board::wrong;
        if(i==2) s.adapter=Adapter::conflict;
        if(i==3) s.adapter=Adapter::orphan;
        if(i==4) s.adapter=Adapter::unknown;
        if(i==5) s.login=Startup::foreign;
        if(i==6) s.localConflict=true;
        if(i==7) s.bulk=Bulk::busy;
        if(i==8) s.skipped=true;
        if(i==9) s.paused=true;
        const char* names[]={"unknown-binding","wrong-board","old-version","stale-OEM","unknown-root","foreign-run",
            "file-conflict","busy","basic-only","paused"};
        step(names[i],f,Action::install,20);assert(!f.uac && !f.device);
    }
    Fake f;
    step("skip",f,Action::install,1223,false);assert(!f.uac);
    f.held=true;step("mutex",f,Action::install,170);f.held=false;
    f.before=false;step("swap-before-UAC",f,Action::install,13);assert(!f.uac);
    f.before=true;f.after=false;step("swap-after-UAC",f,Action::install,13);assert(f.uac==1 && !f.device);
    f=Fake{};f.rc=1223;step("cancel",f,Action::install,1223);assert(!f.device && !f.stopped);
    f=Fake{};f.rc=1;step("failed",f,Action::install,1);assert(!f.deploys);
    f=Fake{};f.wrongNode=true;step("exit0-node-not-ready",f,Action::install,21);assert(!f.deploys);
    f=Fake{};f.rc=3010;step("restart",f,Action::install,3010);
    step("same-boot",f,Action::install,20);assert(f.uac==1 && !f.deploys);
    f.s.adapter=Adapter::ready;step("new-boot-user-only",f,Action::repair,0);assert(f.uac==1 && f.deploys==1);
    f=Fake{};f.copyOK=false;step("file-lock",f,Action::install,22);f.copyOK=true;
    step("recover-copy",f,Action::repair,0);assert(f.uac==1);
    f=Fake{};step("confirmed",f,Action::install,0);
    assert(f.uac==1 && f.device==1 && f.deploys==1 && f.s.login==Startup::off && !f.s.written && f.active==1);
    step("already-ready",f,Action::install,20);step("no-repair-needed",f,Action::repair,20);
    assert(f.uac==1);
    f.s.paused=true;f.s.login=Startup::on;f.rc=1223;
    step("remove-cancel",f,Action::remove,1223);
    assert(f.active==1 && !f.stopped && f.s.paused && f.s.login==Startup::on);
    f.rc=21;f.stopOK=false;step("partial-stop-timeout",f,Action::remove,21);
    assert(f.unregistered==1 && !f.cleaned && f.s.deployed);
    f.rc=0;f.stopOK=true;step("finish-retry",f,Action::remove,0);
    assert(f.cleaned==1 && !f.s.deployed);
    f.s.paused=false;f.active=1;step("reinstall",f,Action::install,0);
    f.s.login=Startup::on;f.external=true;step("changed-during-remove",f,Action::remove,22);
    assert(f.s.login==Startup::foreign && f.s.deployed);
    f=Fake{};f.s.adapter=Adapter::broken;step("repair-interrupted",f,Action::repair,0);
    f.stopOK=false;f.s.login=Startup::on;f.rc=3010;
    step("remove-reboot-and-timeout",f,Action::remove,3010);
    assert(f.unregistered==1 && f.s.deployed && !f.cleaned);
}
#include "Maintenance.inc"
#include "Results.inc"
#include "Timing.inc"
#include "Overlap.inc"
#include "Music.inc"
#include "Exit.inc"
#include "Late.inc"
#include "Startup.inc"
#include "Layout.inc"
int wmain(int argc,wchar_t** argv){
    if(argc>1){assert(argc==4 && !wcscmp(argv[1],L"--layout"));return layout(argv[2],argv[3]);}
    ULONG_PTR token{};
    Gdiplus::GdiplusStartupInput params;
    assert(Gdiplus::GdiplusStartup(&token,&params,nullptr)==Gdiplus::Ok);
    printf("SIMULATED initial/end=board/hid/clock/package/adapter/login/deployed (enum order in onboarding.hpp)\n");
    protocol();discovery();fixture();install();transactions();removalCases();timing();overlapCases();musicCases();exitCases();lateCases();startupCases();
    Gdiplus::GdiplusShutdown(token);
    printf("PASS isolated scenarios=%u real-adapters=not-linked\n",total);
}
