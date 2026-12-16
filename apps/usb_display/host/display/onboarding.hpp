#pragma once
// Pure protocol, presentation and operation policy. No Windows entry points.
#include "music_policy.hpp"
#include <array>
#include <algorithm>
#include <string>
#include <cstdint>
#include <filesystem>

namespace hub {
using std::wstring;
#ifdef HUB_MIRROR_ONLY
inline constexpr bool manualOnly=true;
#else
inline constexpr bool manualOnly=false;
#endif
using Tick = std::uint64_t;
using Report = std::array<unsigned char,7>;
struct Time { Tick ms; int64_t local; }; // monotonic milliseconds and civil seconds
inline Report encode(int64_t now) {
    auto h = (unsigned char)(now / 3600 % 24), m = (unsigned char)(now / 60 % 60);
    auto s = (unsigned char)(now % 60);
    return {0,0xa2,1,h,m,s,(unsigned char)(0x5a^0xa2^1^h^m^s)};
}
enum class Channel { other, status, clock, music };
inline Channel route(const Report& p) {
    if (p[0] || p[1]!=128) return Channel::other;
    if (p[2]==0x53 && p[6]==3) return Channel::music;
    if (p[2]!=0x48 || p[5]!=0x47 || p[6]!=0x32) return Channel::other;
    return p[3]==0x41 ? Channel::clock : Channel::status;
}
enum class Sync { unknown, due, pending, ok, backoff, failed, writeError };
struct Clock {
    Sync state = Sync::unknown;
    unsigned attempt = 0, session = 0;
    Tick sent = 0, next = 0;
    bool attempted=false, followup=false;
    int64_t daily = 0;
    Time previous{};
    Report packet{};
    // A second is the firmware's only correlation token. Quarantine recent
    // seconds even across a reopen; never flush any other client's handle.
    std::array<Tick,60> reuse{};
    void disconnect() {
        ++session;
        previous = {};
        state = Sync::unknown;
        attempt = 0;
        daily = next = 0;
        followup=false;
        packet={}; // The attempt timestamp and token quarantine outlive a session.
    }
    bool cooling(Tick now) const {return attempted && now<sent+1000;}
    void request(Tick now) {
        // A concurrent automatic write can already cover the click. Otherwise
        // keep one visible due request even if the UI raced the throttle.
        if (state==Sync::pending || state==Sync::due) return;
        next = cooling(now)?sent+1000:now;
        state = Sync::due;
        attempt = 0;
    }
    void failure(bool write) {
        state = attempt<3 ? Sync::backoff : write ? Sync::writeError : Sync::failed;
        next = sent + (attempt==1 ? 2000 : 5000);
        // A scheduled retry already samples the latest civil time.
        if(followup && state!=Sync::backoff) request(sent+1000);
        followup=false;
    }
    template<class Send> void tick(Time now, bool changed, Send send) {
        int64_t drift = now.local - previous.local - int64_t((now.ms-previous.ms)/1000);
        if (!daily || changed || drift>2 || drift< -2 || now.local>=daily) {
            if(state==Sync::pending) followup=true;
            else if(state!=Sync::backoff) request(now.ms);
            daily = (now.local/86400)*86400+7200;
            if (daily<=now.local) daily+=86400;
        }
        previous = now;
        if (state==Sync::pending && now.ms-sent>=900) failure(false);
        if ((state!=Sync::due && state!=Sync::backoff) || now.ms<next || cooling(now.ms)) return;
        auto p = encode(now.local);
        if (now.ms < reuse[p[5]]) return;
        packet=p;
        sent=now.ms;
        attempted=true;
        reuse[p[5]]=sent+65000;
        ++attempt;
        state=Sync::pending;
        if (!send(packet)) failure(true);
    }
    bool ack(unsigned connection, Tick at, const Report& p) {
        if (session!=connection || state!=Sync::pending || at<sent || at-sent>=900 ||
            route(p)!=Channel::clock || p[4]!=packet[5]) return false;
        state=Sync::ok;
        if(followup){
            followup=false;
            request(at);
        }
        return true;
    }
};

enum class Board { unknown, absent, wrong, multiple, present };
enum class Hid { unknown, unavailable, waiting, legacy, incompatible, ready, manual, paused };
struct Link {
    Clock clock;
    Hid hid{};
    Tick protocol=0, automatic=0, opened=0;
    void reset() {
        clock.disconnect();
        protocol=automatic=0;
        hid=Hid::unknown;
    }
    Channel receive(unsigned session, Tick now, const Report& p) {
        if(session!=clock.session) return Channel::other;
        auto type=route(p);
        if(type==Channel::status){
            if(p[3]==0x45){
                if(p[4]==3) protocol=now;
                else{
                    protocol=0;
                    if(hid!=Hid::legacy && hid!=Hid::incompatible) clock.disconnect();
                    hid=p[4]==0x83?Hid::legacy:Hid::incompatible;
                }
            }
            if(p[3]==0x44) automatic=p[4]==1?now:0;
        }else if(type==Channel::clock) clock.ack(session,now,p);
        return type;
    }
    bool ready(Tick now){
        if(protocol && now-protocol>3500){clock.disconnect();protocol=0;hid=Hid::waiting;}
        if(protocol) hid=automatic && now-automatic<3500 ? Hid::ready : Hid::manual;
        return protocol!=0;
    }
};
enum class Bulk { unknown, missing, bound, busy, opened, error };
enum class Adapter { unknown, absent, conflict, broken, restart, pending, ready, orphan };
enum class Package { checking, absent, lab, incomplete, unavailable, untrusted, trusted, wrongSystem };
using Fileset=std::array<std::filesystem::path,8>;
inline Fileset members(const std::filesystem::path& root){
    return {root/L"HubInstall.exe",root/L"Apply.ps1",root/L"Store.ps1",root/L"HubNode.exe",
        root/L"Driver\\HubIdd.inf",root/L"Driver\\HubIdd.dll",root/L"Driver\\hubidd.cat",
        root.parent_path()/L"HubDisplay.exe"};
}
inline Package discover(const std::filesystem::path& base) try {
    auto root=base/L"Official";
    if(!std::filesystem::exists(root))
        return std::filesystem::exists(base/L"Driver") || std::filesystem::exists(base/L"Display-Lab") ?
            Package::lab:Package::absent;
    for(auto& path:members(root))
        if(!std::filesystem::is_regular_file(path)) return Package::incomplete;
    return Package::checking; // Presence is never proof of origin.
}catch(...){return Package::untrusted;}
enum class Store { unchecked, residual, cleared };
enum class Progress { unknown, unchanged, started, cleared, restart, uncertain };
struct Outcome {
    Progress progress{};
    int raw=-1;
    bool stopFailed=false, runFailed=false;
    bool node=false, mapped=false;
    bool began() const {return progress>=Progress::started;}
    static Outcome decode(int code) {
        unsigned tag=unsigned(code)>>24;
        int low=code&0xffffff;
        if(tag==0x46 && low && low!=3010) return {Progress::started,low,false,false,true};
        if((tag==0x47 || tag==0x48) && low==21)
            return {Progress::started,low,false,false,tag==0x48,true};
        if(tag<0x41 || tag>0x45) return {Progress::unknown,code};
        auto p=Progress(tag-0x40);
        int rc=low;
        if((p==Progress::cleared)!=(rc==0) || ((p==Progress::restart)!=(rc==3010)))
            return {Progress::unknown,code};
        return {p,rc};
    }
};
enum class Action { none, install, repair, remove };
struct Proof {
    bool platform=false, complete=false, safePaths=false, release=false, chain=false, project=false,
         catalog=false, inf=false, dll=false, helper=false, versions=false, hashes=false;
    Package verdict() const {
        if (!platform) return Package::wrongSystem;
        if (!complete) return Package::incomplete;
        if (!release) return Package::unavailable;
        return safePaths && chain && project && catalog && inf && dll && helper && versions && hashes ?
            Package::trusted : Package::untrusted;
    }
};
struct State {
    MusicState music;
    // job remains occupied from UI acceptance through the worker's last read.
    // Only the UI can authorize exit, under the same lock as queue insertion.
    static constexpr Tick quitLimit=6000;
    Tick quitDeadline{};
    bool quitting=false, musicFailure=false, quitTimedOut=false;
    MusicCommand failedAction{};
    MusicNotice failedNotice{};
    Instance failedTarget{};
    // Preserve the outcome separately from the most recent passive observation.
    wstring failureDialog() const {
        wstring last,now;
        if(failedAction==MusicCommand::enable || failedAction==MusicCommand::disable){
            last=failedAction==MusicCommand::enable?L"上次开启音乐自启":L"上次关闭音乐自启";
            last+=failedNotice==MusicNotice::changed?L"时状态已变化，未确认操作。":L"未能确认成功。";
            now=music.login==Startup::on?L"最近回读为已开启。":
                music.login==Startup::off?L"最近回读为已关闭。":L"当前自启状态或归属无法核实。";
        }else{
            last=failedAction==MusicCommand::stop?L"上次停止助手":L"上次启动助手";
            last+=failedNotice==MusicNotice::timeout?L"时等待超时。":
                failedNotice==MusicNotice::changed?L"时实例或文件变化，未确认操作。":L"未能确认成功。";
            if(music.status==Music::running && music.id)
                now=failedTarget && failedTarget!=music.id?L"当前是另一实例，无法核实原实例状态。":
                    L"最近检测到助手正在运行。";
            else if(music.status==Music::idle || music.status==Music::failed)
                now=L"最近未检测到助手运行。";
            else now=L"当前实例状态或归属无法核实。";
        }
        return last+now+L"\n已取消退出。再次选择退出即可关闭连接中心。";
    }
    void finishMusic(MusicCommand cmd,MusicState seen){
        failedTarget=music.id;
        failedAction=cmd;
        failedNotice=seen.notice;
        // Commit the final read and retire the waiting notice under the queue lock.
        if(quitTimedOut) seen.late=cmd;
        quitTimedOut=false;
        music=seen;
        bool ok=false;
        switch(cmd){
        case MusicCommand::enable:ok=seen.login==Startup::on;break;
        case MusicCommand::disable:ok=seen.login==Startup::off;break;
        case MusicCommand::start:ok=seen.status==Music::running && bool(seen.id);break;
        case MusicCommand::stop:ok=seen.status==Music::idle && seen.notice==MusicNotice::stopped;break;
        default:break;
        }
        musicFailure=!ok || (seen.notice!=MusicNotice::none && seen.notice!=MusicNotice::stopped);
    }
    enum class Exit { stay, wait, retry, done };
    Exit exitDecision(Tick now,bool requested){
        if(!quitDeadline){
            if(!requested || quitting || working) return Exit::stay;
            quitting=true;
            quitDeadline=now+quitLimit;
        }
        if(music.job!=MusicCommand::none && now<quitDeadline) return Exit::wait;
        quitDeadline=0;
        quitTimedOut=music.job!=MusicCommand::none;
        if(quitTimedOut || musicFailure){
            quitting=musicFailure=false;
            return Exit::retry;
        }
        return Exit::done;
    }
    Board board{};
    Hid hid{};
    Sync clock{};
    unsigned tries=0;
    bool queued=false, cooldown=false, resync=false;
    bool adjustable() const {
        return !working && !quitting && identified() && !paused && !queued && !cooldown &&
               clock!=Sync::due && clock!=Sync::pending;
    }
    bool adjust(){
        if(!adjustable()) return false;
        queued=true;
        return true;
    }
    void consume(Clock& worker,Tick now){
        if(queued && identified() && !paused) worker.request(now);
        queued=false;
    }
    void publishClock(const Clock& worker,Tick now){
        if(!identified() || paused) queued=false;
        clock=worker.state;
        tries=worker.attempt;
        cooldown=worker.cooling(now);
        resync=worker.followup;
    }
    Bulk bulk{};
    bool portable=false, bindings=false, paused=false, skipped=false, deployed=false, localConflict=false, working=false;
    Adapter adapter{};
    Store store{};
    Outcome removal{};
    bool heldAfterRemoval=false;
    void complete(Action a,int code,Outcome observation){
        working=false;
        result=code;
        removal=observation;
        if(a==Action::install && code==26) store=Store::residual;
        if(a==Action::remove && observation.began()){
            heldAfterRemoval=true;
            store=observation.progress==Progress::cleared && code!=21?Store::cleared:Store::unchecked;
        }
        if(a!=Action::remove && !code){heldAfterRemoval=false;store=Store::unchecked;}
    }
    Package package{};
    Startup login{};
    int paths=-1; // Active THE HUB paths, independent of sender counters.
    bool first=false, written=false;
    int result=-1;
    wstring publisher;
    bool identified() const {return board==Board::present && (hid==Hid::ready || hid==Hid::manual);}
    wstring mirrorName, mirrorStatus, previousCleanup;
    bool picking=false, extensionHeld=false;
    bool mirroring() const {return !mirrorName.empty();}
    bool mirrorReady() const {
        return identified() && hid==Hid::ready && !paused && !heldAfterRemoval &&
            (bulk==Bulk::bound || bulk==Bulk::opened) && !working && !quitting;
    }
    bool video() const {
        if(mirroring()) return mirrorReady();
        return !manualOnly && !extensionHeld && identified() && hid==Hid::ready && !paused &&
            !heldAfterRemoval && adapter==Adapter::ready;
    }
    bool trusted() const {
        return package==Package::trusted && !localConflict && login!=Startup::foreign && login!=Startup::unknown;
    }
    bool eligible(Action a) const {
        if (manualOnly || !trusted() || working) return false;
        if (a==Action::remove)
            return adapter==Adapter::ready || adapter==Adapter::pending || adapter==Adapter::orphan ||
                   adapter==Adapter::broken || adapter==Adapter::absent;
        if (a==Action::repair && adapter==Adapter::ready) return !deployed || portable;
        return !skipped && hid==Hid::ready && board==Board::present && !paused && bindings &&
            bulk==Bulk::bound && ((a==Action::install && adapter==Adapter::absent && store!=Store::residual) ||
                                  (a==Action::repair && adapter==Adapter::broken));
    }
};
// One consumer. A passive poll can never replace an accepted job. Drain a
// previously accepted action even on an external session stop.
template<class Control,class Now,class Inspect,class Visible>
void musicLoop(Control& ctl,Now now,Inspect inspect,Visible visible){
    Tick next=0;
    for(;;){
        bool ended=ctl.ended();
        auto request=ctl.get().music;
        bool action=request.job!=MusicCommand::none;
        if(ended && !action) return;
        if(action || now()>=next){
            auto seen=inspect(request);
            ctl.update([&](State& s){
                if(action) s.finishMusic(request.job,seen);
                else s.music.refresh(seen);
            });
            next=now()+(visible()?1600:5000);
        }
        ctl.ended(100);
    }
}
enum class UiCommand { open, hide, pause, resume, quit };
struct WindowState {
    bool visible=false, paused=false, exiting=false;
    State::Exit pollExit(State& s,Tick now,bool requested){
        auto decision=s.exitDecision(now,requested);
        if(decision==State::Exit::done) apply(UiCommand::quit);
        if(decision==State::Exit::retry) apply(UiCommand::open);
        return decision;
    }
    void apply(UiCommand cmd) {
        switch(cmd){
        case UiCommand::open:visible=true;break;
        case UiCommand::hide:visible=false;break;
        case UiCommand::pause:paused=true;break;
        case UiCommand::resume:paused=false;break;
        case UiCommand::quit:exiting=true;visible=false;break;
        }
    }
};
inline bool wakeExisting(bool existing, bool background) { return existing && !background; }
// System and user transactions have independent failure boundaries. The elevated
// half repeats validation and inventory under the machine lock before mutation.
template<class IO> int operate(IO& io, Action a, bool confirmed, Outcome* observed=nullptr) {
    if (!confirmed || a==Action::none) return 1223;
    if (!io.lock()) return 170;
    auto s=io.inspect();
    if (!s.eligible(a)) return 20;
    bool removing=a==Action::remove;
    int rc=0;
    if (removing || s.adapter!=Adapter::ready) {
        if (!io.verify()) return 13;
        rc=io.authorize(removing);
        if (rc==25) return 3010;
        if (!removing && rc) return rc;
    }
    if (removing) {
        auto work=Outcome::decode(rc);
        if(observed) *observed=work;
        if(!work.began()){
            if(work.progress==Progress::unchanged && work.raw==25) return 3010;
            if(work.raw<0 || !work.raw || (work.progress==Progress::unchanged && work.raw==1223)) return 21;
            return work.raw;
        }
        // Never let a failed inventory, timeout or an exception skip either half.
        work.stopFailed=work.runFailed=true;
        try{work.stopFailed=!io.stop();}catch(...){}
        try{work.runFailed=!io.unregister(s.login);}catch(...){}
        if(observed) *observed=work;
        if(work.raw) return work.raw==1223?21:work.raw;
        auto uncertain=[&]{
            if(observed) observed->progress=Progress::uncertain;
            return 21;
        };
        try{
            auto after=io.inspect();
            if(after.adapter!=Adapter::absent) return uncertain();
            if(work.stopFailed || work.runFailed || after.localConflict ||
               after.login!=Startup::off || !io.clean()) return 22;
            auto last=io.inspect();
            if(last.adapter!=Adapter::absent) return uncertain();
            return last.login==Startup::off &&
                   !last.deployed && !last.localConflict ? 0 : 22;
        }catch(...){return uncertain();}
    }
    auto after=io.inspect();
    if (!after.trusted() || after.adapter!=Adapter::ready) return 21;
    if (!io.deploy() || !io.handoff()) return 22;
    return 0;
}
inline const wchar_t* usbText(const State& s) {
    if (s.board==Board::multiple) return L"检测到多个设备接口，请只接一块板";
    if (s.board==Board::wrong) return L"身份冲突，请核对板卡和固件";
    if (s.board==Board::absent) return L"等待接入 THE HUB";
    if (s.board==Board::unknown) return L"正在检测 THE HUB";
    return L"USB 已连接";
}
inline const wchar_t* hidText(Hid h) {
    switch(h){
    case Hid::ready:return L"MI_01 · 协议 3 · AUTO";
    case Hid::manual:return L"协议 3 · 等待视频 AUTO 能力";
    case Hid::legacy:return L"旧控制台正在接管，请关闭后恢复";
    case Hid::incompatible:return L"HID 协议不兼容";
    case Hid::unavailable:return L"厂商 HID 不可用或已占用";
    case Hid::waiting:return L"等待 HID 协议应答";
    case Hid::paused:return L"已暂停，已让出控制权";
    default:return L"请检查数据线和 USB 接口";
    }
}
inline wstring timeText(const State& s) {
    if (s.paused) return L"已暂停";
    if (!s.identified()) return s.board==Board::present ? hidText(s.hid) : L"等待确认设备";
    if(s.resync) return L"等待回执，已排队重校";
    if(s.queued) return L"已排队，等待校时";
    if(s.cooldown && s.clock==Sync::ok) return L"已同步，稍后可重试";
    switch(s.clock){
    case Sync::ok:return L"时间已同步";
    case Sync::failed:return L"未收到回执，请重试";
    case Sync::writeError:return L"HID 写入失败，请检查占用";
    case Sync::backoff:return L"未收到回执，稍后重试";
    case Sync::pending:return L"等待校时回执";
    case Sync::due:return s.cooldown?L"已排队，稍后校时":L"等待可用秒值";
    default:return L"准备校时";
    }
}
inline const wchar_t* mirrorHint(const State& s) {
    if(s.paused) return L"已暂停，请关闭旧控制台后恢复连接";
    if(s.board!=Board::present) return usbText(s);
    if(s.hid!=Hid::ready) return hidText(s.hid);
    if(s.bulk==Bulk::missing) return L"请检测 MI_00 绑定和接口 GUID";
    if(s.bulk==Bulk::busy) return L"视频接口占用或拒绝访问";
    if(s.bulk==Bulk::opened) return L"视频接口已打开";
    return s.bulk==Bulk::bound ? L"已绑定 · 请选择窗口或屏幕" : L"请检查视频接口";
}
inline const wchar_t* packageText(Package p) {
    switch(p){
    case Package::absent:return L"未找到正式包，基础功能可用";
    case Package::lab:return L"仅有实验包，不能正式安装";
    case Package::incomplete:return L"正式包缺件，请恢复完整原包";
    case Package::unavailable:return L"尚无可核验的正式发布身份";
    case Package::untrusted:return L"签名、来源或文件校验未通过";
    case Package::trusted:return L"正式包验证通过";
    case Package::wrongSystem:return L"安装需要 Windows 11 x64 普通用户";
    default:return L"正在检查配套组件";
    }
}
inline wstring adapterText(const State& s,const wchar_t* sender) {
    switch(s.adapter){
    case Adapter::absent:
        if(s.store==Store::residual) return L"发现仓库残包，请确认清理";
        if(s.store==Store::cleared) return L"已核清设备和仓库";
        return s.package==Package::trusted?L"未见节点，仓库未核查":L"未安装";
    case Adapter::conflict:return L"版本或归属冲突，请使用原签名包";
    case Adapter::orphan:return L"旧回执待核清，请先卸载";
    case Adapter::broken:return L"安装中断，请用原包修复";
    case Adapter::pending:return L"卸载未完成，请用原包重试";
    case Adapter::restart:return L"3010 · 请自行安排重启后重试";
    case Adapter::ready:
        if (s.extensionHeld) return L"已安装 · 扩展发送已暂停";
        if (s.paused) return L"已暂停";
        if (s.board!=Board::present) return L"已安装，等待接入";
        if (!s.video()) return hidText(s.hid);
        if (s.bulk==Bulk::busy) return L"视频接口忙，等待释放";
        if (s.bulk==Bulk::missing) return L"缺少 WinUSB 绑定";
        return sender;
    default:return L"检查中或无法核实";
    }
}
inline wstring feedback(const State& s) {
    if (s.working) return L"正在核验和处理，请保留原包";
    const auto& r=s.removal;
    if(s.result>0 && r.began()){
        wstring cause;
        if(r.progress==Progress::restart) cause=L"3010 请重启";
        else if(r.progress==Progress::uncertain) cause=L"设备复查未完成"+(r.raw?L" "+std::to_wstring(r.raw):L"");
        else if(r.raw){
            cause=r.node?L"设备节点移除失败":L"设备删包失败";
            cause+=r.mapped?L"（原码见待办）":L" "+std::to_wstring(r.raw);
        }else cause=L"用户清理未完成";
        if(r.stopFailed) cause+=L" · 停止失败";
        if(r.runFailed) cause+=L" · 自启待查";
        return cause+(r.raw || r.progress!=Progress::cleared?L" · 原可信套件重试":L" · 解除占用后重试");
    }
    if(r.progress==Progress::unchanged && s.result!=3010)
        return L"设备未拆除 "+std::to_wstring(r.raw)+L" · 请核对原可信套件";
    switch(s.result){
    case 0:return L"操作已完成，请核对最新状态";
    case 1223:return L"已取消，保留原状态";
    case 3010:return L"3010 · 请自行安排重启后重试";
    case 27:return L"连接中心自启变更失败，请核对路径、权限或旧配置";
    case 26:return L"原包可核查并清理残包，完成后再安装";
    case 20:return L"当前不满足操作条件，请重新检测";
    case 21:return L"设备步骤未核清，请保留原包重试";
    case 22:return L"用户组件未完成，请退出占用后重试";
    case 6:return L"视频接口占用，请释放后重试";
    case 170:return L"另一个维护操作正在进行";
    }
    if (s.result>0) return L"操作失败 "+std::to_wstring(s.result)+L"，可继续基础模式";
    if (s.localConflict || s.login==Startup::foreign) return L"用户文件或自启项冲突，已保留原配置";
    if (s.skipped) return L"基础模式 · 重新检测可重新查看安装选项";
    if (s.package==Package::trusted) {
        if (s.adapter==Adapter::ready && !s.deployed) return L"缺少本用户发送端，可修复";
        if (s.adapter==Adapter::ready && !s.portable) return L"需要修复或卸载时，请返回原包维护";
        if (s.adapter==Adapter::ready && s.portable) return L"已部署，可修复以切换到本用户副本";
        if (s.board==Board::present && !s.bindings) return L"请核对 WinUSB、HID 和音频绑定";
        if(s.adapter!=Adapter::absent) return L"请保留原始签名副本，核实后再操作";
        return s.publisher+L"  ·  " HUB_DISPLAY_TEXT;
    }
    return packageText(s.package);
}
inline wstring summary(const State& s, const wchar_t* sender) {
    const wchar_t* bulk[]={L"未检查",L"缺绑定",L"已绑定，占用未知",L"占用或拒绝访问",L"已打开",L"接口异常"};
    if(manualOnly) return wstring(usbText(s))+L"  /  "+hidText(s.hid)+L"\r\n校时 · "+timeText(s)+
        L"\r\nMI_00 · "+bulk[int(s.bulk)]+L"\r\n镜像 · "+(s.mirroring()?sender:mirrorHint(s))+
        L"\r\n手动扩展 · 实验性，停止共享后须手动断开虚拟屏"+
        L"\r\n面板画面待核实  /  " HUB_DISPLAY_TEXT L"\r\n音乐 · "+musicText(s.music.status);
    const auto& r=s.removal;
    wstring diagnostic;
    if(r.progress!=Progress::unknown){
        const wchar_t* steps[]={L"未知",L"未开始",L"已开始",L"已核清",L"待重启",L"待复查"};
        diagnostic=L"\r\n设备"+wstring(steps[int(r.progress)])+
            (r.mapped?L" · 映射 21，原码见待办":
             r.progress==Progress::uncertain && r.raw?L" · 异常 "+std::to_wstring(r.raw):
             L" · 原码 "+std::to_wstring(r.raw));
        if(r.began()) diagnostic+=wstring(r.stopFailed?L" · 停止失败":L" · 停止成功")+
                                      (r.runFailed?L" · 注销失败":L" · 自启已关");
        diagnostic+=L"\r\n"+feedback(s);
    }
    return wstring(usbText(s))+L"  /  "+hidText(s.hid)+L"\r\n校时 · "+timeText(s)+L"  /  已尝试 "+
        std::to_wstring(s.tries)+L" 次\r\nMI_00 · "+bulk[int(s.bulk)]+L"  /  "+packageText(s.package)+
        L"\r\n副屏 · "+adapterText(s,sender)+L"\r\nWindows 专屏路径 · "+(s.paths<0?L"未知":std::to_wstring(s.paths))+
        L"   首帧 · "+(s.first?L"已收":L"未确认")+L"   USB · "+(s.written?L"已写":L"未确认")+
        L"\r\n面板画面待核实  /  " HUB_DISPLAY_TEXT L"  /  返回码 "+
        (s.result<0?L"无":std::to_wstring(s.result))+L"\r\n音乐 · "+musicText(s.music.status)+diagnostic;
}
} // namespace hub
