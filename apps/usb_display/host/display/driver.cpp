#define NOMINMAX
#define WIN32_NO_STATUS
#include <windows.h>
#undef WIN32_NO_STATUS
#include <wdf.h>
#include <d3d11.h>
#include <dxgi1_5.h>
#include <iddcx.h>
#include <wrl/client.h>
#include <mutex>
#include <thread>
#include <atomic>
#include "panel.hpp"
#include "lease.hpp"
#include "readback.hpp"
using namespace panel;
using Microsoft::WRL::ComPtr;

struct Adapter {
    IDDCX_ADAPTER adapter{};
    IDDCX_MONITOR monitor{};
    WDFTIMER timer{};
    std::mutex pixels;
    Frame latest{};
    bool unread = false;
    Lease lease;
    // All stream metadata and pixels share one lock. No IddCx calls or joins under it.
    Stage adapterState = Stage::initializing;
    LONG adapterError = 0, chainError = 0;
    bool modeKnown = false, enabled = false, assigned = false;
    unsigned reportDelay = 500, chainDelay = 500;
    ULONGLONG retryReport = 0;
    ULONGLONG failedAt = 0;
    bool restartRequested = false;
    void invalidate() {
        if (!++latest.epoch)
            ++latest.epoch;
        latest.sequence = 0;
        unread = false;
    }
    void setChain(bool on, LONG error = 0) {
        std::lock_guard guard(pixels);
        invalidate();
        assigned = on;
        chainError = error;
    }
    void state(Stage status, LONG error = 0) {
        std::lock_guard guard(pixels);
        adapterState = status;
        adapterError = error;
    }
    void reportFailure(NTSTATUS code) {
        state(Stage::reportFailed, code);
        retryReport = GetTickCount64() + reportDelay;
        reportDelay = minDelay(reportDelay);
    }
    static unsigned minDelay(unsigned delay) { return delay >= 4000 ? 8000 : delay * 2; }
    Stage stage() const {
        if (adapterState != Stage::awaitingMode)
            return adapterState;
        if (!modeKnown)
            return Stage::awaitingMode;
        if (!enabled)
            return Stage::disabled;
        if (chainError)
            return Stage::chainFailed;
        if (!assigned)
            return Stage::awaitingChain;
        return latest.sequence ? Stage::ready : Stage::awaitingFrame;
    }
    std::mutex swaps;
    std::atomic<bool> stop{false};
    std::thread worker;
    void finish() {
        stop = true;
        if (worker.joinable())
            worker.join();
    }
    void join() {
        std::lock_guard guard(swaps);
        finish();
    }
    ~Adapter() { join(); }
    void withdraw() {
        if (monitor) {
            IddCxMonitorDeparture(monitor);
            monitor = nullptr;
        }
        join();
        std::lock_guard guard(pixels);
        invalidate();
        assigned = enabled = modeKnown = false;
        adapterState = Stage::reporting;
        adapterError = chainError = 0;
        chainDelay = 500;
    }
    // The USB process never owns a DXGI resource. The slot is overwritten
    // when the previous image is still waiting for the USB writer.
    HRESULT capture(IDDCX_SWAPCHAIN chain, LUID luid, HANDLE available) {
        ComPtr<IDXGIFactory4> factory;
        ComPtr<IDXGIAdapter> gpu;
        ComPtr<ID3D11Device> device;
        ComPtr<ID3D11DeviceContext> ctx;
        ComPtr<IDXGIDevice> dxgi;
        HRESULT hr = CreateDXGIFactory1(IID_PPV_ARGS(&factory));
        if (SUCCEEDED(hr))
            hr = factory->EnumAdapterByLuid(luid, IID_PPV_ARGS(&gpu));
        if (SUCCEEDED(hr))
            hr = D3D11CreateDevice(gpu.Get(), D3D_DRIVER_TYPE_UNKNOWN, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT,
                                   nullptr, 0, D3D11_SDK_VERSION, &device, nullptr, &ctx);
        if (SUCCEEDED(hr))
            hr = device.As(&dxgi);
        IDARG_IN_SWAPCHAINSETDEVICE set{};
        set.pDevice = dxgi.Get();
        if (SUCCEEDED(hr))
            hr = IddCxSwapChainSetDevice(chain, &set);
        if (FAILED(hr))
            return hr;
        setChain(true);
        ULONGLONG waitingSince = GetTickCount64();
        Readback reader;
        while (!stop) {
            IDARG_OUT_RELEASEANDACQUIREBUFFER buf{};
            hr = IddCxSwapChainReleaseAndAcquireBuffer(chain, &buf);
            if (hr == E_PENDING) {
                // A quiet desktop after the first buffer is valid indefinitely.
                {
                    std::lock_guard guard(pixels);
                    if (latest.sequence || !enabled)
                        waitingSince = GetTickCount64();
                    else if (GetTickCount64() - waitingSince >= 12000)
                        return HRESULT_FROM_WIN32(ERROR_TIMEOUT);
                }
                if (WaitForSingleObject(available, 16) == WAIT_FAILED)
                    return HRESULT_FROM_WIN32(GetLastError());
                continue;
            }
            if (FAILED(hr))
                return hr;
            ComPtr<IDXGIResource> surface;
            surface.Attach(buf.MetaData.pSurface);
            ComPtr<ID3D11Texture2D> tex;
            if (!surface)
                return E_POINTER;
            hr = surface.As(&tex);
            if (SUCCEEDED(hr))
                hr = reader.queue(device.Get(), ctx.Get(), tex.Get());
            surface.Reset();
            tex.Reset();
            if (SUCCEEDED(hr))
                hr = IddCxSwapChainFinishedProcessingFrame(chain);
            if (SUCCEEDED(hr))
                hr = reader.publish(ctx.Get(), pixels, latest, unread);
            if (FAILED(hr))
                return hr;
            waitingSince = GetTickCount64();
            chainDelay = 500;
        }
        return S_OK;
    }
};
struct Context {
    Adapter* state;
    LONG init;
};
WDF_DECLARE_CONTEXT_TYPE_WITH_NAME(Context, getContext)
static Adapter& get(WDFOBJECT o) {
    return *getContext(o)->state;
}
static void timerTick(WDFTIMER timer) {
    auto& a = get(WdfTimerGetParentObject(timer));
    bool online;
    {
        std::lock_guard guard(a.pixels);
        online = a.lease.online(GetTickCount64());
    }
    if (!online && a.monitor)
        a.withdraw();
    if (!a.adapter)
        return;
    LONG init = InterlockedCompareExchange(&getContext(a.adapter)->init, 0, 0);
    if (init != 1) {
        a.state(init < 0 ? Stage::initFailed : Stage::initializing, init);
        // Failed async initialization has no usable adapter or monitor. Ask
        // WDF for one recovery attempt per device lifetime, never in a tight loop.
        if (init < 0 && online && !a.restartRequested) {
            auto now = GetTickCount64();
            if (!a.failedAt)
                a.failedAt = now;
            if (now - a.failedAt >= 15000) {
                a.restartRequested = true;
                WdfDeviceSetFailed((WDFDEVICE)WdfTimerGetParentObject(timer), WdfDeviceFailedAttemptRestart);
            }
        }
        return;
    }
    if (a.monitor || GetTickCount64() < a.retryReport)
        return;
    a.state(Stage::reporting);
    if (!online)
        return;
    IDDCX_MONITOR_INFO m{};
    m.Size = sizeof(m);
    m.MonitorType = DISPLAYCONFIG_OUTPUT_TECHNOLOGY_HDMI;
    m.MonitorDescription.Size = sizeof(m.MonitorDescription);
    m.MonitorDescription.Type = IDDCX_MONITOR_DESCRIPTION_TYPE_EDID;
    // Stable container for A108:AD13/ad100, even across USB port changes.
    m.MonitorContainerId = {0xae11ad13, 0x2688, 0x4a98, {0x85, 0xd1, 0x11, 0xaa, 0x10, 0x8a, 0xd1, 0x00}};
    WDF_OBJECT_ATTRIBUTES attr;
    WDF_OBJECT_ATTRIBUTES_INIT_CONTEXT_TYPE(&attr, Context);
    IDARG_IN_MONITORCREATE in{};
    in.ObjectAttributes = &attr;
    in.pMonitorInfo = &m;
    IDARG_OUT_MONITORCREATE out{};
    NTSTATUS status = IddCxMonitorCreate(a.adapter, &in, &out);
    if (!NT_SUCCESS(status)) {
        a.reportFailure(status);
        return;
    }
    getContext(out.MonitorObject)->state = &a;
    IDARG_OUT_MONITORARRIVAL result{};
    status = IddCxMonitorArrival(out.MonitorObject, &result);
    if (NT_SUCCESS(status)) {
        a.monitor = out.MonitorObject;
        a.reportDelay = 500;
        a.state(Stage::awaitingMode);
    } else {
        WdfObjectDelete((WDFOBJECT)out.MonitorObject);
        a.reportFailure(status);
    }
}
static void control(WDFDEVICE dev, WDFREQUEST request, size_t output, size_t input, ULONG ioctl) {
    auto& a = get(dev);
    DWORD session = 0;
    const ULONG pid = WdfRequestGetRequestorProcessId(request);
    if (!ProcessIdToSessionId(pid, &session) || !session || session != WTSGetActiveConsoleSessionId()) {
        WdfRequestComplete(request, STATUS_ACCESS_DENIED);
        return;
    }
    Request* in = nullptr;
    if (input != sizeof(Request) ||
        !NT_SUCCESS(WdfRequestRetrieveInputBuffer(request, sizeof(Request), (void**)&in, nullptr)) ||
        in->protocol != version || in->serial != board) {
        WdfRequestComplete(request, STATUS_INVALID_PARAMETER);
        return;
    }
    if (ioctl == offline) {
        {
            std::lock_guard guard(a.pixels);
            a.lease.release(pid);
        }
        WdfRequestComplete(request, STATUS_SUCCESS);
        return;
    }
    Frame* out = nullptr;
    if (ioctl != poll || output != sizeof(Frame) ||
        !NT_SUCCESS(WdfRequestRetrieveOutputBuffer(request, sizeof(Frame), (void**)&out, nullptr))) {
        WdfRequestComplete(request, STATUS_INVALID_DEVICE_REQUEST);
        return;
    }
    size_t bytes = 0;
    NTSTATUS result = STATUS_SUCCESS;
    {
        std::lock_guard guard(a.pixels);
        auto now = GetTickCount64();
        bool online = a.lease.online(now);
        if ((in->watch && !online) || !a.lease.accept(pid, now))
            result = STATUS_DEVICE_BUSY;
        else {
            // A new writer must never replay the prior connection's slot.
            if (!online || !in->epoch)
                a.invalidate();
            auto& f = a.latest;
            f.protocol = version;
            f.stage = a.stage();
            f.error = f.stage == Stage::chainFailed ? a.chainError : a.adapterError;
            bool fresh = f.stage == Stage::ready && (f.epoch != in->epoch || f.sequence != in->last);
            bytes = fresh && !in->watch ? sizeof(Frame) : headerBytes;
            memcpy(out, &f, bytes);
            if (bytes == sizeof(Frame))
                a.unread = false;
        }
    }
    WdfRequestCompleteWithInformation(request, result, bytes);
}
static NTSTATUS assign(IDDCX_MONITOR m, const IDARG_IN_SETSWAPCHAIN* in) {
    auto& a = get(m);
    std::lock_guard lock(a.swaps);
    a.finish();
    a.setChain(false);
    a.stop = false;
    try {
        a.worker = std::thread(
            [&a, chain = in->hSwapChain, luid = in->RenderAdapterLuid, event = in->hNextSurfaceAvailable] {
                HRESULT hr = a.capture(chain, luid, event);
                if (FAILED(hr) && !a.stop) {
                    a.setChain(false, hr);
                    // Deletion requests a fresh chain. Limit failure loops without
                    // repeatedly removing the monitor. Unassign interrupts the delay.
                    for (unsigned ms = 0; ms < a.chainDelay && !a.stop; ms += 25)
                        Sleep(25);
                    a.chainDelay = Adapter::minDelay(a.chainDelay);
                }
                WdfObjectDelete((WDFOBJECT)chain);
            });
    } catch (...) {
        a.setChain(false, E_OUTOFMEMORY);
        return STATUS_GRAPHICS_INDIRECT_DISPLAY_ABANDON_SWAPCHAIN;
    }
    return STATUS_SUCCESS;
}
static NTSTATUS unassign(IDDCX_MONITOR m) {
    get(m).join();
    get(m).setChain(false);
    return STATUS_SUCCESS;
}
static NTSTATUS initDone(IDDCX_ADAPTER obj, const IDARG_IN_ADAPTER_INIT_FINISHED* arg) {
    // The asynchronous callback can run before the caller stores the handle.
    InterlockedExchange(&getContext(obj)->init, NT_SUCCESS(arg->AdapterInitStatus) ? 1 : arg->AdapterInitStatus);
    return STATUS_SUCCESS;
}
static NTSTATUS commit(IDDCX_ADAPTER, const IDARG_IN_COMMITMODES* modesIn) {
    for (UINT i = 0; i < modesIn->PathCount; ++i) {
        auto& path = modesIn->pPaths[i];
        auto& a = get(path.MonitorObject);
        std::lock_guard guard(a.pixels);
        bool enabled = (path.Flags & IDDCX_PATH_FLAGS_ACTIVE) != 0;
        if (!enabled || (a.modeKnown && !a.enabled))
            a.invalidate();
        a.modeKnown = true;
        a.enabled = enabled;
    }
    return STATUS_SUCCESS;
}
static NTSTATUS parse(const IDARG_IN_PARSEMONITORDESCRIPTION*, IDARG_OUT_PARSEMONITORDESCRIPTION*) {
    return STATUS_NOT_SUPPORTED;
}
struct Mode {
    UINT w, h, hz;
};
constexpr Mode modes[] = {{W, H, 47}, {W, H, 60}, {W, H, 30}, {H, W, 47}, {H, W, 60}, {H, W, 30}};
static void signal(DISPLAYCONFIG_VIDEO_SIGNAL_INFO& s, Mode m, bool target) {
    s.activeSize = s.totalSize = {m.w, m.h};
    s.vSyncFreq = {m.hz, 1};
    s.hSyncFreq = {m.hz * m.h, 1};
    s.pixelRate = UINT64(m.w) * m.h * m.hz;
    s.AdditionalSignalInfo.vSyncFreqDivider = target ? 1 : 0;
    s.AdditionalSignalInfo.videoStandard = 255;
    s.scanLineOrdering = DISPLAYCONFIG_SCANLINE_ORDERING_PROGRESSIVE;
}
static NTSTATUS defaults(IDDCX_MONITOR, const IDARG_IN_GETDEFAULTDESCRIPTIONMODES* in,
                         IDARG_OUT_GETDEFAULTDESCRIPTIONMODES* out) {
    out->DefaultMonitorModeBufferOutputCount = ARRAYSIZE(modes);
    out->PreferredMonitorModeIdx = 0;
    if (!in->DefaultMonitorModeBufferInputCount)
        return STATUS_SUCCESS;
    if (in->DefaultMonitorModeBufferInputCount < ARRAYSIZE(modes))
        return STATUS_BUFFER_TOO_SMALL;
    for (unsigned i = 0; i < ARRAYSIZE(modes); i++) {
        auto& m = in->pDefaultMonitorModes[i];
        m = {};
        m.Size = sizeof(m);
        m.Origin = IDDCX_MONITOR_MODE_ORIGIN_DRIVER;
        signal(m.MonitorVideoSignalInfo, modes[i], false);
    }
    return STATUS_SUCCESS;
}
static NTSTATUS targets(IDDCX_MONITOR, const IDARG_IN_QUERYTARGETMODES* in, IDARG_OUT_QUERYTARGETMODES* out) {
    out->TargetModeBufferOutputCount = ARRAYSIZE(modes);
    if (!in->TargetModeBufferInputCount)
        return STATUS_SUCCESS;
    if (in->TargetModeBufferInputCount < ARRAYSIZE(modes))
        return STATUS_BUFFER_TOO_SMALL;
    for (unsigned i = 0; i < ARRAYSIZE(modes); i++) {
        auto& m = in->pTargetModes[i];
        m = {};
        m.Size = sizeof(m);
        signal(m.TargetVideoSignalInfo.targetVideoSignalInfo, modes[i], true);
    }
    return STATUS_SUCCESS;
}
static NTSTATUS start(WDFDEVICE dev, WDF_POWER_DEVICE_STATE) {
    auto& a = get(dev);
    if (!a.adapter) {
        IDDCX_ADAPTER_CAPS caps{};
        caps.Size = sizeof(caps);
        caps.MaxMonitorsSupported = 1;
        auto& d = caps.EndPointDiagnostics;
        d.Size = sizeof(d);
        d.TransmissionType = IDDCX_TRANSMISSION_TYPE_WIRED_OTHER;
        d.GammaSupport = IDDCX_FEATURE_IMPLEMENTATION_NONE;
        d.pEndPointFriendlyName = L"THE HUB";
        d.pEndPointManufacturerName = L"G32";
        d.pEndPointModelName = L"AD100";
        IDDCX_ENDPOINT_VERSION ver{};
        ver.Size = sizeof(ver);
        ver.MajorVer = 1;
        d.pHardwareVersion = d.pFirmwareVersion = &ver;
        WDF_OBJECT_ATTRIBUTES attr;
        WDF_OBJECT_ATTRIBUTES_INIT_CONTEXT_TYPE(&attr, Context);
        IDARG_IN_ADAPTER_INIT in{};
        in.WdfDevice = dev;
        in.pCaps = &caps;
        in.ObjectAttributes = &attr;
        IDARG_OUT_ADAPTER_INIT out{};
        NTSTATUS rc = IddCxAdapterInitAsync(&in, &out);
        if (!NT_SUCCESS(rc))
            return rc;
        getContext(out.AdapterObject)->state = &a;
        a.adapter = out.AdapterObject;
    }
    WdfTimerStart(a.timer, WDF_REL_TIMEOUT_IN_MS(200));
    return STATUS_SUCCESS;
}
static NTSTATUS suspendDevice(WDFDEVICE dev, WDF_POWER_DEVICE_STATE) {
    auto& a = get(dev);
    WdfTimerStop(a.timer, TRUE);
    {
        std::lock_guard guard(a.pixels);
        a.lease.clear();
    }
    a.withdraw();
    return STATUS_SUCCESS;
}
static NTSTATUS add(WDFDRIVER, PWDFDEVICE_INIT init) {
    WDF_PNPPOWER_EVENT_CALLBACKS power;
    WDF_PNPPOWER_EVENT_CALLBACKS_INIT(&power);
    power.EvtDeviceD0Entry = start;
    power.EvtDeviceD0Exit = suspendDevice;
    WdfDeviceInitSetPnpPowerEventCallbacks(init, &power);
    IDD_CX_CLIENT_CONFIG cfg;
    IDD_CX_CLIENT_CONFIG_INIT(&cfg);
    cfg.EvtIddCxDeviceIoControl = control;
    cfg.EvtIddCxAdapterInitFinished = initDone;
    cfg.EvtIddCxParseMonitorDescription = parse;
    cfg.EvtIddCxMonitorGetDefaultDescriptionModes = defaults;
    cfg.EvtIddCxMonitorQueryTargetModes = targets;
    cfg.EvtIddCxAdapterCommitModes = commit;
    cfg.EvtIddCxMonitorAssignSwapChain = assign;
    cfg.EvtIddCxMonitorUnassignSwapChain = unassign;
    NTSTATUS rc = IddCxDeviceInitConfig(init, &cfg);
    if (!NT_SUCCESS(rc))
        return rc;
    WDF_OBJECT_ATTRIBUTES attr;
    WDF_OBJECT_ATTRIBUTES_INIT_CONTEXT_TYPE(&attr, Context);
    attr.EvtCleanupCallback = [](WDFOBJECT obj) { delete getContext(obj)->state; };
    WDFDEVICE dev;
    rc = WdfDeviceCreate(&init, &attr, &dev);
    if (!NT_SUCCESS(rc))
        return rc;
    auto a = getContext(dev)->state = new (std::nothrow) Adapter;
    if (!a)
        return STATUS_INSUFFICIENT_RESOURCES;
    rc = IddCxDeviceInitialize(dev);
    if (!NT_SUCCESS(rc))
        return rc;
    WDF_TIMER_CONFIG timer;
    WDF_TIMER_CONFIG_INIT_PERIODIC(&timer, timerTick, 200);
    timer.AutomaticSerialization = FALSE;
    WDF_OBJECT_ATTRIBUTES_INIT(&attr);
    attr.ParentObject = dev;
    rc = WdfTimerCreate(&timer, &attr, &a->timer);
    if (!NT_SUCCESS(rc))
        return rc;
    return WdfDeviceCreateDeviceInterface(dev, &interfaceId, nullptr);
}
extern "C" DRIVER_INITIALIZE DriverEntry;
extern "C" NTSTATUS DriverEntry(PDRIVER_OBJECT obj, PUNICODE_STRING path) {
    WDF_DRIVER_CONFIG c;
    WDF_DRIVER_CONFIG_INIT(&c, add);
    return WdfDriverCreate(obj, path, WDF_NO_OBJECT_ATTRIBUTES, &c, WDF_NO_HANDLE);
}
