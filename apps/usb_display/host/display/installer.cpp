// Restricted device transaction. No user paths, command strings, certificate
// installation, driver selection or Run-key changes accepted from the caller.
#include "trust.hpp"
using namespace hub;
int WINAPI wWinMain(HINSTANCE,HINSTANCE,PWSTR args,int) try {
    bool removing=!wcscmp(args,L"remove");
    if(!removing && wcscmp(args,L"install")) return 87;
    auto file=executable();
    if(file.filename()!=L"HubInstall.exe" || file.parent_path().filename()!=L"Official") return 13;
    HANDLE gate=CreateMutexW(nullptr,TRUE,L"Global\\TheHubLabDisplay6Setup");
    if(!gate || GetLastError()==ERROR_ALREADY_EXISTS) return 170;
    Bundle bundle(file.parent_path().parent_path());
    if(bundle.check(true)!=Package::trusted) return 13;
    if(!removing && !physical().all) return 20;
    auto node=inspectRoot();
    if(node.status==Adapter::unknown || node.status==Adapter::conflict) return 20;
    wchar_t system[MAX_PATH]{};
    auto n=GetSystemDirectoryW(system,MAX_PATH);
    if(!n || n>=MAX_PATH) return 13;
    auto ps=Path(system)/L"WindowsPowerShell\\v1.0\\powershell.exe";
    auto modules=ps.parent_path()/L"Modules";
    SetEnvironmentVariableW(L"PSModulePath",modules.c_str());
    SetEnvironmentVariableW(L"PATH",system);
    wstring command=L"\""+ps.native()+L"\" -NoProfile -NonInteractive -File \""+
        (bundle.root/L"Apply.ps1").native()+L"\" "+(removing?L"Remove":L"Install");
    STARTUPINFOW si{sizeof(si)};
    PROCESS_INFORMATION pi{};
    if(!CreateProcessW(ps.c_str(),command.data(),nullptr,nullptr,FALSE,CREATE_NO_WINDOW,
                       nullptr,system,&si,&pi)) return 13;
    // Forward the full tagged progress word from Apply. An untagged exit
    // (including a policy failure) never authorizes user cleanup.
    DWORD rc=1;
    if(WaitForSingleObject(pi.hProcess,INFINITE)==WAIT_OBJECT_0) GetExitCodeProcess(pi.hProcess,&rc);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    ReleaseMutex(gate);
    CloseHandle(gate);
    return int(rc);
}catch(...){return 13;}
