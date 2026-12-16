#pragma once
#include "display_version.h"
#include <filesystem>
#include <string>
#include <optional>
#include <cstdint>

namespace hub {
enum class Startup { unknown, off, on, foreign };
enum class Music { checking, missing, idle, starting, running, stopping, conflict, failed };
enum class MusicCommand { none, start, stop, enable, disable };
enum class MusicNotice { none, denied, timeout, changed, login, unexpected, stopped };
struct Instance {
    uint32_t pid{};
    uint64_t created{};
    bool operator==(const Instance&)const=default;
    explicit operator bool()const{return pid && created;}
};
inline std::filesystem::path sourceForMusic(bool resident,const std::filesystem::path& self,
        const std::filesystem::path& verifiedOrigin){
    return resident?verifiedOrigin:self;
}
inline auto musicPath(const std::filesystem::path& original){
    return original.parent_path()/L"Music"/L"HubMusic.exe";
}
inline constexpr wchar_t musicHash[]=L"C2F17DD01F67F0D6CB6C99B8E6F3E2CFE7D819A6F950155DB1464A91535C5F84";
inline constexpr wchar_t musicSwitch[]=L"--music-login-" HUB_DISPLAY_TEXT;
inline std::wstring musicEntry(const std::filesystem::path& original){
    return L"\""+original.native()+L"\" "+musicSwitch;
}
inline constexpr wchar_t displaySwitch[]=L"--background-" HUB_DISPLAY_TEXT;
inline std::wstring loginCommand(const std::filesystem::path& file){
    return L"\""+file.native()+L"\" "+displaySwitch;
}
inline Startup classifyStartup(const std::optional<std::wstring>& current,
        const std::wstring& expected,bool alternate){
    if(current) return *current==expected?Startup::on:Startup::foreign;
    return alternate?Startup::foreign:Startup::off;
}
inline bool changeStartup(Startup seen, Startup current, bool enable) {
    return seen==current && seen==(enable ? Startup::off : Startup::on);
}
inline bool verifiedInstance(Instance seen,Instance current,bool sameUser,bool sameSession,
                             bool exactImage,bool ownWindow){
    return seen && seen==current && sameUser && sameSession && exactImage && ownWindow;
}
struct MusicState {
    Music status{};
    Startup login{};
    Instance id{};
    MusicNotice notice{};
    MusicCommand job{};
    MusicCommand late{}; // Completed after cancellation of an exit, valid only for this observation.
    bool can(MusicCommand cmd) const {
        if(job!=MusicCommand::none) return false;
        bool ready=status==Music::idle || status==Music::failed;
        switch(cmd){
        case MusicCommand::start:return ready;
        case MusicCommand::stop:return status==Music::running && bool(id);
        case MusicCommand::enable:return login==Startup::off && (ready || status==Music::running);
        case MusicCommand::disable:return login==Startup::on;
        default:return false;
        }
    }
    bool queue(MusicCommand cmd){
        if(!can(cmd)) return false;
        job=cmd;
        late=MusicCommand::none;
        notice=MusicNotice::none;
        if(cmd==MusicCommand::start) status=Music::starting;
        if(cmd==MusicCommand::stop) status=Music::stopping;
        return true;
    }
    void refresh(MusicState next){
        if(job!=MusicCommand::none) return;
        if(late!=MusicCommand::none){
            // "failed" is the result of a denied launch. An empty process list
            // on a later poll still describes that same observation.
            bool stable=status==next.status || (status==Music::failed && next.status==Music::idle);
            if(stable && next.login==login && next.id==id && next.notice==MusicNotice::none) return;
            *this=next;
            return;
        }
        if(next.notice==MusicNotice::none && !(next.login!=login && notice==MusicNotice::login))
            next.notice=notice;
        if(status==Music::running && next.status==Music::idle)
            next.notice=next.notice==MusicNotice::unexpected?next.notice:MusicNotice::stopped;
        if(status==Music::failed && next.status==Music::idle) next.status=status;
        if(next.status==Music::running && next.id!=id) next.notice=MusicNotice::none;
        if(status==Music::conflict && next.status!=status) next.notice=MusicNotice::none;
        *this=next;
    }
};
inline const wchar_t* musicText(Music state){
    switch(state){
    case Music::missing:return L"未随包提供 · 基础功能可用";
    case Music::idle:return L"助手未启动";
    case Music::starting:return L"正在启动助手";
    case Music::running:return L"助手已运行 · 曲目未核实";
    case Music::stopping:return L"正在停止助手";
    case Music::conflict:return L"身份冲突 · 请用原助手托盘";
    case Music::failed:return L"助手启动失败 · 请检查策略";
    default:return L"正在检查助手";
    }
}
inline constexpr wchar_t loginFailureTip[]=L"登录项变更失败，请核对路径、权限及外部配置。";
inline const wchar_t* musicTip(const MusicState& s){
    if(s.status==Music::conflict) return L"请核对原包、文件版本和实例归属。已保留原进程与设置。";
    switch(s.notice){
    case MusicNotice::denied:return L"无法启动或确认助手，请检查系统策略和原包。";
    case MusicNotice::timeout:return L"退出超时，请查看原助手托盘。未强制结束进程。";
    case MusicNotice::changed:return L"实例或文件已变化，请核对原助手托盘后重试。";
    case MusicNotice::login:return loginFailureTip;
    case MusicNotice::unexpected:return L"助手异常退出，请按需重新启动。";
    case MusicNotice::stopped:return L"助手已退出。下次登录仍按勾选项启动。";
    default:break;
    }
    if(s.login==Startup::foreign) return L"自启项归属不明，请在旧目录取消或核对现有设置。";
    if(s.status==Music::missing) return L"需要音乐功能时，请恢复原包中的 Music 文件夹。";
    return L"网易云音乐需 WinUSB。助手默认联网补充缺失的封面与歌词。";
}
// No activation during discovery. Only the worker consumes explicit requests.
// A zero command result or a window title is never a process identity.
template<class IO> MusicState manageMusic(IO& io,MusicState requested,bool login=false){
    auto cmd=requested.job;
    auto now=io.probe();
    if(login && now.login!=Startup::on) return now;
    if(cmd==MusicCommand::none || (login && now.status==Music::running)) return now;
    if(!now.can(cmd) || requested.id!=now.id){
        now.notice=MusicNotice::changed;
        return now;
    }
    if(cmd==MusicCommand::enable || cmd==MusicCommand::disable){
        bool on=cmd==MusicCommand::enable;
        bool ok=changeStartup(requested.login,now.login,on) && io.change(now.login,on);
        auto after=io.probe();
        if(!ok || after.login!=(on?Startup::on:Startup::off)) after.notice=MusicNotice::login;
        return after;
    }
    bool stop=cmd==MusicCommand::stop;
    Instance target=stop?now.id:io.start();
    if(!target || (stop && !io.close(target))){
        now=io.probe();
        now.notice=stop?MusicNotice::changed:MusicNotice::denied;
        if(!stop && now.status==Music::idle) now.status=Music::failed;
        return now;
    }
    bool exited=false;
    for(int retry=0;retry<40;++retry){
        exited=io.wait(target,100);
        if(stop && !exited) continue;
        now=io.probe();
        if(stop || exited || now.id || now.status==Music::missing) break;
    }
    now=io.probe();
    if(stop){
        if(!exited) now.notice=MusicNotice::timeout;
        else if(now.status!=Music::idle) now.notice=MusicNotice::changed;
        else now.notice=MusicNotice::stopped;
    }else if(exited || now.status!=Music::running || now.id!=target){
        now.notice=MusicNotice::denied;
        if(now.status==Music::idle) now.status=Music::failed;
        if(now.id && now.id!=target) now.status=Music::conflict;
    }
    return now;
}
} // namespace hub
