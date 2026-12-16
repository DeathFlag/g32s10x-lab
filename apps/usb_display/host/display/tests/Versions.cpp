// Standalone offline PE gate. No elevated installer or driver execution.
#include "trust.hpp"
#include <cassert>
#include <cstdio>
using namespace hub;
namespace fs=std::filesystem;
int wmain(int argc,wchar_t** argv){
    _set_error_mode(_OUT_TO_STDERR);setvbuf(stdout,nullptr,_IONBF,0);
    assert(argc==5 && !IsUserAnAdmin());
    Path modern=argv[1],lab=argv[2],old=argv[3],oldSetup=argv[4];
    Path root=fs::current_path()/L"probe-version";
    auto paths=members(root/L"Official");
    fs::create_directories(paths[5].parent_path());
    Fileset current={modern/L"basic/obj/HubInstall.exe",Path(__FILE__).parent_path().parent_path()/L"Apply.ps1",lab/L"Store.ps1",lab/L"HubNode.exe",
        lab/L"Driver/HubIdd.inf",lab/L"Driver/HubIdd.dll",lab/L"Driver/hubidd.cat",modern/L"HubDisplay/HubDisplay.exe"};
    Fileset prior={oldSetup,{},{},old/L"Display-Lab/HubNode.exe",{},old/L"Display-Lab/Driver/HubIdd.dll",{},
        old/L"HubDisplay/HubDisplay.exe"};
    for(unsigned i=0;i<8;++i)fs::copy_file(current[i],paths[i]);
    assert(platform(false) && displayVersions(paths));
    printf("platform=%d package=%d\n",platform(false),int(Bundle(root).check()));
    assert(Bundle(root).check()==Package::unavailable);
    auto music=modern/L"HubDisplay/Music/HubMusic.exe";
    assert(currentVersionOf(music,MAKELONG(26,2),0) && !currentVersion(music));
    for(int i:{0,3,5,7}){
        assert(currentVersion(paths[i]) && currentVersionOf(paths[i],65536,1048576));
        assert(currentVersionOf(prior[i],65536,917504));
        fs::remove(paths[i]);
        assert(Bundle(root).check()==Package::incomplete && !displayVersions(paths));
        fs::copy_file(prior[i],paths[i]);assert(!displayVersions(paths));
        fs::copy_file(music,paths[i],fs::copy_options::overwrite_existing);
        assert(!displayVersions(paths));
        fs::copy_file(current[i],paths[i],fs::copy_options::overwrite_existing);
        assert(displayVersions(paths));
        printf("PE %ls 1.0.16.0 MS=65536 LS=1048576 PASS missing=reject old14=reject wrong2.26=reject restore=pass\n",paths[i].filename().c_str());
    }
    fs::rename(root/L"Official/Driver",root/L"Official/Other");
    assert(Bundle(root).check()==Package::incomplete);
    puts("PASS real PE x4, wrong directory rejected, empty release unavailable, HubMusic independent");
}