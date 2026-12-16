#pragma once
#include "trust.hpp"
#include "startup.hpp"
#include "clock_worker.hpp"
#include "ipc.hpp"
#include <winrt/Windows.Data.Json.h>
#include <fstream>
#include <optional>
#include <shlwapi.h>
#pragma comment(lib,"shlwapi")
#pragma comment(lib,"windowsapp")
namespace hub {
inline constexpr wchar_t runKey[]=L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
inline constexpr wchar_t receipt[]=L"SOFTWARE\\THE HUB\\Display6";
inline std::optional<wstring> value(HKEY root,const wchar_t* key,const wchar_t* name){
    wchar_t text[8192]{};
    DWORD n=sizeof(text),type=0;
    auto rc=RegGetValueW(root,key,name,RRF_RT_REG_SZ|RRF_NOEXPAND,&type,text,&n);
    if(rc==ERROR_FILE_NOT_FOUND || rc==ERROR_PATH_NOT_FOUND) return {};
    if(rc || type!=REG_SZ || !*text || n!=(wcslen(text)+1)*2) throw std::runtime_error("Registry");
    return text;
}
inline Adapter adapter() try {
    auto root=inspectRoot();
    if(root.status==Adapter::unknown || root.status==Adapter::conflict) return root.status;
    auto installed=value(HKEY_LOCAL_MACHINE,receipt,L"Installed");
    auto pending=value(HKEY_LOCAL_MACHINE,receipt,L"Pending");
    if(!installed && !pending)
        return root.status==Adapter::ready ? Adapter::broken : root.status;
    wstring expected, published;
    for(auto& raw:{installed,pending}){
        if(!raw) continue;
        auto record=winrt::Windows::Data::Json::JsonObject::Parse(*raw);
        auto hashes=record.GetNamedObject(L"Hashes");
        wstring name=record.GetNamedString(L"Oem").c_str();
        published=hashes.GetNamedString(L"HubIdd.inf").c_str();
        if(record.GetNamedString(L"Version")!=HUB_DISPLAY_TEXT || published.size()!=64 ||
#ifndef HUB_LAB_PACKAGE
           !*release::inf || published!=release::inf ||
           hashes.GetNamedString(L"HubIdd.dll")!=release::dll ||
           hashes.GetNamedString(L"HubIdd.cat")!=release::cat ||
#endif
           (!expected.empty() && !same(expected,name)) ||
           (!name.empty() && !root.oem.empty() && !same(name,root.oem))) return Adapter::conflict;
        expected=name;
        auto boot=record.GetNamedString(L"RestartBoot",L"");
        if(!boot.empty()){
            FILETIME now{};
            GetSystemTimeAsFileTime(&now);
            auto estimate=((int64_t(now.dwHighDateTime)<<32)|now.dwLowDateTime)
                +504911232000000000LL-int64_t(GetTickCount64())*10000;
            if(std::abs(estimate-std::stoll(boot.c_str()))<600000000LL) return Adapter::restart;
        }
    }
    if(pending) return Adapter::pending;
    if(root.status==Adapter::absent) return Adapter::orphan;
    if(expected.empty()) return Adapter::broken;
    wchar_t windows[MAX_PATH]{};
    if(!GetWindowsDirectoryW(windows,MAX_PATH)) return Adapter::unknown;
    Handles h;
    if(hashFile(h.pin(Path(windows)/L"INF"/root.oem,false,true,true))!=published) return Adapter::conflict;
    return root.status;
}catch(...){return Adapter::conflict;}

inline Path destination(){
    PWSTR text=nullptr;
    if(FAILED(SHGetKnownFolderPath(FOLDERID_LocalAppData,KF_FLAG_DONT_VERIFY,nullptr,&text)))
        throw std::runtime_error("User folder");
    Path dir=text;
    CoTaskMemFree(text);
    return dir/L"THE HUB"/L"Display"/L"HubDisplay.exe";
}
inline bool updateRun(const std::optional<wstring>& old,const std::optional<wstring>& next,const wchar_t* entry=runName) try {
    auto read=[&]{return value(HKEY_CURRENT_USER,runKey,entry);};
    return editStartup(old,next,read,[&]{
        HKEY key=nullptr;
        if(RegCreateKeyExW(HKEY_CURRENT_USER,runKey,0,nullptr,0,KEY_SET_VALUE,nullptr,&key,nullptr)) return false;
        LSTATUS rc=ERROR_INVALID_DATA;
        try{
            if(read()==old)
                rc=next?RegSetValueExW(key,entry,0,REG_SZ,(BYTE*)next->c_str(),DWORD((next->size()+1)*2)):
                        RegDeleteValueW(key,entry);
        }catch(...){}
        RegCloseKey(key);
        return rc==ERROR_SUCCESS;
    });
}catch(...){return false;}
inline bool elevatedProcess(){
    HANDLE token{};
    TOKEN_ELEVATION info{};
    DWORD len=0;
    if(!OpenProcessToken(GetCurrentProcess(),TOKEN_QUERY,&token)) return true;
    bool admin=!GetTokenInformation(token,TokenElevation,&info,sizeof(info),&len) || info.TokenIsElevated;
    CloseHandle(token);
    return admin;
}
// Inspect stored targets, never execute commands or call IShellLink::Resolve.
inline bool startupFile(LoginTarget wanted,const Path& file){
    if(_wcsicmp(file.extension().c_str(),L".lnk"))
        return alternateStartup(wanted,L"\""+file.native()+L"\"");
    winrt::com_ptr<IShellLinkW> link;
    winrt::com_ptr<IPersistFile> stored;
    if(FAILED(CoCreateInstance(CLSID_ShellLink,nullptr,CLSCTX_INPROC_SERVER,
                               __uuidof(IShellLinkW),link.put_void())) ||
       FAILED(link->QueryInterface(__uuidof(IPersistFile),stored.put_void())) ||
       FAILED(stored->Load(file.c_str(),STGM_READ))) return true;
    wchar_t path[MAX_PATH]{},args[16384]{};
    if(link->GetPath(path,MAX_PATH,nullptr,SLGP_RAWPATH)!=S_OK || !*path ||
       link->GetArguments(args,16384)!=S_OK) return true;
    return shortcutTarget(wanted,path,args);
}
inline bool otherStartup(LoginTarget wanted){
    PWSTR raw=nullptr;
    if(FAILED(SHGetKnownFolderPath(FOLDERID_Startup,KF_FLAG_DONT_VERIFY,nullptr,&raw))) return true;
    Path folder=raw;
    CoTaskMemFree(raw);
    if(std::filesystem::exists(folder)){
        for(const auto& f:std::filesystem::directory_iterator(folder)){
            if(!f.is_directory() && startupFile(wanted,f.path())) return true;
        }
    }
    HKEY key=nullptr;
    auto rc=RegOpenKeyExW(HKEY_CURRENT_USER,runKey,0,KEY_QUERY_VALUE,&key);
    if(rc==ERROR_FILE_NOT_FOUND) return false;
    if(rc) return true;
    bool found=true;
    for(DWORD i=0;;++i){
        wchar_t name[16384]{},data[16384]{};
        DWORD n=16384,size=sizeof(data)-2,type=0;
        rc=RegEnumValueW(key,i,name,&n,nullptr,&type,(BYTE*)data,&size);
        if(rc==ERROR_NO_MORE_ITEMS){found=false;break;}
        if(rc) break;
        if(type!=REG_SZ && type!=REG_EXPAND_SZ) continue;
        if(size%2 || wcslen(data)+1<size/2 || alternateRun(wanted,name,data)) break;
    }
    RegCloseKey(key);
    return found;
}
// Startup and maintenance use the same observed Run value, never a name match.
struct UserFiles {
    Path self=executable(), target=destination(), origin=target.parent_path()/L"Origin.txt";
    bool resident=same(self.native(),target.native());
    std::optional<wstring> run;
    bool identical(const Path& p){
        Handles h;
        return hashFile(h.pin(p))==hashFile(h.pin(self));
    }
    Startup startup() {
        run=value(HKEY_CURRENT_USER,runKey,runName);
        Path other=target;
        bool verified=false;
        if(run && *run!=loginCommand(self)){
            if(resident){
                other=original();
                verified=true;
            }else if(*run==loginCommand(target) && identical(target)){
                verified=same(original().native(),self.native());
            }
        }
        return displayStartup(run,self,other,verified,!run && otherStartup(LoginTarget::center));
    }
    void inspect(State& s) try {
        s.localConflict=true;
        s.portable=!resident;
        s.login=startup();
        s.deployed=std::filesystem::exists(target);
        if(s.deployed && !identical(target)) return;
        s.localConflict=false;
    }catch(...){s.localConflict=true;s.login=Startup::foreign;}
    Path original(HANDLE opened=nullptr) {
        Handles h;
        HANDLE f=opened?opened:h.pin(origin);
        wchar_t buf[MAX_PATH]{};
        DWORD n=0;
        if(!ReadFile(f,buf,sizeof(buf),&n,nullptr) || !n || n%2 || n>=sizeof(buf) || wcslen(buf)!=n/2)
            throw std::runtime_error("Missing source");
        Path p=buf;
        if(p.filename()!=L"HubDisplay.exe" || same(p.native(),target.native()) || !identical(p))
            throw std::runtime_error("Unexpected source");
        return p;
    }
};
inline bool launch(const Path& dest,bool paused) {
    Handles h;
    auto file=h.pin(dest);
    if(hashFile(file)!=hashFile(h.pin(executable()))) return false;
    wstring cmd=L"\""+dest.native()+L"\" --wait "+std::to_wstring(GetCurrentProcessId())+
        (paused?L" --held":L"");
    STARTUPINFOW si{sizeof(si)};
    PROCESS_INFORMATION pi{};
    if(!CreateProcessW(dest.c_str(),cmd.data(),nullptr,nullptr,FALSE,0,nullptr,dest.parent_path().c_str(),&si,&pi))
        return false;
    CloseHandle(pi.hThread);
    bool started=WaitForSingleObject(pi.hProcess,350)==WAIT_TIMEOUT;
    CloseHandle(pi.hProcess);
    return started;
}
inline bool waitPrevious(DWORD pid){
    HANDLE p=OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION|SYNCHRONIZE,FALSE,pid);
    if(!p) return GetLastError()==ERROR_INVALID_PARAMETER;
    auto sid=userSid(p);
    bool ok=!sid.empty() && sid==userSid(GetCurrentProcess()) && WaitForSingleObject(p,20000)==WAIT_OBJECT_0;
    CloseHandle(p);
    return ok;
}
struct WindowsSetup {
    Controls& ui;
    HANDLE active,gate=nullptr;
    UserFiles files;
    std::unique_ptr<Bundle> pinned;
    std::optional<wstring> initial;
    bool inspected=false, leaving=false;
    WindowsSetup(Controls& c,HANDLE a):ui(c),active(a){}
    ~WindowsSetup(){
        if(gate){ReleaseMutex(gate);CloseHandle(gate);}
        if(!leaving) ui.servicing=false;
    }
    bool lock(){
        gate=CreateMutexW(nullptr,TRUE,L"Local\\TheHubDisplay6UserSetup");
        return gate && GetLastError()!=ERROR_ALREADY_EXISTS;
    }
    State inspect(){
        auto s=ui.get();
        s.working=false;
        files.inspect(s);
        if(!inspected){initial=files.run;inspected=true;}
        s.adapter=adapter();
        if(s.package==Package::trusted && !pinned && !verify()) s.package=Package::untrusted;
        return s;
    }
    bool verify(){
        pinned=std::make_unique<Bundle>(files.self.parent_path());
        return pinned->check()==Package::trusted;
    }
    int authorize(bool removing){
        if(!removing && (!physical().all || ui.paused() || ui.get().hid!=Hid::ready)) return 20;
        if(!removing){
            Wire probe;
            int rc=probe.connect(true,true);
            if(rc) return rc==6?6:20;
        }
        auto helper=pinned->root/L"HubInstall.exe";
        SHELLEXECUTEINFOW call{sizeof(call)};
        call.fMask=SEE_MASK_NOCLOSEPROCESS|SEE_MASK_NOASYNC|SEE_MASK_FLAG_NO_UI;
        call.lpFile=helper.c_str();
        call.lpVerb=L"runas";
        call.lpParameters=removing?L"remove":L"install";
        call.nShow=SW_HIDE;
        if(!ShellExecuteExW(&call)) return GetLastError()==ERROR_CANCELLED?1223:13;
        DWORD rc=1;
        if(call.hProcess){
            if(WaitForSingleObject(call.hProcess,INFINITE)==WAIT_OBJECT_0) GetExitCodeProcess(call.hProcess,&rc);
            CloseHandle(call.hProcess);
        }
        // The installer returns a tagged progress word for removals.
        // Only ShellExecute cancellation above is a user refusal.
        return rc==1223?21:int(rc);
    }
    bool stop(){
        // Only this process owns this sender loop. Never target a process by name.
        ui.servicing=true;
        ui.allowVideo=false;
        for(int i=0;i<120 && WaitForSingleObject(active,0)!=WAIT_TIMEOUT;i++) Sleep(50);
        return WaitForSingleObject(active,0)==WAIT_TIMEOUT;
    }
    bool unregister(Startup was) try {
        auto current=files.startup();
        return current==Startup::off || (was==Startup::on && current==was && initial==files.run &&
            updateRun(initial,{}));
    }catch(...){return false;}
    bool clean() try {
        if(files.resident || files.startup()!=Startup::off) return false;
        for(auto& path:{files.origin,files.target}){
            if(!std::filesystem::exists(path)) continue;
            Handles h;
            auto file=h.pin(path,false,true,false,true);
            if(path==files.origin){
                if(!same(files.original(file).native(),files.self.native())) return false;
            }else if(hashFile(file)!=hashFile(h.pin(files.self))) return false;
            FILE_DISPOSITION_INFO remove{TRUE};
            if(files.startup()!=Startup::off ||
               !SetFileInformationByHandle(file,FileDispositionInfo,&remove,sizeof(remove))) return false;
        }
        RemoveDirectoryW(files.target.parent_path().c_str()); // Empty only.
        return true;
    }catch(...){return false;}
    bool deploy() try {
        if(files.resident || files.startup()==Startup::foreign || files.run!=initial) return false;
        auto dir=files.target.parent_path();
        Handles h;
        auto parent=dir.parent_path();
        h.pin(parent.parent_path(),true);
        for(auto& p:{parent,dir}){
            if(!std::filesystem::exists(p)) std::filesystem::create_directory(p);
            h.pin(p,true);
        }
        if(!std::filesystem::exists(files.origin)){
            auto file=CreateFileW(files.origin.c_str(),GENERIC_WRITE,0,nullptr,CREATE_NEW,FILE_ATTRIBUTE_NORMAL,nullptr);
            if(file==INVALID_HANDLE_VALUE) return false;
            DWORD n=0,size=DWORD(files.self.native().size()*2);
            bool ok=WriteFile(file,files.self.c_str(),size,&n,nullptr) && n==size && FlushFileBuffers(file);
            CloseHandle(file);
            if(!ok){DeleteFileW(files.origin.c_str());return false;}
        }
        if(!same(files.original().native(),files.self.native())) return false;
        if(!std::filesystem::exists(files.target) && !CopyFileW(files.self.c_str(),files.target.c_str(),TRUE)) return false;
        return files.identical(files.target);
    }catch(...){return false;}
    bool handoff(){
        if(!stop()) return false;
        auto next=initial?std::optional<wstring>(loginCommand(files.target)):std::nullopt;
        if(!updateRun(initial,next)) return false;
        try{leaving=launch(files.target,ui.paused());}catch(...){}
        if(!leaving) updateRun(next,initial);
        return leaving;
    }
};
} // namespace hub
