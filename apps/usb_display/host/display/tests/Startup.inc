#include "startup.hpp"
static void startupCases(){
    using Role=LoginTarget;
    using Entry=std::optional<wstring>;
    const auto display=Role::center,assistant=Role::assistant;
    for(auto dir:{L"C:\\MusicTools",L"C:\\HubMusic",L"C:\\HubMusic 2.26",
                  L"C:\\音乐 工具\\HubDisplay",L"C:\\HubMusic\\音乐\\HUBDISPLAY 目录"}){
        auto file=std::filesystem::path(dir)/L"HubDisplay.exe";
        Entry run[2];
        wstring command[]={loginCommand(file),musicEntry(file)};
        auto state=[&](int i){
            bool alternate=run[1-i] && alternateRun(i?assistant:display,i?runName:musicRunName,*run[1-i]);
            return i?classifyStartup(run[1],command[1],alternate):displayStartup(run[0],file,{},false,alternate);
        };
        int writes=0;
        auto change=[&](int i,bool on){
            auto old=run[i],other=run[1-i];
            Entry next=on?Entry(command[i]):Entry{};
            assert(changeStartup(on?Startup::off:Startup::on,state(i),on));
            assert(editStartup(old,next,[&]{return run[i];},[&]{++writes;run[i]=next;return true;}));
            assert(run[1-i]==other && state(i)==(on?Startup::on:Startup::off));
        };
        for(int first:{0,1}){
            assert(!run[0] && !run[1] && state(0)==Startup::off && state(1)==Startup::off);
            change(first,true);assert(state(1-first)==Startup::off);
            change(1-first,true);
            assert(state(0)==Startup::on && state(1)==Startup::on);
            change(first,false);assert(state(1-first)==Startup::on);
            change(1-first,false);
            printf("STARTUP dir=%s first=%d isolated_changes=4 foreign=0 restored=off/off\n",utf8(dir).c_str(),first);
        }
        assert(writes==8);
        auto target=std::filesystem::path(L"C:\\本地 用户\\HubDisplay.exe");
        assert(displayStartup(loginCommand(target),file,target,true,false)==Startup::on);
        assert(displayStartup(loginCommand(target),file,target,false,false)==Startup::foreign);
        assert(displayStartup(loginCommand(file),target,file,true,false)==Startup::on);
        assert(displayStartup(loginCommand(file),target,file,false,false)==Startup::foreign);
        assert(classifyStartup(musicEntry(file),musicEntry(target),false)==Startup::foreign);
        for(int i:{0,1}){
            for(auto suffix:{L"--background",L"--background-1.0.12.0",L"--music-login-1.0.12.0",L"--background-1.0.13.0",L"--music-login-1.0.13.0",L"--background-1.0.14.0",L"--music-login-1.0.14.0",L"--music-login-old"}){
                run[i]=L"\""+file.native()+L"\" "+suffix;
                assert(state(i)==Startup::foreign);
            }
            for(int mode:{0,1,2}){
                Entry expected=mode==2?Entry(command[i]):Entry{};
                Entry next=expected?Entry{}:Entry(command[i]);
                run[i]=mode==0?Entry(L"foreign"):expected;
                int attempts=0;
                assert(!editStartup(expected,next,[&]{return run[i];},[&]{
                    ++attempts;run[i]=next;run[i]=L"foreign";return true;
                }));
                assert(run[i]==L"foreign" && attempts==int(mode!=0));
            }
            run[i].reset();
        }
    }
    struct Sample{const wchar_t* cmd;Role role;};
    for(auto sample:{
        Sample{L"\"C:\\HubMusic 2.26\\HUBDISPLAY.exe\" --background-1.0.16.0",display},
        Sample{L"C:\\HubMusic\\Tools.exe --label HubMusic.exe",Role::other},
        Sample{L"\"C:\\HubDisplay\\无关.exe\" --music-login-1.0.16.0",Role::other},
        Sample{L"\"C:\\HubMusic\\HubDisplay.exe\" --log HubMusic.exe",display},
        Sample{L"\"C:\\HubDisplay\\HubDisplay.exe\" --music-login-1.0.16.0 extra",display},
        Sample{L"C:\\HubDisplay.exe --music-login-1.0.12.0",assistant},
        Sample{L"  \"C:\\中 文\\hubdisplay.EXE\" \"--music-login-1.0.16.0\"",assistant},
        Sample{L"\"C:\\外部 目录\\hUbMuSiC.ExE\" --quiet",assistant},
        Sample{L"HubMusic.exe",assistant},
        Sample{L"\"%LOCALAPPDATA%\\HubMusic\\HubDisplay.exe\" --background",display}}){
        assert(startupTarget(sample.cmd)==sample.role);
        for(auto role:{display,assistant}){
            assert(alternateRun(role,L"HubDisplay HubMusic",sample.cmd)==(role==sample.role));
            // A shortcut's display name is immaterial. The stored target and
            // arguments take exactly the same policy path as a Run value.
            assert(alternateStartup(role,sample.cmd)==(role==sample.role));
        }
        printf("TARGET %s role=%d Run+shortcut=protected\n",utf8(sample.cmd).c_str(),int(sample.role));
    }
    assert(shortcutTarget(assistant,L"C:\\外 部\\HubMusic.exe",L"--quiet"));
    assert(shortcutTarget(assistant,L"C:\\HubMusic\\HubDisplay.exe",musicSwitch));
    assert(!shortcutTarget(assistant,L"C:\\HubMusic\\HubDisplay.exe",displaySwitch));
    assert(!shortcutTarget(display,L"C:\\HubMusic\\HubDisplay.exe",musicSwitch));
    assert(!shortcutTarget(assistant,L"C:\\HubMusic\\other.exe",L"HubMusic"));
    assert(shortcutTarget(assistant,L"",L""));
    assert(!alternateRun(assistant,L"the HUB music",L"HubMusic.exe"));
    assert(classifyStartup({},L"",alternateStartup(assistant,L"HubMusic.exe"))==Startup::foreign);
    puts("STARTUP PASS external, renamed shortcut, stale, moved, origin, race before/after");
}
