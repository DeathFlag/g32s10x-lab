#include "video.hpp"
#include "broker.hpp"
#include "tray.hpp"
#include <shellapi.h>
#include <fstream>
#include <filesystem>
#include <iostream>
#ifdef HUB_LAB
#include "test_window.hpp"
#endif
using namespace hub;
struct Desktop {
    HANDLE driver = INVALID_HANDLE_VALUE;
    std::unique_ptr<Frame> image = std::make_unique<Frame>();
    Request req{version, board, 0, 0, 0};
    bool live = false;
#ifdef HUB_LAB
    std::unique_ptr<TestWindow> lab;
#endif
    bool open() {
        if (live) return true;
#ifdef HUB_LAB
        if (!lab)
            lab = std::make_unique<TestWindow>();
        return true;
#else
        auto path = pathFor(interfaceId, nullptr);
        if (path.empty())
            return false;
        driver = CreateFileW(path.c_str(), GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE,
                             nullptr, OPEN_EXISTING, 0, nullptr);
        return driver != INVALID_HANDLE_VALUE;
#endif
    }
    void withdraw() {
#ifdef HUB_LAB
        lab.reset();
#endif
        if (driver != INVALID_HANDLE_VALUE) {
            DWORD n = 0;
            if (live)
                DeviceIoControl(driver, panel::offline, &req, sizeof(req), nullptr, 0, &n, nullptr);
            CloseHandle(driver);
            driver = INVALID_HANDLE_VALUE;
        }
        req = {version, board, 0, 0, 0};
        live = false;
    }
    ~Desktop() { withdraw(); }
    bool fetch(bool watch = false) {
        req.watch = watch;
#ifdef HUB_LAB
        image->stage = Stage::ready;
        image->epoch = req.epoch = 1;
        if (!lab->fetch(*image))
            return false;
#else
        DWORD n = 0;
        if (!DeviceIoControl(driver, panel::poll, &req, sizeof(req), image.get(), sizeof(Frame), &n, nullptr)) {
            DWORD error = GetLastError();
            throw HRESULT_FROM_WIN32(error == ERROR_INVALID_PARAMETER ? ERROR_REVISION_MISMATCH : error);
        }
        live = true;
        if ((n != headerBytes && n != sizeof(Frame)) || image->protocol != version ||
            image->stage > Stage::ready || !image->epoch)
            throw HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH);
        if (req.epoch != image->epoch || image->stage != Stage::ready)
            req.last = 0;
        req.epoch = image->epoch;
        if (n == headerBytes) {
            if (!watch && image->stage == Stage::ready && (!req.last || req.last != image->sequence))
                throw E_INVALIDARG;
            return false;
        }
        if (watch || !size(image->width, image->height) || image->stage != Stage::ready ||
            !image->sequence || image->sequence == req.last)
            throw E_INVALIDARG;
#endif
        req.last = image->sequence;
        return true;
    }
};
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
template<class BrokerType, class Stop, class Log>
bool stream(Desktop& desk, Wire& port, Video& video, BrokerType& broker, Stop stop, Log note,
            HANDLE timer = nullptr) {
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
        if (port.busy) break;
        if (oldAngle != port.rotation) video.repaint = true;
        if (wasMusic != port.music) {
            note("page", port.music);
            video.repaint = true;
            if (!port.music) since = seconds();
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
        if (!fresh) ++empty;
        auto& f = *desk.image;
        if (epoch != f.epoch || stage != f.stage) {
            if (epoch != f.epoch || f.stage != Stage::ready) {
                if (sent) since = now;
                sent = false;
                video.invalidate();
            }
            epoch = f.epoch;
            stage = f.stage;
            note("driver", unsigned(stage), unsigned(f.error), epoch, f.sequence);
        }
        if (fresh) haveFrame = true;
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
        } else if (port.music) {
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
                if (!sent) note("first-usb", epoch, f.sequence, video.seq, lastWrite - since);
                sent = true;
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
// The broker is destroyed before this boundary. Do not invite the independent
// helper back until the exclusive file handle has actually been closed.
void releaseWriter(Wire& port, HANDLE active) {
    port.close();
    ResetEvent(active);
}
int command(const wchar_t* which, bool up) {
    HANDLE h = OpenEventW(EVENT_MODIFY_STATE, FALSE, which);
    if (!h)
        return 2;
    bool ok = up ? SetEvent(h) : ResetEvent(h);
    CloseHandle(h);
    if (!ok)
        return 3;
    if (!wcscmp(which, hold) && up) {
        for (int i = 0; i < 120 && raised(running); i++)
            Sleep(50);
        if (raised(running))
            return 6;
    }
    return 0;
}
int run(int argc, wchar_t** argv) {
    std::ofstream log;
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
            log.open(std::filesystem::path(argv[++i]), std::ios::app);
        else
            return 1;
    }
    HANDLE single = CreateMutexW(nullptr, FALSE, L"Local\\THE_HUB_Desktop_6");
    if (!single || GetLastError() == ERROR_ALREADY_EXISTS)
        return 4;
    HANDLE active = CreateEventW(nullptr, TRUE, FALSE, running);
    HANDLE idle = CreateEventW(nullptr, TRUE, FALSE, hold);
    HANDLE stop = CreateEventW(nullptr, TRUE, FALSE, finish);
    if (!active || !idle || !stop)
        return 5;
    auto signaled = [](HANDLE h) { return WaitForSingleObject(h, 0) == WAIT_OBJECT_0; };
    auto note = [&](auto... values) {
        if (log.is_open()) {
            log << GetTickCount64();
            ((log << ',' << values), ...);
            log << std::endl;
        }
    };
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    HANDLE timer = CreateWaitableTimerExW(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION,
                                          TIMER_MODIFY_STATE | SYNCHRONIZE);
    {
#ifndef HUB_LAB
        Tray tray(idle, stop);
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
        auto requested = [&] {
            heartbeat();
            return signaled(stop) || signaled(idle);
        };
        while (!signaled(stop)) {
            heartbeat();
            if (signaled(idle)) {
                desk.withdraw();
                owner = Owner::console;
                ResetEvent(active);
                WaitForSingleObject(stop, 180);
                continue;
            }
            Wire port;
            bool park = false;
            bool incompatible = false;
            try {
                if (!desk.open()) {
                    owner = Owner::waiting;
                    ResetEvent(active);
                    WaitForSingleObject(stop, 1100);
                    continue;
                }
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
                note("connect", code, port.packetSize);
                if (!code && !signaled(idle) && !signaled(stop)) {
                    auto original = port.rotation;
                    Video video(port);
                    {
                        Broker broker(port);
                        park = stream(desk, port, video, broker, requested, note, timer);
                    }
                    note("release", video.seq, port.busy, signaled(idle));
                    if (video.seq) retry = 500;
                    video.invalidate();
                    if (port.rotation != original && unsigned(video.turn) == port.rotation) {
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
    CoUninitialize();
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
