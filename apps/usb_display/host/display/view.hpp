#pragma once
#include "onboarding.hpp"
#include <windows.h>
#include <cmath>
#pragma comment(lib,"gdi32")
namespace hub {
constexpr int pageW=568,pageH=796;
enum Button { Install=10, Remove, Skip, Retry, Adjust, Detail, Copy, Login, Pause, Quit, MusicStart, MusicStop, MusicLogin, MirrorSelect, MirrorStop, Help, Guide, End };
struct Box {int x,y,w,h;};
struct Item {Box box; wstring name; bool enabled=true, visible=true;};
struct View {
    State s;
    wstring sender;
    bool details=false, resident=false, trayAvailable=true;
    bool chooseMusic(int id,State& current) const {
        auto command=musicAction(id);
        if(command==MusicCommand::none || current.quitting) return false;
        if(current.music.id==s.music.id && current.music.login==s.music.login && !current.working){
            if(!current.music.queue(command)) return false;
            current.musicFailure=current.quitTimedOut=false;
            return true;
        }
        current.music.late=MusicCommand::none;
        current.music.notice=MusicNotice::changed;
        return false;
    }
    const wchar_t* musicMessage() const {
        if(s.quitDeadline) return L"正在核实音乐操作，完成后退出连接中心。";
        if(s.quitTimedOut) return L"已取消退出。音乐操作尚未确认，请等待结果。";
        const auto& m=s.music;
        if(m.late==MusicCommand::enable || m.late==MusicCommand::disable){
            if(m.login==Startup::unknown || m.login==Startup::foreign)
                return L"音乐自启状态未知，请核对原目录和登录项归属。";
            if(m.notice==MusicNotice::login) return loginFailureTip;
            if(m.notice==MusicNotice::changed) return L"登录项或助手已变化，请核对原目录和当前设置。";
            if(m.notice==MusicNotice::none)
                return m.login==Startup::on?L"音乐助手登录自启已开启。":L"音乐助手登录自启已关闭。";
        }
        if(m.late==MusicCommand::start && m.notice==MusicNotice::none && m.status==Music::running && m.id)
            return L"音乐助手已启动。";
        return musicTip(m);
    }
    int nextButton(int id,bool back) const {
        for(int n=Install;n<End;++n){
            id+=back?-1:1;
            if(id>=End) id=Install;
            if(id<Install) id=End-1;
            auto b=item(id);
            if(b.visible && b.enabled) return id;
        }
        return 0;
    }
    MusicCommand musicAction(int id) const {
        if(!item(id).enabled) return MusicCommand::none;
        if(id==MusicStart) return MusicCommand::start;
        if(id==MusicStop) return MusicCommand::stop;
        if(id==MusicLogin) return s.music.login==Startup::on?MusicCommand::disable:MusicCommand::enable;
        return MusicCommand::none;
    }
    Action maintenance(int id) const {
        if(!item(id).enabled) return Action::none;
        if(id==Remove) return Action::remove;
        if(id!=Install) return Action::none;
        return s.adapter==Adapter::absent?Action::install:Action::repair;
    }
    Item item(int id) const {
        bool free=!s.working && !s.quitting;
        bool service=free && s.music.job==MusicCommand::none;
        bool repair=s.adapter==Adapter::broken || s.adapter==Adapter::ready;
        if(manualOnly ? id==Install || id==Remove || id==Skip : id==Help || id==Guide)
            return {{},L"",false,false};
        switch(id){
        case Help:return {{28,387,254,40},L"连接检测 / 安装帮助",free && !s.picking};
        case Guide:return {{294,387,246,40},L"打开本地指南",free && !s.picking};
        case Install:return {{28,387,184,40},resident?L"返回原包维护":repair?L"修复副屏":L"一键安装副屏",
            resident ? service && s.trusted() : service && s.eligible(repair?Action::repair:Action::install)};
        case Remove:return {{224,387,114,40},s.adapter==Adapter::absent && s.package==Package::trusted?L"核查并卸载":L"卸载",service && !resident && s.eligible(Action::remove)};
        case Skip:return {{350,387,190,40},L"继续基础模式",free && !s.skipped && !s.mirroring() && s.adapter!=Adapter::ready};
        case MusicStart:return {{44,524,137,33},L"启动音乐助手",free && s.music.can(MusicCommand::start)};
        case MusicStop:return {{190,524,137,33},L"停止音乐助手",free && s.music.can(MusicCommand::stop)};
        case MusicLogin:return {{338,524,190,33},s.music.login==Startup::foreign?L"音乐自启由外部管理":L"音乐助手登录时启动",
            free && (s.music.can(MusicCommand::enable) || s.music.can(MusicCommand::disable))};
        case MirrorSelect:return {{28,679,160,36},s.mirroring()?L"切换来源":L"选择窗口或屏幕",
            !s.picking && s.mirrorReady()};
        case MirrorStop:return {{198,679,110,36},L"停止共享",s.mirroring() || s.picking};
        case Retry:return {{28,581,118,34},L"重新检测",free};
        case Adjust:return {{427,140,96,32},s.cooldown?L"稍后重试":L"立即校时",s.adjustable(),!details};
        case Detail:return {{158,581,111,34},details?L"收起详情":L"诊断详情"};
        case Copy:return {{281,581,130,34},L"复制脱敏摘要"};
        case Login:return {{28,625,262,32},s.login==Startup::foreign?L"登录自启由外部管理":L"连接中心登录时启动",
            free && (s.login==Startup::off || s.login==Startup::on)};
        case Pause:return {{304,625,140,32},s.paused?L"恢复连接":L"暂停并交接",free};
        default:return {{456,625,84,32},s.quitting?L"处理中":L"退出",free};
        }
    }
};
struct Canvas {
    HDC dc;
    double scale;
    static constexpr COLORREF paper=RGB(242,246,248),ink=RGB(27,44,60),muted=RGB(76,96,110),
        teal=RGB(0,105,96),white=RGB(255,255,255);
    int px(int v)const{return int(std::lround(scale*v));}
    RECT rect(Box b)const{return {px(b.x),px(b.y),px(b.x+b.w),px(b.y+b.h)};}
    void fill(Box b,COLORREF color,int curve=0) const{
        auto r=rect(b);
        auto brush=CreateSolidBrush(color);
        auto old=SelectObject(dc,brush);
        auto pen=SelectObject(dc,GetStockObject(NULL_PEN));
        RoundRect(dc,r.left,r.top,r.right,r.bottom,px(curve),px(curve));
        SelectObject(dc,old);SelectObject(dc,pen);DeleteObject(brush);
    }
    void text(Box box,const wstring& v,int size,COLORREF color,bool bold=false,UINT mode=DT_LEFT)const{
        auto r=rect(box);
        HFONT f=CreateFontW(-px(size),0,0,0,bold?FW_SEMIBOLD:FW_NORMAL,FALSE,FALSE,FALSE,
            DEFAULT_CHARSET,OUT_DEFAULT_PRECIS,CLIP_DEFAULT_PRECIS,ANTIALIASED_QUALITY,0,L"Microsoft YaHei UI");
        auto old=SelectObject(dc,f);
        SetTextColor(dc,color);SetBkMode(dc,TRANSPARENT);
        DrawTextW(dc,v.c_str(),-1,&r,mode|DT_SINGLELINE|DT_VCENTER|DT_NOPREFIX|DT_END_ELLIPSIS);
        SelectObject(dc,old);DeleteObject(f);
    }
    void button(int id,const View& v,bool focus=false,bool pressed=false)const{
        auto a=v.item(id);
        if(!a.visible) return;
        auto b=a.box;
        bool primary=(id==Install || id==Help || id==MirrorSelect) && a.enabled;
        bool checkbox=id==Login || id==MusicLogin;
        if(checkbox){
            auto login=id==Login?v.s.login:v.s.music.login;
            fill({b.x,b.y+6,20,20},login==Startup::on?teal:RGB(200,214,219),5);
            if(login==Startup::on) text({b.x,b.y+4,20,24},L"✓",16,white,true,DT_CENTER);
            b.x+=29;b.w-=29;
        }else fill(b,pressed?RGB(159,211,204):primary?teal:a.enabled?RGB(214,233,232):RGB(228,233,237),11);
        text(b,a.name,15,!a.enabled?RGB(105,120,131):primary && !pressed?white:ink,
             primary,checkbox?DT_LEFT:DT_CENTER);
        if(focus){auto r=rect(a.box);InflateRect(&r,-3,-3);DrawFocusRect(dc,&r);}
    }
    void paint(const View& v)const{
        const auto& s=v.s;
        fill({0,0,pageW,pageH},paper);
        fill({28,24,7,29},teal,5);
        text({48,16,314,42},L"THE HUB  /  连接中心  " HUB_DISPLAY_TEXT,19,ink,true);
        wstring currentMode=s.working?L"正在处理":s.paused?L"已暂停":s.mirroring()?L"镜像模式":!manualOnly && s.adapter==Adapter::ready && !s.skipped && !s.extensionHeld?
            L"副屏模式":L"基础模式";
        text({360,20,180,35},v.trayAvailable?currentMode:currentMode+L" · 托盘不可用",
             v.trayAvailable?16:14,teal,true,DT_RIGHT);
        fill({28,72,512,170},white,18);
        if(v.details){
            auto info=summary(s,v.sender.c_str());
            size_t a=0;
            for(int y=78;y<229;y+=22){
                auto end=info.find(L"\r\n",a);
                text({44,y,480,22},info.substr(a,end-a),14,ink);
                if(end==wstring::npos) break;
                a=end+2;
            }
        }else{
            for(int i=0;i<3;i++){
                int y=72+i*56;
                if(i) fill({44,y,480,1},paper);
                text({46,y,92,56},i==0?L"设备":i==1?L"本地时间":manualOnly?L"视频接口":L"扩展桌面",14,muted);
                wstring val=i==0?usbText(s):i==1?timeText(s):manualOnly?mirrorHint(s):adapterText(s,v.sender.c_str());
                bool ok=i==0?s.identified():i==1?s.clock==Sync::ok && !s.queued:manualOnly?s.mirrorReady():s.written && !s.mirroring();
                text({151,y,i==1?268:373,56},val,val.size()>18?15:18,ok?teal:ink,true);
            }
        }
        wstring context=v.details?L"摘要不含用户、设备路径、桌面或曲目信息":hidText(s.hid);
        if(s.package==Package::trusted && (s.result>=0 || s.working || s.skipped || !s.bindings || s.adapter!=Adapter::absent) && feedback(s).find(s.publisher)==wstring::npos)
            context=s.publisher+L"  ·  " HUB_DISPLAY_TEXT;
        text({30,247,508,26},context,14,muted);
        if(manualOnly){
            text({30,273,508,34},s.result==27?feedback(s):L"镜像无需虚拟屏 · 手动扩展为实验功能",16,teal,true);
            text({30,309,510,23},L"直接点下方「选择窗口或屏幕」，核对来源后确认共享。",15,ink);
            text({30,332,512,23},L"需要更多桌面空间？按指南配置虚拟屏，再选择该整屏。",15,ink);
            text({30,355,512,23},L"停止共享后，仍需在 Windows 显示设置中手动断开虚拟屏。",14,muted);
        }else text({30,273,508,34},feedback(s),16,teal,true);
        if(!manualOnly && v.details && s.removal.progress!=Progress::unknown){
            auto info=summary(s,v.sender.c_str());
            auto last=info.rfind(L"\r\n");
            auto before=info.rfind(L"\r\n",last-1);
            text({30,309,510,23},info.substr(before+2,last-before-2),14,ink);
            auto line=info.substr(last+2);
            auto split=line.size()>30?line.rfind(L" · ",30):wstring::npos;
            text({30,332,512,23},line.substr(0,split),14,ink);
            if(split!=wstring::npos) text({30,355,512,23},line.substr(split+3),14,ink);
        }else if(!manualOnly && s.package!=Package::trusted){
            text({30,309,510,23},L"当前无法安装专用副屏。可继续使用校时、标准音频和触摸。",15,ink);
            text({30,332,512,23},L"连接中心保持运行时会自动校时。音乐助手可单独开启。",15,ink);
            text({30,355,512,23},L"使用旧控制台前，请暂停并交接。用完关闭控制台再恢复。",14,muted);
        }else if(!manualOnly){
            text({30,309,510,23},L"安装将添加驱动仓库组件和 ROOT\\THEHUBDISPLAY 适配器，",15,ink);
            text({30,332,512,23},L"并部署本用户发送程序。装卸可能移动窗口，部分情况需要重启。",15,ink);
            text({30,355,512,23},L"保留现有显卡、虚拟屏和 USB 绑定。基础音频、触摸和校时独立。",14,muted);
        }
        fill({28,443,512,128},white,18);
        text({44,450,102,33},L"音乐空间",17,ink,true);
        text({148,450,378,33},musicText(s.music.status),16,
             s.music.status==Music::running?teal:ink,true,DT_RIGHT);
        text({44,485,482,29},v.musicMessage(),14,muted);
        text({318,677,222,38},s.mirroring()?v.sender:
             s.picking?L"镜像 · 正在选择":L"镜像 · 未共享",15,teal,true,DT_RIGHT);
        text({28,719,514,23},s.mirroring()?L"镜像来源 · "+s.mirrorName:s.mirrorStatus.empty()?
             (s.mirrorReady()?L"确认后开始镜像。手动扩展请选择已启用的虚拟整屏。":L"镜像需要一块已识别的设备、AUTO 模式和可用的 WinUSB。"):
             s.mirrorStatus,14,ink);
        text({28,744,514,23},s.previousCleanup.empty()?
             (v.trayAvailable?L"关闭窗口会保留托盘。退出连接中心会停止自动校时，保留音乐助手。":
              L"关闭只会最小化。请从任务栏打开连接中心停止共享或退出。"):
             s.previousCleanup,14,s.previousCleanup.empty()?muted:ink);
        text({28,767,514,23},L"镜像仅限无敏感测试。断线或停止共享后板上可能残留旧画面。",14,muted);
        for(int i=Install;i<End;i++) button(i,v);
    }
};
} // namespace hub
