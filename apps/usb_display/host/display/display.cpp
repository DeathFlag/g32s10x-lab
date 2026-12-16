#define WINRT_NO_SOURCE_LOCATION
#include "video.hpp"
#include "broker.hpp"
#include "tray.hpp"
#include <shellapi.h>
#include <fstream>
#include <mutex>
#include <filesystem>
#include <iostream>
#ifdef HUB_LAB
#include "test_window.hpp"
#endif
using namespace hub;
#include "desktop.hpp"
Owner waitingFor(Stage s) {
    switch (s) {
    case Stage::initializing: return Owner::initializing;
    case Stage::initFailed: return Owner::initFailed;
    case Stage::reporting: return Owner::reporting;
    case Stage::reportFailed: return Owner::reportFailed;
    case Stage::awaitingMode: return Owner::mode;
    case Stage::disabled: return Owner::disabled;
    case Stage::awaitingChain: return Owner::chain;
    case Stage::chainFailed: return Owner::chainFailed;
    default: return Owner::first;
    }
}
bool failedStage(Stage s) {
    return s == Stage::initFailed || s == Stage::reportFailed || s == Stage::chainFailed;
}
// Only the header is requested while parked. Keep the monitor stable, without
// reserving MI_00, holding a music session or stealing a disabled display.
template<class Stop, class Present, class Log>
bool watchDriver(Desktop& desk, Stop stop, Present present, Log note) {
    DWORD delay = 400;
    while (!stop()) {
        if (!present()) return false;
        desk.fetch(true);
        auto& f = *desk.image;
        if (f.stage == Stage::ready) return true;
        owner = failedStage(f.stage) || f.stage == Stage::disabled ? waitingFor(f.stage) : Owner::timeout;
        note("watch", unsigned(f.stage), unsigned(f.error), f.epoch, delay);
        for (DWORD i = 0; i < delay && !stop(); i += 50) Sleep(50);
        delay = std::min(1200UL, delay * 2);
    }
    return false;
}
template<class Source, class BrokerType, class Stop, class Log>
bool stream(Source& desk, Wire& port, Video& video, BrokerType& broker, Stop stop, Log note,
            HANDLE timer = nullptr, MirrorProgress* progress = nullptr) {
    double next = 0, report = 0, since = seconds(), lastWrite = 0;
    unsigned missed = 0, empty = 0;
    // Only a validated desktop frame ends a wait, even while music owns the page.
    // Track repaint latency independently from the continuous absence of pixels.
    double waitingSince = since;
    bool haveFrame = false, sent = false;
    auto stage = Stage::initializing;
    ULONG epoch = 0;
    while (!stop() && !port.busy) {
        bool wasMusic = port.music;
        auto oldAngle = port.rotation;
        for (int k = 0; k < 12; k++) {
            BYTE b[7]{};
            if (!port.read(b, 0)) {
                if (GetLastError() == ERROR_DEVICE_NOT_CONNECTED) throw E_HANDLE;
                break;
            }
            port.notice(b);
        }
        broker.step();
        if (port.busy || (video.mirror && !port.automatic) || stop()) break;
        if (oldAngle != port.rotation) video.repaint = true;
        if (wasMusic != port.music) {
            note("page", port.music);
            video.repaint = true;
            if (!port.music) {
                since = seconds();
                // The native extension stays completely silent on the music
                // page. Renew its configuration if the receiver could expire.
                if (!video.mirror && sent && since-video.pan>=2.) {
                    sent=false;
                    video.base=0;
                    wroteFrame=false;
                }
            }
        }
        double now = seconds();
        if (now < next) {
            // A coarse Sleep(2) can turn a 21 ms target into two 15.6 ms ticks.
            // Use a local one-shot timer and keep servicing control traffic.
            LARGE_INTEGER due{};
            due.QuadPart = -std::max(1LL, LONGLONG(std::min(next - now, .006) * 1e7));
            if (timer && SetWaitableTimer(timer, &due, 0, nullptr, nullptr, FALSE))
                WaitForSingleObject(timer, 10);
            else
                Sleep(2);
            continue;
        }
        if (next && now - next >= video.interval)
            missed += unsigned((now - next) / video.interval);
        next = (next && now - next < video.interval / 2 ? next : now) + video.interval;
        bool fresh = desk.fetch();
        if(stop())break;
        if (!fresh) ++empty;
        auto& f = *desk.image;
        if (epoch != f.epoch || stage != f.stage) {
            if (epoch != f.epoch || f.stage != Stage::ready) {
                if(progress) progress->frame=FrameProgress::waiting;
                else {wroteFrame=false;gotFrame=false;}
                if (sent) since = now;
                sent = false;
                video.invalidate();
            }
            epoch = f.epoch;
            stage = f.stage;
            note("driver", unsigned(stage), unsigned(f.error), epoch, f.sequence);
        }
        if (fresh) {
            haveFrame=true;
            if(!progress) gotFrame=true;
            else if(!sent) progress->frame=FrameProgress::received;
        }
        if (stage != Stage::ready) {
            if (haveFrame) {
                haveFrame = false;
                waitingSince = now;
            }
            const double waiting = now - waitingSince;
            owner = waitingFor(stage);
            if (failedStage(stage) || stage == Stage::disabled || waiting >= 8.0) {
                if (!failedStage(stage) && stage != Stage::disabled) owner = Owner::timeout;
                note("park", unsigned(stage), unsigned(f.error), epoch, waiting, empty);
                return true;
            }
            // Back off if startup is slow. Stay well inside the 2.8 s lease.
            if (waiting > 1) next = now + (waiting > 4 ? .20 : .08);
            if (video.mirror) next=std::min(next,waitingSince+8.0);
        } else if (port.music) {
            // Pause pixels, keep the current authorized baseline alive.
            if (video.mirror && sent && now-video.pan>=.24) video.keep();
            if(progress) progress->frame=FrameProgress::music;
            owner = Owner::music;
            video.repaint = true;
        } else if (desk.req.last) {
            if (!sent) {
                owner = Owner::writing;
                note("first-buffer", epoch, f.sequence, now - since);
                video.config();
            }
            auto before = video.seq;
            if (fresh || video.repaint || !video.base)
                video.submit(f);
            else if (sent && now - video.pan >= .24)
                video.keep();
            if (video.seq != before) {
                lastWrite = seconds();
                if(video.mirror)note("frame-complete",video.seq,video.bytes,video.jpegs,video.raw,video.patches);
                if (!sent) note("first-usb", epoch, f.sequence, video.seq, lastWrite - since);
                sent = true;
                if(progress) progress->frame=FrameProgress::written;
                else wroteFrame=true;
            }
            if (sent)
                owner = now - lastWrite > .5 ? Owner::stationary :
                    broker.session ? Owner::shared : Owner::desktop;
        }
        if (now - report >= 1.0) {
            note("sample", video.seq, video.jpegs, video.raw, video.patches, video.bytes,
                 video.quality, video.slowed, missed, empty, f.dropped,
                 video.duplicate, port.music, broker.opens, broker.accepted, broker.rejected,
                 broker.generation, desk.req.last, video.interval, epoch, unsigned(stage), unsigned(owner.load()));
            report = now;
        }
    }
    return false;
}
#if !defined(HUB_LAB) && !defined(HUB_STREAM_TEST)
// Source permission is stricter than ownership. A revoked source may not send
// any more video, even when we still own MI_00 for the short cleanup sequence.
template<class Input,class BrokerType,class Stop,class Owns,class Log>
EndReason sendMirror(Input& source,Wire& port,Video& video,BrokerType& broker,
                     Stop stop,Owns owns,Log note,HANDLE timer=nullptr){
    auto target=source.target;
    video.mirror=true;
    target->progress.cleanup=Cleanup::pending;
    double nextCheck=0;
    const auto device=port.usb;
    const auto file=port.file;
    auto exclusive=[&]{
        return port.usb==device && port.file==file && port.automatic && !port.busy && owns();
    };
    auto cancelled=[&]{
        if(!target->live() || stop() || !exclusive())return true;
        if(video.lease.expired(seconds())){
            target->cancel(EndReason::expired);
            return true;
        }
        if(target->chartId && (target->chartId!=chartGuard.current() || !chartGuard.visible())){
            target->cancel(EndReason::lost);
            return true;
        }
        if(seconds()>=nextCheck){
            if(!inputSession()){target->cancel(EndReason::locked);return true;}
            nextCheck=seconds()+.2;
        }
        return false;
    };
    video.allowed=[&]{return !cancelled();};
    try{
        if(!cancelled()){
            source.begin();
            if(stream(source,port,video,broker,cancelled,note,timer,&target->progress))target->cancel(EndReason::timeout);
        }
    }catch(HRESULT h){
        if(h==HRESULT_FROM_WIN32(ERROR_TIMEOUT))target->cancel(EndReason::expired);
        else if(h!=E_ABORT)target->cancel(EndReason::failed);
    }catch(...){target->cancel(EndReason::failed);}
    target->cancel(port.busy?EndReason::busy:!exclusive()?EndReason::lost:EndReason::stopped);
    target->progress.frame=FrameProgress::waiting;
    video.base=0;
    video.repaint=true;
    video.clearing=true;
    video.lease={};
    if(video.lateCompletions)note("late-completion",video.lateCompletions);
    if(target->reason==EndReason::expired)note("expired",video.packets,video.seq);
    const bool failedDuringVideo=video.failed;
    bool visible=video.exposed;
    double until=seconds()+1.2;
    video.allowed=[&]{return exclusive() && seconds()<until;};
    bool written=false;
    if(exclusive() && !video.failed && video.configured){
        try{video.invalidate();written=exclusive() && seconds()<until;}catch(...){}
    }
    video.allowed={};
    target->progress.cleanup=failedDuringVideo?Cleanup::writeFailed:
        written?Cleanup::sent:video.failed?Cleanup::writeFailed:!visible?Cleanup::none:
        seconds()>=until?Cleanup::deadline:Cleanup::incomplete;
    video.configured=video.exposed=false;
    video.pan=0;
    source.close();
    note("retire",visible,written,video.failed);
    return target->reason.load();
}
#endif
// The broker is destroyed before this boundary. Do not invite the independent
// helper back until the exclusive file handle has actually been closed.
void releaseWriter(Wire& port, HANDLE active) {
    port.close();
    wroteFrame=false;
    gotFrame=false;
    ResetEvent(active);
}
#ifndef HUB_STREAM_TEST
int command(const wchar_t* which, bool up) {
    HANDLE h = OpenEventW(EVENT_MODIFY_STATE, FALSE, which);
    if (!h)
        return 2;
    bool ok = up ? SetEvent(h) : ResetEvent(h);
    CloseHandle(h);
    if (!ok)
        return 3;
    if (!wcscmp(which, hold) && up) {
        auto busy=[] {return raised(running) || raised(L"Local\\TheHubClock6");};
        for (int i = 0; i < 120 && busy(); i++)
            Sleep(50);
        if (busy())
            return 6;
    }
    return 0;
}
int run(int argc, wchar_t** argv) {
    std::ofstream log;
    bool held=false;
#ifndef HUB_LAB
    bool background=false;
    DWORD previous=0;
#endif
    std::filesystem::path trace;
    for (int i = 1; i < argc; i++) {
        wstring arg = argv[i];
        if (arg == L"--check-usb") {
            Wire probe;
            return probe.connect(true, true); // Identity, AUTO, GUID and exclusive open. No writes.
        }
        if (arg == L"--state" && i + 1 < argc) {
            HWND win = FindWindowW(L"TheHubDesktop6", L"THE HUB Display");
            DWORD pid = 0;
            DWORD_PTR code = 0;
            if (!win || !GetWindowThreadProcessId(win, &pid) || pid != wcstoul(argv[i+1], nullptr, 10)
                || !SendMessageTimeoutW(win, WM_APP + 33, 0, 0, SMTO_ABORTIFHUNG, 1000, &code))
                return 2;
            return int(code);
        }
        if (arg == L"--console")
            return command(hold, true);
        if (arg == L"--resume")
            return command(hold, false);
        if (arg == L"--exit")
            return command(finish, true);
        if (arg == L"--log" && i + 1 < argc)
            trace=argv[++i];
#ifndef HUB_LAB
        else if(arg==L"--chart-only" && i+1<argc){
            SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
            if(!chartGuard.attach(reinterpret_cast<HWND>(_wcstoui64(argv[++i],nullptr,10))))return 5;
        }
        else if(argc==2 && arg==musicSwitch) return musicLogin();
        else if(arg==L"--background" || arg==displaySwitch) background=true;
        else if(arg==L"--held") held=true;
        else if(arg==L"--wait" && i+1<argc) previous=wcstoul(argv[++i],nullptr,10);
#endif
        else
            return 1;
    }
#ifndef HUB_LAB
    if(elevatedProcess() || (previous && !waitPrevious(previous))) return 5;
#endif
    HANDLE single = CreateMutexW(nullptr, FALSE, L"Local\\THE_HUB_Desktop_6");
    if (!single) return 4;
    if (GetLastError()==ERROR_ALREADY_EXISTS) {
        CloseHandle(single);
#ifndef HUB_LAB
        if(wakeExisting(true,background)){
            for(int i=0;i<30;i++){
                if(auto win=FindWindowW(L"TheHubDesktop6",L"THE HUB Display")){
                    DWORD pid=0;
                    GetWindowThreadProcessId(win,&pid);
                    AllowSetForegroundWindow(pid);
                    PostMessageW(win,reveal,0,0);
                    break;
                }
                Sleep(50);
            }
        }
#endif
        return 4;
    }
    if(!trace.empty()) log.open(trace,std::ios::app);
    HANDLE active = CreateEventW(nullptr, TRUE, FALSE, running);
    HANDLE idle = CreateEventW(nullptr, TRUE, FALSE, hold);
    HANDLE stop = CreateEventW(nullptr, TRUE, FALSE, finish);
    if (!active || !idle || !stop)
        return 5;
    if(held) SetEvent(idle);
    auto signaled = [](HANDLE h) { return WaitForSingleObject(h, 0) == WAIT_OBJECT_0; };
    std::mutex traceGuard;
    auto note = [&](auto... values) {
        std::lock_guard lock(traceGuard);
        if (log.is_open()) {
            log << GetTickCount64();
            ((log << ',' << values), ...);
            log << std::endl;
        }
    };
#ifdef HUB_LAB
    CoInitializeEx(nullptr,COINIT_MULTITHREADED);
#else
    RoInitialize(RO_INIT_MULTITHREADED);
#endif
    HANDLE timer = CreateWaitableTimerExW(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION,
                                          TIMER_MODIFY_STATE | SYNCHRONIZE);
    {
#ifndef HUB_LAB
        Controls control{idle,stop};
        if(log.is_open())control.shareEvent=[&](const char* event,unsigned epoch){note(event,epoch);};
        Tray tray(control,active,background);
#endif
        Desktop desk;
        DWORD retry = 500;
        // Bind each fresh trace interval to this sender, even while paused or waiting.
        ULONGLONG nextBeat = 0;
        auto heartbeat = [&] {
            if (log.is_open() && GetTickCount64() >= nextBeat) {
                note("heartbeat", GetCurrentProcessId());
                nextBeat = GetTickCount64() + 1000;
            }
        };
#ifndef HUB_LAB
        Target choice;
        unsigned link=0;
#endif
        auto requested = [&] {
            heartbeat();
#ifndef HUB_LAB
            if(!control.allowVideo || control.servicing || link!=control.generation ||
               choice!=selectedSource(control) || (choice && !choice->live()))return true;
#endif
            return signaled(stop) || signaled(idle);
        };
        while (!signaled(stop)) {
            heartbeat();
#ifndef HUB_LAB
            choice=selectedSource(control);link=choice?choice->link:control.generation.load();
            if(choice && requested()){
                endSharing(control,choice,EndReason::lost);
                continue;
            }
#endif
            if (signaled(idle)) {
                desk.withdraw();
                owner = Owner::console;
                ResetEvent(active);
                WaitForSingleObject(stop, 180);
                continue;
            }
#ifndef HUB_LAB
            if(!control.allowVideo){
                desk.withdraw();
                owner=Owner::waiting;
                ResetEvent(active);
                WaitForSingleObject(stop,180);
                continue;
            }
#endif
            Wire port;
            bool park = false;
            bool incompatible = false;
            try {
#ifdef HUB_LAB
                if (!desk.open()) {
#else
                if ((!choice && chartGuard.window) || !openSource(desk,control,choice)) {
#endif
                    owner = Owner::waiting;
                    ResetEvent(active);
                    WaitForSingleObject(stop, 1100);
                    continue;
                }
                if(requested()){desk.withdraw();continue;}
                owner = Owner::claiming;
                SetEvent(active);
                int code = port.connect(true, true);
                // Give a direct music writer time to observe the ownership event,
                // clear its session and close the USB handle before taking over.
                if (code == 6 && !requested()) {
                    port.close();
                    WaitForSingleObject(stop, 650);
                    if (!requested()) code = port.connect(true, true);
                }
                if (code == 1) retry = 500;
#ifndef HUB_LAB
                control.bulk=!code?Bulk::opened:code==6?Bulk::busy:code==5?Bulk::missing:Bulk::error;
#endif
                note("connect", code, port.packetSize);
#ifndef HUB_LAB
                if(choice){
                    if(!code && !requested()){
                        if(choice->chartId)note("confirmed-chart",choice->chartId,link);
                        MirrorSource source(choice,port.rotation);
                        Video video(port);
                        Broker broker(port);
                        auto result=sendMirror(source,port,video,broker,requested,
                            [&]{
                                // An orderly pause still holds the exclusive file until
                                // releaseWriter. Never reopen or clear after a takeover.
                                return port.usb && signaled(active) && !port.busy && port.automatic &&
                                    !control.servicing && (link==control.generation || signaled(idle));
                            },note,timer);
                        note("mirror-summary",source.slot->captured.load(),source.converted,video.packets,
                             video.jpegs,video.raw,video.patches,int(choice->progress.cleanup.load()),video.failed);
                        note("mirror-release",int(result),source.slot->error.load(),video.seq,video.bytes);
                    }
                }else
#endif
                if (!code && !requested()) {
                    auto original = port.rotation;
                    Video video(port);
                    {
                        Broker broker(port);
                        park = stream(desk, port, video, broker, requested, note, timer);
                    }
                    note("release", video.seq, port.busy, signaled(idle));
                    if (video.seq) retry = 500;
                    if(!port.busy && !signaled(idle))video.invalidate();
                    if (!port.busy && !signaled(idle) && port.rotation != original && unsigned(video.turn) == port.rotation) {
                        video.write({175, 32, 50, BYTE(original)});
                        video.write({175, 32, 48, BYTE(original)});
                    }
                }
            } catch (HRESULT h) {
                note("fault", unsigned(h), GetLastError());
                incompatible = h == HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH);
                park = false;
            } catch (...) {
                note("exception");
                park = false;
            }
            releaseWriter(port, active);
#ifndef HUB_LAB
            if(control.bulk==Bulk::opened) control.bulk=Bulk::unknown;
            if(choice){
                endSharing(control,choice,control.bulk==Bulk::busy?EndReason::busy:EndReason::lost);
                control.bulk=Bulk::unknown;
                choice.reset();owner=Owner::waiting;retry=500;
                continue;
            }
#endif
            if (park && !requested()) {
                try {
                    auto present = [] {
                        GUID hid;
                        HidD_GetHidGuid(&hid);
                        return !pathFor(hid, L"vid_a108&pid_ad13&mi_01").empty();
                    };
                    if (watchDriver(desk, requested, present, note)) {
                        retry = 500;
                        continue;
                    }
                } catch (...) {
                    note("watch-failed");
                }
            }
            owner = port.busy ? Owner::console : incompatible ? Owner::incompatible : Owner::retry;
            // Short USB faults use the driver's remaining lease, never its cached pixels.
            if (!requested() && !port.busy && !park) desk.live = false;
            desk.withdraw();
            for (DWORD i = 0; i < retry && !requested(); i += 50)
                WaitForSingleObject(stop, 50);
            retry = std::min(8000UL, retry * 2);
        }
    }
    ResetEvent(active);
    if (timer) CloseHandle(timer);
#ifdef HUB_LAB
    CoUninitialize();
#else
    RoUninitialize();
#endif
    CloseHandle(stop);
    CloseHandle(idle);
    CloseHandle(active);
    CloseHandle(single);
    return 0;
}
int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR, int) {
    int argc = 0;
    auto argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    int rc = run(argc, argv);
    LocalFree(argv);
    return rc;
}
#endif
