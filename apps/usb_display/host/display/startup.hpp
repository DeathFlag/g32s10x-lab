#pragma once
#include "music_policy.hpp"
#include <windows.h>
#include <shellapi.h>
#pragma comment(lib,"shell32")

namespace hub {
inline constexpr wchar_t runName[]=L"THE HUB Display 6";
inline constexpr wchar_t musicRunName[]=L"THE HUB Music";
enum class LoginTarget { other, center, assistant, unknown };

// Classifying an alternate is only a reason to preserve it. Never treat a
// basename, a label, or an alternate location as permission to edit a value.
inline LoginTarget startupTarget(const std::wstring& command){
    auto pos=command.find_first_not_of(L" \t");
    if(pos==std::wstring::npos) return LoginTarget::other;
    int count=0;
    auto argv=CommandLineToArgvW(command.c_str()+pos,&count);
    if(!argv) return LoginTarget::unknown;
    std::wstring file=argv[0],arg=count>1?argv[1]:L"";
    LocalFree(argv);
    auto leaf=file.substr(file.find_last_of(L"\\/")+1);
    if(!_wcsicmp(leaf.c_str(),L"HubMusic.exe") || !_wcsicmp(leaf.c_str(),L"HubMusic"))
        return LoginTarget::assistant;
    if(_wcsicmp(leaf.c_str(),L"HubDisplay.exe") && _wcsicmp(leaf.c_str(),L"HubDisplay"))
        return LoginTarget::other;
    if(count==2 && (arg==L"--music-login" || arg.starts_with(L"--music-login-")))
        return LoginTarget::assistant;
    return LoginTarget::center;
}
inline bool alternateStartup(LoginTarget wanted,const std::wstring& command){
    auto actual=startupTarget(command);
    return actual==LoginTarget::unknown || actual==wanted;
}
inline bool shortcutTarget(LoginTarget wanted,const std::wstring& path,const std::wstring& args){
    if(path.empty()) return true;
    return alternateStartup(wanted,L"\""+path+L"\" "+args);
}
inline bool alternateRun(LoginTarget wanted,const std::wstring& name,const std::wstring& command){
    const auto own=wanted==LoginTarget::center?runName:musicRunName;
    return _wcsicmp(name.c_str(),own) && alternateStartup(wanted,command);
}
inline Startup displayStartup(const std::optional<std::wstring>& run,const std::filesystem::path& self,
        const std::filesystem::path& other,bool verified,bool alternate){
    if(run && verified && *run==loginCommand(other)) return Startup::on;
    return classifyStartup(run,loginCommand(self),alternate);
}
template<class Read,class Mutate>
bool editStartup(const std::optional<std::wstring>& old,const std::optional<std::wstring>& next,
                 Read read,Mutate mutate){
    if((next && next->size()>=260) || read()!=old) return false;
    if(old==next) return true;
    return mutate() && read()==next;
}
} // namespace hub
