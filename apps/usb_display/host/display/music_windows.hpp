#pragma once
#include "maintenance.hpp"
#include <tlhelp32.h>

namespace hub {
struct MusicHandle {
    HANDLE h{};
    MusicHandle()=default;
    explicit MusicHandle(HANDLE value):h(value){}
    ~MusicHandle(){reset();}
    MusicHandle(const MusicHandle&)=delete;
    void reset(HANDLE next=nullptr){
        if(h && h!=INVALID_HANDLE_VALUE) CloseHandle(h);
        h=next;
    }
};
inline Instance identity(HANDLE process){
    FILETIME created{},exit{},kernel{},user{};
    DWORD us=0,session=0,pid=GetProcessId(process);
    if(!pid || !GetProcessTimes(process,&created,&exit,&kernel,&user) ||
       !ProcessIdToSessionId(pid,&session) || !ProcessIdToSessionId(GetCurrentProcessId(),&us) ||
       session!=us || WaitForSingleObject(process,0)!=WAIT_TIMEOUT) return {};
    auto sid=userSid(process);
    if(sid.empty() || sid!=userSid(GetCurrentProcess())) return {};
    return {pid,(uint64_t(created.dwHighDateTime)<<32)|created.dwLowDateTime};
}
struct MusicProcess {
    MusicHandle handle;
    Instance id;
    void take(HANDLE process,Instance key){handle.reset(process);id=key;}
    bool crashed()const{
        DWORD code=0;
        return handle.h && WaitForSingleObject(handle.h,0)==WAIT_OBJECT_0 &&
            GetExitCodeProcess(handle.h,&code) && code!=0;
    }
};
// A single worker owns this adapter. Keep the image and directories pinned
// across the last check, CreateProcess, window lookup and bounded wait.
struct MusicWindows {
    MusicProcess& process;
    UserFiles files;
    Handles pins;
    Path original,helper;
    HWND window{};
    bool valid=false;
    explicit MusicWindows(MusicProcess& tracked):process(tracked){
        original=sourceForMusic(files.resident,files.self,files.resident?files.original():Path{});
        if(original.filename()!=L"HubDisplay.exe") throw std::runtime_error("Origin");
        pins.pin(original);
        helper=musicPath(original);
        if(!std::filesystem::exists(helper)) return;
        auto file=pins.pin(helper);
        if(hashFile(file)!=musicHash || !currentVersionOf(helper,MAKELONG(26,2),0))
            throw std::runtime_error("Music identity");
        valid=true;
    }
    Startup startup(){
        auto current=value(HKEY_CURRENT_USER,runKey,musicRunName);
        return classifyStartup(current,musicEntry(original),!current && otherStartup(LoginTarget::assistant));
    }
    bool change(Startup seen,bool on){
        if(!changeStartup(seen,startup(),on) || (on && !valid)) return false;
        auto command=std::optional<wstring>(musicEntry(original));
        return updateRun(on?std::nullopt:command,on?command:std::nullopt,musicRunName) &&
            startup()==(on?Startup::on:Startup::off);
    }
    bool matches(HANDLE h,Instance key,HWND win){
        wchar_t path[MAX_PATH]{},cls[64]{};
        DWORD n=MAX_PATH,pid=0;
        DWORD us=0,theirs=0;
        auto sid=userSid(h);
        return verifiedInstance(key,identity(h),!sid.empty() && sid==userSid(GetCurrentProcess()),
            ProcessIdToSessionId(GetCurrentProcessId(),&us) && ProcessIdToSessionId(key.pid,&theirs) && us==theirs,
            valid && QueryFullProcessImageNameW(h,0,path,&n) && same(path,helper.native()),
            GetClassNameW(win,cls,64) && !wcscmp(cls,L"HubMusicSync3") &&
            GetWindowThreadProcessId(win,&pid) && pid==key.pid);
    }
    MusicState probe(){
        MusicState r;
        try{r.login=startup();}catch(...){r.login=Startup::foreign;}
        r.status=Music::conflict;
        if(!valid){r.status=Music::missing;return r;}
        DWORD session=0,pid=0;
        MusicHandle list(CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS,0));
        PROCESSENTRY32W row{sizeof(row)};
        if(!ProcessIdToSessionId(GetCurrentProcessId(),&session) ||
           list.h==INVALID_HANDLE_VALUE || !Process32FirstW(list.h,&row)) return r;
        do{
            if(_wcsicmp(row.szExeFile,L"HubMusic.exe")) continue;
            DWORD sid=0;
            if(!ProcessIdToSessionId(row.th32ProcessID,&sid)) return r;
            if(sid!=session) continue;
            if(pid) return r;
            pid=row.th32ProcessID;
        }while(Process32NextW(list.h,&row));
        if(GetLastError()!=ERROR_NO_MORE_FILES) return r;
        window=FindWindowExW(nullptr,nullptr,L"HubMusicSync3",nullptr);
        MusicHandle singleton(OpenMutexW(SYNCHRONIZE,FALSE,L"Local\\THE_HUB_Music_v3"));
        if(!pid && !window && !singleton.h && GetLastError()==ERROR_FILE_NOT_FOUND){
            r.status=Music::idle;
            if(process.crashed()) r.notice=MusicNotice::unexpected;
            process.take(nullptr,{});
            return r;
        }
        if(!pid || !window || !singleton.h || FindWindowExW(nullptr,window,L"HubMusicSync3",nullptr)) return r;
        MusicHandle candidate(OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION|SYNCHRONIZE,FALSE,pid));
        if(!candidate.h) return r;
        auto key=identity(candidate.h);
        if(!matches(candidate.h,key,window)) return r;
        if(process.id && key!=process.id && WaitForSingleObject(process.handle.h,0)!=WAIT_OBJECT_0) return r;
        process.take(candidate.h,key);candidate.h=nullptr;
        r.id=key;
        r.status=Music::running;
        return r;
    }
    Instance start(){
        if(!valid || probe().status!=Music::idle) return {};
        STARTUPINFOW si{sizeof(si)};
        PROCESS_INFORMATION pi{};
        auto command=L"\""+helper.native()+L"\"";
        if(!CreateProcessW(helper.c_str(),command.data(),nullptr,nullptr,FALSE,0,nullptr,
                           helper.parent_path().c_str(),&si,&pi)) return {};
        CloseHandle(pi.hThread);
        auto id=identity(pi.hProcess);
        process.take(pi.hProcess,id);
        return id;
    }
    bool close(Instance target){
        // Do not use the helper's title-only --exit mode. Recheck the owner
        // and send the normal tray shutdown request to this exact instance.
        return probe().id==target && matches(process.handle.h,target,window) &&
            PostMessageW(window,WM_CLOSE,0,0);
    }
    bool wait(Instance target,DWORD ms){
        return target!=process.id || !process.handle.h ||
               WaitForSingleObject(process.handle.h,ms)==WAIT_OBJECT_0;
    }
};
inline MusicState inspectMusic(MusicProcess& process,MusicState request={},bool login=false) try {
    MusicHandle gate;
    if(request.job!=MusicCommand::none){
        gate.reset(CreateMutexW(nullptr,FALSE,L"Local\\TheHubMusicControl1"));
        if(!gate.h || GetLastError()==ERROR_ALREADY_EXISTS) return {Music::conflict};
    }
    MusicWindows io(process);
    return manageMusic(io,request,login);
}catch(...){return {Music::conflict,Startup::foreign};}
inline int musicLogin(){
    if(elevatedProcess()) return 5;
    MusicProcess process;
    MusicState s;
    s.job=MusicCommand::start;
    return inspectMusic(process,s,true).status==Music::running?0:1;
}
} // namespace hub
