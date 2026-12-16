#pragma once
#include "ipc.hpp"
#include <shellapi.h>
#include <thread>
#include <atomic>

namespace hub {
enum class Owner { waiting, claiming, initializing, initFailed, reporting, reportFailed, mode, disabled,
    chain, chainFailed, first, timeout, writing, desktop, shared, stationary, music, console, retry, incompatible };
inline std::atomic<Owner> owner = Owner::waiting;
inline std::atomic<bool> gotFrame{},wroteFrame{};
inline const wchar_t* label(Owner v) {
    switch (v) {
    case Owner::initializing: return L"适配器初始化中";
    case Owner::initFailed: return L"适配器初始化失败 · 等待驱动恢复";
    case Owner::reporting: return L"等待显示器上报";
    case Owner::reportFailed: return L"显示器上报失败 · 延时重试";
    case Owner::mode: return L"等待 Windows 确认显示模式";
    case Owner::disabled: return L"Windows 未启用此屏 · 等待用户选择";
    case Owner::chain: return L"已启用 · 等待系统交换链";
    case Owner::chainFailed: return L"交换链失败 · 等待重建";
    case Owner::first: return L"交换链已建立 · 等待首帧";
    case Owner::timeout: return L"首帧超时 · 已释放 USB，等待新帧";
    case Owner::writing: return L"收到首帧 · 正在写入 USB";
    case Owner::stationary: return L"桌面静止 · USB 已写入";
    case Owner::music: return L"音乐页 · 视频暂停";
    case Owner::incompatible: return L"显示协议不匹配 · 请核对驱动版本";
    case Owner::console:
        return L"旧控制台接管中";
    case Owner::desktop:
        return L"桌面帧已写入 USB";
    case Owner::shared:
        return L"桌面帧已写入 USB · 音乐已接入";
    case Owner::claiming:
        return L"等待设备握手";
    case Owner::retry:
        return L"连接中断 · 正在重试";
    default:
        return L"等待系统启用专用适配器";
    }
}
} // namespace hub
#if !defined(HUB_LAB) && !defined(HUB_STREAM_TEST)
#include "music_windows.hpp"
#include "share.hpp"
#include "view.hpp"
#include "connection_help.hpp"
#include <dbt.h>
namespace hub {
inline constexpr UINT reveal=WM_APP+34;
struct Tray {
    SourcePicker picker;
    Controls& c;
    ConnectionHelp help{c};
    HANDLE active;
    bool background,details=false,resident=false;
    WindowState window;
    HWND win{},buttons[End]{};
    double scale=1;
    NOTIFYICONDATAW data{};
    bool trayAvailable=false;
    ULONGLONG trayRetry=0;
    unsigned lastIndicator=~0u;
    UINT restart=RegisterWindowMessageW(L"TaskbarCreated");
    std::atomic<Action> job{};
    std::atomic<Startup> loginRequest{};
    std::atomic<bool> visible{};
    std::thread ui,clock,scan,music;
    Tray(Controls& ctl,HANDLE writer,bool hidden):c(ctl),active(writer),background(hidden),
        ui([this]{serve();}),clock([this]{ClockWorker worker{c};worker.loop();}),scan([this]{inspect();}),
        music([this]{watchMusic();}){}
    ~Tray(){
        SetEvent(c.stop);
        ui.join();clock.join();scan.join();music.join();
    }
    void watchMusic(){
        CoInitializeEx(nullptr,COINIT_MULTITHREADED);
        MusicProcess process;
        musicLoop(c,[]{return GetTickCount64();},
            [&](MusicState request){return inspectMusic(process,request);},
            [&]{return visible.load();});
        CoUninitialize();
    }
    void inspect(){
        CoInitializeEx(nullptr,COINIT_MULTITHREADED);
        Tick next=0;
        while(!c.ended()){
            if(auto seen=loginRequest.exchange(Startup::unknown);seen!=Startup::unknown){
                bool ok=false;
                try{
                    UserFiles files;
                    bool on=seen==Startup::off;
                    if(changeStartup(seen,files.startup(),on))
                        ok=updateRun(files.run,on?std::optional<wstring>(loginCommand(files.self)):std::nullopt)
                            && files.startup()==(on?Startup::on:Startup::off);
                }catch(...){}
                c.update([&](State& s){s.result=ok?-1:27;s.working=false;s.login=Startup::unknown;s.removal={};});
                c.refresh=true;
            }
            if(auto a=job.exchange(Action::none);a!=Action::none){
                int result=13;
                Outcome removal;
                try{
                    WindowsSetup io(c,active);
                    if(io.files.resident){
                        auto path=io.files.original();
                        Bundle original(path.parent_path());
                        if(original.check()==Package::trusted && io.stop() && launch(path,c.paused())){
                            io.leaving=true;SetEvent(c.stop);
                        }
                    }else{
                        result=operate(io,a,true,&removal);
                        if(io.leaving) SetEvent(c.stop);
                    }
                }catch(...){result=22;}
                c.update([&](State& s){s.complete(a,result,removal);});
                c.refresh=true;
            }
            help.inspect();
            bool refresh=c.refresh.exchange(false);
            if(refresh || GetTickCount64()>=next){
                State info{};
                try{
                    UserFiles files;
                    files.inspect(info);
                    if(refresh && !manualOnly){
                        auto base=files.resident?files.original():files.self;
                        Bundle bundle(base.parent_path());
                        info.package=bundle.check();
                    }
                }catch(...){info.package=Package::untrusted;}
                auto status=manualOnly?Adapter::absent:adapter();
                int paths=manualOnly?-1:activePaths();
                c.update([&](State& s){
                    s.login=info.login;s.portable=info.portable;s.deployed=info.deployed;s.localConflict=info.localConflict;
                    s.adapter=status;
                    if(status!=Adapter::absent) s.store=Store::unchecked;
                    s.paths=paths;
                    if(refresh){s.package=manualOnly?Package::absent:info.package;s.publisher=release::publisher;}
                });
                next=GetTickCount64()+(visible?2500:6000);
            }
            c.ended(180);
        }
        CoUninitialize();
    }
    View view(){
        Target target;
        auto s=c.get(&target);
        if(s.mirroring()){
            auto stage=target?target->progress.frame.load():FrameProgress::waiting;
            if(!target || !target->live()){
                s.mirrorName.clear();
                s.mirrorStatus=target?stoppedText(target->reason.load()):L"授权已失效。";
                if(target && target->progress.cleanup!=Cleanup::none)s.previousCleanup=cleanupNotice(target);
                s.first=s.written=false;
                return {s,L"已停止共享",details,resident};
            }
            s.first=s.video() && (stage==FrameProgress::received || stage==FrameProgress::written);
            s.written=s.first && stage==FrameProgress::written;
            return {s,s.bulk==Bulk::busy?L"视频接口忙":stage==FrameProgress::music?L"音乐页 · 视频暂停":
                s.written?L"镜像已写入 USB · 面板待确认":s.first?L"已收到镜像首帧":L"镜像 · 等待设备和首帧",details,resident};
        }
        auto v=owner.load();
        s.first=s.video() && gotFrame;
        s.written=s.first && wroteFrame;
        if(s.video() && s.bulk==Bulk::opened && v==Owner::claiming)
            return {s,L"等待系统启用或首帧",details,resident};
        return {s,label(v),details,resident};
    }
    void icon(DWORD op){
        auto v=view();
        wchar_t text[128]{};
        _snwprintf_s(text,_TRUNCATE,L"THE HUB " HUB_DISPLAY_TEXT L" · %ls · %ls · %ls %ls",usbText(v.s),timeText(v.s).c_str(),
            v.s.mirroring()?v.sender.c_str():!v.s.mirrorStatus.empty()?v.s.mirrorStatus.c_str():manualOnly?mirrorHint(v.s):adapterText(v.s,v.sender.c_str()).c_str(),
            v.s.previousCleanup.c_str());
        if(op==NIM_DELETE){Shell_NotifyIconW(op,&data);return;}
        if(op==NIM_MODIFY){
            if(!trayAvailable){
                if(GetTickCount64()<trayRetry)return;
                op=NIM_ADD;
            }else if(!wcscmp(text,data.szTip))return;
        }
        wcscpy_s(data.szTip,text);
        SetLastError(0);
        trayAvailable=Shell_NotifyIconW(op,&data)!=FALSE;
        DWORD error=GetLastError();
        if(!trayAvailable){
            trayRetry=GetTickCount64()+10000;
            if(c.shareEvent)c.shareEvent("tray-unavailable",error);
            // Keep the stop command reachable even if Explorer denies the icon.
            if(!visible){
                transition(UiCommand::open);
                ShowWindow(win,SW_SHOWMINNOACTIVE);
            }
        }else if(c.shareEvent)
            c.shareEvent("tray-state",unsigned(v.s.mirroring())+2*unsigned(v.s.first)+4*unsigned(v.s.written));
    }
    void layout(UINT dpi){
        MONITORINFO mi{sizeof(mi)};
        GetMonitorInfoW(MonitorFromWindow(win,MONITOR_DEFAULTTONEAREST),&mi);
        auto r=mi.rcWork;
        scale=std::min({double(dpi)/96,(r.right-r.left-20.0)/pageW,(r.bottom-r.top-70.0)/pageH});
        Canvas grid{nullptr,scale};
        auto frame=grid.rect({0,0,pageW,pageH});
        AdjustWindowRectExForDpi(&frame,DWORD(GetWindowLongPtrW(win,GWL_STYLE)),FALSE,0,dpi);
        int w=frame.right-frame.left,h=frame.bottom-frame.top;
        SetWindowPos(win,nullptr,(r.left+r.right-w)/2,(r.top+r.bottom-h)/2,w,h,SWP_NOZORDER|SWP_NOACTIVATE);
        auto v=view();
        for(int i=Install;i<End;++i){
            auto b=grid.rect(v.item(i).box);
            MoveWindow(buttons[i],b.left,b.top,b.right-b.left,b.bottom-b.top,FALSE);
        }
    }
    void sync(){
        auto v=view();
        for(int i=Install;i<End;i++){
            auto a=v.item(i);
            wchar_t buf[64]{};
            GetWindowTextW(buttons[i],buf,64);
            if(a.name!=buf) SetWindowTextW(buttons[i],a.name.c_str());
            EnableWindow(buttons[i],a.enabled);
            ShowWindow(buttons[i],a.visible?SW_SHOWNA:SW_HIDE);
            InvalidateRect(buttons[i],nullptr,FALSE);
        }
        InvalidateRect(win,nullptr,FALSE);
    }
    bool checkExit(bool request){
        State::Exit decision{};
        bool pending=false;
        wstring outcome;
        c.update([&](State& s){
            decision=window.pollExit(s,GetTickCount64(),request);
            pending=s.quitTimedOut;
            if(decision==State::Exit::retry && !pending) outcome=s.failureDialog();
        });
        if(decision==State::Exit::retry){
            show();
            MessageBoxW(win,pending?L"已取消退出。音乐操作尚未确认，请在音乐空间等待结果。":
                        outcome.c_str(),
                        L"THE HUB",MB_OK|MB_ICONWARNING);
            sync(); // The worker may have finished while the dialog was open.
        }
        return decision==State::Exit::done;
    }
    void transition(UiCommand cmd){
        window.paused=c.paused();
        if(cmd==UiCommand::quit) checkExit(true);
        else window.apply(cmd);
        visible=window.visible;
        if(cmd==UiCommand::pause || cmd==UiCommand::resume){
            if(window.paused) SetEvent(c.idle); else ResetEvent(c.idle);
            ++c.generation;
        }
        if(window.exiting) SetEvent(c.stop);
    }
    void show(){
        transition(UiCommand::open);
        sync();
        ShowWindow(win,SW_RESTORE);
        SetForegroundWindow(win);
        SetFocus(buttons[Retry]);
    }
    void copy(){
        auto v=view();
        auto text=summary(v.s,v.sender.c_str());
        if(!OpenClipboard(win)) return;
        auto size=(text.size()+1)*sizeof(wchar_t);
        auto m=GlobalAlloc(GMEM_MOVEABLE,size);
        if(auto p=GlobalLock(m)){
            memcpy(p,text.c_str(),size);GlobalUnlock(m);
            if(EmptyClipboard() && SetClipboardData(CF_UNICODETEXT,m)) m=nullptr;
        }
        if(m) GlobalFree(m);
        CloseClipboard();
    }
    void action(int id){
        auto v=view();
        if(!v.item(id).enabled) return;
        if(auto cmd=v.musicAction(id);cmd!=MusicCommand::none){
            if((cmd==MusicCommand::start || cmd==MusicCommand::enable) &&
               MessageBoxW(win,L"助手只支持网易云音乐，曲目同步需要 WinUSB。默认联网补充封面和歌词，可在助手托盘关闭。不会打开播放器或启用电脑回采。是否继续？",
                   cmd==MusicCommand::start?L"启动音乐助手":L"下次登录时启动音乐助手",
                   MB_YESNO|MB_DEFBUTTON2|MB_ICONINFORMATION)!=IDYES) return;
            if(cmd==MusicCommand::stop &&
               MessageBoxW(win,L"确认退出当前助手？这也会停止独立启动的同一实例，保留下次登录选择。",
                   L"停止音乐助手",MB_YESNO|MB_DEFBUTTON2|MB_ICONQUESTION)!=IDYES) return;
            c.update([&](State& s){if(!c.ended()) v.chooseMusic(id,s);});
        }
        if(id==Help || id==Guide) help.show(win,id==Guide);
        if(id==Install || id==Remove){
            Action a=v.maintenance(id);
            if(!resident && a!=Action::install && MessageBoxW(win,a==Action::remove?
                L"核查并卸载本套件的专用适配器、仓库残包、本用户发送端及显示自启项？音乐助手不受影响。可能移动窗口或需要重启。":
                L"处理未完成的安装，恢复本用户发送端或配套设备？可能移动窗口或需要重启。",
                L"THE HUB",MB_YESNO|MB_DEFBUTTON2|MB_ICONWARNING)!=IDYES) return;
            c.update([](State& s){s.working=true;});
            job=a;
        }
        if(id==Retry || id==Skip){
            c.update([&](State& s){s.skipped=id==Skip;s.result=-1;});
            if(id==Retry){c.refresh=true;c.rescan=true;if(help.popup)help.check();}
        }
        if(id==Adjust) c.update([](State& s){s.adjust();});
        if(id==Detail) details=!details;
        if(id==Copy) copy();
        if(id==Login){
            c.update([](State& s){s.login=Startup::unknown;s.working=true;});
            loginRequest=v.s.login;
        }
        if(id==Pause) transition(c.paused()?UiCommand::resume:UiCommand::pause);
        if(id==Quit) transition(UiCommand::quit);
        sync();
    }
    LRESULT handle(UINT msg,WPARAM w,LPARAM l){
        if(msg==WM_COMMAND && HIWORD(w)==BN_CLICKED && (LOWORD(w)==MirrorSelect || LOWORD(w)==MirrorStop)){
            if(LOWORD(w)==MirrorSelect)picker.choose(win,c);
            else {
                if(c.shareEvent)c.shareEvent("stop-click",picker.epoch);
                picker.cancel(c,EndReason::stopped);
            }
            sync();return 0;
        }
        if(msg==WM_TIMER)picker.poll(win,c);
        if(msg==WM_WTSSESSION_CHANGE && (w==WTS_SESSION_LOCK || w==WTS_SESSION_LOGOFF ||
           w==WTS_CONSOLE_DISCONNECT || w==WTS_REMOTE_DISCONNECT))
            picker.cancel(c,EndReason::locked);
        if(msg==WM_DISPLAYCHANGE || (msg==WM_POWERBROADCAST && w==PBT_APMSUSPEND))
            picker.cancel(c,EndReason::lost);
        if(msg==restart && restart){icon(NIM_ADD);return 0;}
        switch(msg){
        case WM_APP+33:return 100+int(owner.load());
        case reveal:show();return 0;
        case WM_CLOSE:
            if(trayAvailable){transition(UiCommand::hide);ShowWindow(win,SW_HIDE);}
            else ShowWindow(win,SW_MINIMIZE);
            return 0;
        case WM_DESTROY:if(picker.registered){WTSUnRegisterSessionNotification(win);picker.registered=false;}icon(NIM_DELETE);SetEvent(c.stop);PostQuitMessage(0);return 0;
        case WM_ENDSESSION:if(w) SetEvent(c.stop);return 0;
        case WM_POWERBROADCAST:
            if(w==PBT_APMRESUMEAUTOMATIC || w==PBT_APMRESUMESUSPEND){++c.generation;c.changed=true;}
            return TRUE;
        case WM_SETTINGCHANGE:if(l && !wcscmp((LPCWSTR)l,L"TimeZoneInformation")) c.changed=true;break;
        case WM_TIMECHANGE:c.changed=true;return 0;
        case WM_DEVICECHANGE:
            c.rescan=true;
            if(w==DBT_DEVICEREMOVECOMPLETE && l){
                auto p=(DEV_BROADCAST_DEVICEINTERFACE_W*)l;
                if(p->dbcc_devicetype==DBT_DEVTYP_DEVICEINTERFACE){
                    wstring id=p->dbcc_name;CharLowerBuffW(id.data(),DWORD(id.size()));
                    if(id.find(L"vid_a108&pid_ad13&mi_01")!=wstring::npos){++c.generation;c.allowVideo=false;}
                }
            }
            break;
        case WM_DPICHANGED:layout(HIWORD(w));sync();return 0;
        case WM_TIMER:
            if(!c.ended() && checkExit(false)){
                visible=false;
                SetEvent(c.stop);
            }
            if(c.ended()) DestroyWindow(win);
            else{icon(NIM_MODIFY);if(visible) sync();}
            return 0;
        case WM_COMMAND:
            if(LOWORD(w)>=Install && LOWORD(w)<End && HIWORD(w)==BN_CLICKED) action(LOWORD(w));
            if(LOWORD(w)==IDCANCEL) SendMessageW(win,WM_CLOSE,0,0);
            return 0;
        case WM_APP+32:
            if(l==WM_LBUTTONUP) show();
            if(l==WM_RBUTTONUP){
                auto menu=CreatePopupMenu();
                AppendMenuW(menu,MF_STRING,1,L"打开连接中心");
                AppendMenuW(menu,MF_STRING,Pause,c.paused()?L"恢复（请先关闭旧控制台）":L"暂停并交给旧控制台");
                if(view().s.mirroring())AppendMenuW(menu,MF_STRING,MirrorStop,L"停止镜像共享");
                AppendMenuW(menu,MF_STRING,Quit,L"退出连接中心（保留音乐助手）");
                POINT pt{};GetCursorPos(&pt);SetForegroundWindow(win);
                int id=TrackPopupMenu(menu,TPM_RETURNCMD|TPM_RIGHTBUTTON,pt.x,pt.y,0,win,nullptr);
                DestroyMenu(menu);
                if(id==1) show(); else if(id==MirrorStop)SendMessageW(win,WM_COMMAND,MirrorStop,0); else if(id) action(id);
            }
            return 0;
        case WM_DRAWITEM:{
            auto item=(DRAWITEMSTRUCT*)l;
            int i=int(item->CtlID);
            if(i<Install || i>=End) break;
            auto v=view();Canvas canvas{item->hDC,scale};
            auto area=canvas.rect(v.item(i).box);
            int saved=SaveDC(item->hDC);
            SetViewportOrgEx(item->hDC,-area.left,-area.top,nullptr);
            canvas.fill(v.item(i).box, i==Adjust || (i>=MusicStart && i<=MusicLogin)?Canvas::white:Canvas::paper);
            canvas.button(i,v,item->itemState&ODS_FOCUS,item->itemState&ODS_SELECTED);
            RestoreDC(item->hDC,saved);
            return TRUE;
        }
        case WM_PAINT:{
            PAINTSTRUCT ps{};
            auto dc=BeginPaint(win,&ps);
            RECT bounds{};GetClientRect(win,&bounds);
            HDC back=CreateCompatibleDC(dc);
            auto bmp=CreateCompatibleBitmap(dc,bounds.right,bounds.bottom);
            auto old=SelectObject(back,bmp);
            auto panel=view();
            panel.trayAvailable=trayAvailable;
            Canvas{back,scale}.paint(panel);
            auto state=unsigned(panel.s.mirroring())+2*unsigned(panel.s.first)+4*unsigned(panel.s.written);
            if(BitBlt(dc,0,0,bounds.right,bounds.bottom,back,0,0,SRCCOPY) && !trayAvailable &&
               c.shareEvent && state!=lastIndicator && IsWindowVisible(win) && !IsIconic(win)){
                c.shareEvent("taskbar-panel-state",state);
                lastIndicator=state;
            }
            SelectObject(back,old);DeleteObject(bmp);DeleteDC(back);EndPaint(win,&ps);
            return 0;
        }}
        return DefWindowProcW(win,msg,w,l);
    }
    void serve(){
        SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
        try{resident=UserFiles{}.resident;}catch(...){}
        WNDCLASSW cls{};
        cls.hInstance=GetModuleHandleW(nullptr);
        cls.lpfnWndProc=[](HWND h,UINT m,WPARAM w,LPARAM l)->LRESULT{
            auto self=(Tray*)GetWindowLongPtrW(h,GWLP_USERDATA);
            return self?self->handle(m,w,l):DefWindowProcW(h,m,w,l);
        };
        cls.hCursor=LoadCursorW(nullptr,IDC_ARROW);
        cls.lpszClassName=L"TheHubDesktop6";
        RegisterClassW(&cls);
        win=CreateWindowW(cls.lpszClassName,L"THE HUB Display",WS_CAPTION|WS_SYSMENU|WS_MINIMIZEBOX|WS_CLIPCHILDREN,
            CW_USEDEFAULT,CW_USEDEFAULT,580,620,nullptr,nullptr,cls.hInstance,nullptr);
        if(!win){SetEvent(c.stop);return;}
        SetWindowLongPtrW(win,GWLP_USERDATA,(LONG_PTR)this);
        for(int i=Install;i<End;i++)
            buttons[i]=CreateWindowW(L"BUTTON",L"",WS_CHILD|WS_TABSTOP|BS_OWNERDRAW,0,0,1,1,win,
                (HMENU)(INT_PTR)i,cls.hInstance,nullptr);
        layout(GetDpiForWindow(win));
        data.cbSize=sizeof(data);data.uID=1;data.hWnd=win;
        data.uFlags=NIF_ICON|NIF_MESSAGE|NIF_TIP;data.uCallbackMessage=WM_APP+32;
        data.hIcon=LoadIconW(nullptr,IDI_APPLICATION);
        icon(NIM_ADD);
        DEV_BROADCAST_DEVICEINTERFACE_W filter{};
        filter.dbcc_size=sizeof(filter);filter.dbcc_devicetype=DBT_DEVTYP_DEVICEINTERFACE;
        HidD_GetHidGuid(&filter.dbcc_classguid);
        auto notification=RegisterDeviceNotificationW(win,&filter,DEVICE_NOTIFY_WINDOW_HANDLE);
        auto apartment=RoInitialize(RO_INIT_SINGLETHREADED);
        picker.registered=SUCCEEDED(apartment) && WTSRegisterSessionNotification(win,NOTIFY_FOR_THIS_SESSION);
        SetTimer(win,1,400,nullptr);
        if(!background) show();
        MSG msg{};
        while(GetMessageW(&msg,nullptr,0,0)>0){
            if(help.route(msg))continue;
            if(msg.message==WM_KEYDOWN && msg.wParam==VK_TAB){
                int id=view().nextButton(GetDlgCtrlID(msg.hwnd),(GetKeyState(VK_SHIFT)&0x8000)!=0);
                if(id) SetFocus(buttons[id]);
                continue;
            }
            if(msg.message==WM_KEYDOWN && msg.wParam==VK_RETURN && msg.hwnd!=win){
                SendMessageW(msg.hwnd,BM_CLICK,0,0);continue;
            }
            if(!IsDialogMessageW(win,&msg)){TranslateMessage(&msg);DispatchMessageW(&msg);}
        }
        picker.cancel(c,EndReason::stopped);
        if(picker.registered) WTSUnRegisterSessionNotification(win);
        if(SUCCEEDED(apartment))RoUninitialize();
        if(notification) UnregisterDeviceNotification(notification);
    }
};
} // namespace hub
#endif
