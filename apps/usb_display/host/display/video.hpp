#pragma once
#include "wire.hpp"
#include <winioctl.h>
#include "panel.hpp"
#include <wincodec.h>
#include <wrl/client.h>
#include <algorithm>
#include <memory>
#include <stdexcept>
#include <functional>
#include <atomic>
#include <utility>
#pragma comment(lib, "windowscodecs")
namespace hub {
using namespace panel;
using Microsoft::WRL::ComPtr;
inline void check(HRESULT hr) {
    if (FAILED(hr))
        throw hr;
}
inline double seconds() {
    LARGE_INTEGER v, f;
    QueryPerformanceCounter(&v);
    QueryPerformanceFrequency(&f);
    return double(v.QuadPart) / double(f.QuadPart);
}
struct Encoder {
    ComPtr<IWICImagingFactory> factory;
    Bytes input = Bytes(N * 3);
    Encoder() {
        check(
            CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory)));
    }
    Bytes jpeg(const ULONG* pixels, int q) {
        // Convert RGB to the RGB equivalent of studio-range BT.601 YCbCr.
        for (unsigned i = 0; i < N; i++) {
            unsigned c = pixels[i], b = c & 255, g = (c >> 8) & 255, r = (c >> 16) & 255;
            int base = 16 * 255 + 127 - 5 * ((77 * r + 150 * g + 29 * b + 128) >> 8);
            input[i * 3] = BYTE((base + 224 * b) / 255);
            input[i * 3 + 1] = BYTE((base + 224 * g) / 255);
            input[i * 3 + 2] = BYTE((base + 224 * r) / 255);
        }
        for (; q >= 10; q -= 5) {
            ComPtr<IStream> stream;
            check(CreateStreamOnHGlobal(nullptr, TRUE, &stream));
            ComPtr<IWICBitmapEncoder> enc;
            check(factory->CreateEncoder(GUID_ContainerFormatJpeg, nullptr, &enc));
            check(enc->Initialize(stream.Get(), WICBitmapEncoderNoCache));
            ComPtr<IWICBitmapFrameEncode> frame;
            ComPtr<IPropertyBag2> bag;
            check(enc->CreateNewFrame(&frame, &bag));
            PROPBAG2 props[2]{};
            props[0].pstrName = const_cast<wchar_t*>(L"ImageQuality");
            props[1].pstrName = const_cast<wchar_t*>(L"JpegYCrCbSubsampling");
            VARIANT v[2]{};
            v[0].vt = VT_R4;
            v[0].fltVal = q / 100.f;
            v[1].vt = VT_UI1;
            v[1].bVal = WICJpegYCrCbSubsampling420;
            check(bag->Write(2, props, v));
            check(frame->Initialize(bag.Get()));
            check(frame->SetSize(W, H));
            WICPixelFormatGUID fmt = GUID_WICPixelFormat24bppBGR;
            check(frame->SetPixelFormat(&fmt));
            if (fmt != GUID_WICPixelFormat24bppBGR)
                throw E_FAIL;
            check(frame->WritePixels(H, W * 3, UINT(input.size()), input.data()));
            check(frame->Commit());
            check(enc->Commit());
            STATSTG st{};
            check(stream->Stat(&st, STATFLAG_NONAME));
            if (st.cbSize.QuadPart > 524288)
                continue;
            Bytes out(st.cbSize.LowPart);
            ULONG n = 0;
            check(stream->Seek({}, STREAM_SEEK_SET, nullptr));
            check(stream->Read(out.data(), ULONG(out.size()), &n));
            if (n != out.size() || n < 4)
                throw E_FAIL;
            return out;
        }
        throw E_FAIL;
    }
};
inline void big(Bytes& b, ULONG n, int len) {
    while (len)
        b.push_back(BYTE(n >> (8 * --len)));
}
// Owned by a single authorization. A late completion can only publish
// into that authorization, never into the next selection.
enum class FrameProgress { waiting, received, written, music };
enum class Cleanup { none, pending, sent, incomplete, deadline, writeFailed };
struct MirrorProgress {
    std::atomic<FrameProgress> frame{};
    std::atomic<Cleanup> cleanup{};
};
// A USB completion is not a panel ACK. Use the start of the last
// successfully written PAN as the earliest possible receiver refresh.
// Allow 500 ms for in-flight I/O and scheduling inside the 2500 ms limit.
struct MirrorLease {
    static constexpr double limit=2.0;
    double start=0;
    bool armed=false;
    bool expired(double now) const {return armed && (now<start || now-start>=limit);}
    void arm(double when){start=when;armed=true;}
};
struct Video {
    MirrorLease lease;
    bool clearing=false;
    unsigned lateCompletions=0;
    Wire& port;
    Encoder encoder;
    std::vector<ULONG> last = std::vector<ULONG>(N), next = std::vector<ULONG>(N);
    ULONG seq = 0, base = 0;
    double changed = 0, pan = 0, key = 0, interval = 1. / 47;
    int quality = 90, turn = -1;
    bool repaint = true;
    unsigned long long bytes = 0, jpegs = 0, raw = 0, patches = 0, duplicate = 0, slowed = 0;
    explicit Video(Wire& p) : port(p) {
        if (p.packetSize == 64) {
            quality = 75;
            interval = 1. / 25;
        }
    }
    // One outstanding packet. Retain storage if a broken USB stack fails to
    // acknowledge cancellation. Never queue another packet on that file.
    struct Transfer {
        OVERLAPPED ov{};
        Bytes packet;
        Transfer(){ov.hEvent=CreateEventW(nullptr,TRUE,FALSE,nullptr);}
        ~Transfer(){if(ov.hEvent)CloseHandle(ov.hEvent);}
    };
    // Confined to the single sender thread. A delayed completion cannot
    // address a new session. Allow at most one quarantined operation.
    static inline Transfer* retired=nullptr;
    std::unique_ptr<Transfer> io=std::make_unique<Transfer>();
    std::function<bool()> allowed;
    bool failed=false, exposed=false, mirror=false;
    double writeMs=0,encodeMs=0;
    unsigned packets=0;
    void write(const Bytes& v) {
        if(failed || port.busy || (allowed && !allowed())) throw E_ABORT;
        if(retired){
            if(WaitForSingleObject(retired->ov.hEvent,0)!=WAIT_OBJECT_0)throw E_HANDLE;
            delete std::exchange(retired,nullptr);
        }
        auto begin=seconds();
        auto& op=io->ov;
        HANDLE event=op.hEvent;
        if(!event)throw E_HANDLE;
        op={};op.hEvent=event;
        ResetEvent(event);
        io->packet=v;
        if(allowed && !allowed())throw E_ABORT;
        const bool panPacket=v.size()==2 && v[1]==102;
        const bool opening=v.size()==4 && v[1]==32 && v[2]==31 && v[3]==1;
        const double submitted=seconds();
        if(mirror && !clearing && lease.expired(submitted))throw HRESULT_FROM_WIN32(ERROR_TIMEOUT);
        if(panPacket)exposed=true;
        ULONG n=0;
        bool ok=WinUsb_WritePipe(port.usb,1,io->packet.data(),ULONG(v.size()),&n,&op)!=FALSE;
        if(!ok && GetLastError()==ERROR_IO_PENDING){
            while(WaitForSingleObject(event,10)==WAIT_TIMEOUT && seconds()-begin<.45 &&
                  (!allowed || allowed())){}
            if(WaitForSingleObject(event,0)!=WAIT_OBJECT_0){
                CancelIoEx(port.file,&op);
                if(WaitForSingleObject(event,200)!=WAIT_OBJECT_0){
                    // The kernel may still own both addresses. No further transfers on this handle.
                    retired=io.release();failed=true;throw E_HANDLE;
                }
            }
            ok=WinUsb_GetOverlappedResult(port.usb,&op,&n,FALSE)!=FALSE;
            if(!ok && GetLastError()==ERROR_OPERATION_ABORTED && allowed && !allowed())throw E_ABORT;
        }
        if(!ok || n!=v.size()){failed=true;throw E_HANDLE;}
        writeMs+=(seconds()-begin)*1000;++packets;
        bytes+=n;
        if(mirror && !clearing){
            // Recheck the old deadline before accepting a late completion,
            // including synchronous returns after a scheduler stall.
            const double completed=seconds();
            if(lease.expired(completed) || completed-submitted>=MirrorLease::limit){
                ++lateCompletions;
                throw HRESULT_FROM_WIN32(ERROR_TIMEOUT);
            }
            if(opening || panPacket)lease.arm(submitted);
        }
    }
    bool configured = false;
    void dimensions() {
        BYTE v[] = {4, 1, 224, 3, 86};
        for (BYTE i = 0; i < 5; i++)
            write({175, 32, i, v[i]});
    }
    void config() {
        // Bound initial setup too, including a stall before BLANK_ON.
        if(mirror && !lease.armed)lease.arm(seconds());
        dimensions();
        write({175, 32, 31, 1});
        configured = true;
        Sleep(120);
    }
    void invalidate() {
        base = 0;
        repaint = true;
        if (configured) {
            write({175, 32, 31, 2});
            // Older receivers require HEIGHT_LOW to retire both planes.
            // Keep the six-write sequence compatible with them.
            if(exposed) dimensions();
            exposed=false;
            configured = false;
        }
    }
    void keep() {
        write({175, 102});
        pan = seconds();
    }
    // force=0 AUTO, other modes used only by the measurement program.
    void submit(const Frame& f, int force = 0, int rotation = -1) {
        if (!size(f.width, f.height))
            throw E_INVALIDARG;
        int rot = rotation < 0 ? int((port.rotation & 2) | (f.width == H ? 1 : 0)) : rotation;
        if ((rot & 1) != (f.width == H))
            throw E_INVALIDARG;
        if(mirror && port.rotation!=unsigned(rot))throw E_ABORT;
        if(mirror) turn=rot;
        if (turn != rot || port.rotation != unsigned(rot)) {
            // The standard digitizer uses ui.rotation (0x32). 0x30 alone
            // only records the legacy diagnostic rotation.
            if (port.rotation != unsigned(rot))
                write({175, 32, 50, BYTE(rot)});
            port.rotation = rot;
            write({175, 32, 48, BYTE(rot)});
            turn = rot;
            repaint = true;
        }
        int x0 = W, y0 = H, x1 = 0, y1 = 0;
        double now = seconds();
        for (int y = 0; y < int(H); y++)
            for (int x = 0; x < int(W); x++) {
                unsigned i = y * W + x;
                ULONG c = next[i] = f.pixels[offset(x, y, rot)] & 0xffffff;
                if (last[i] != c) {
                    x0 = std::min(x0, x);
                    y0 = std::min(y0, y);
                    x1 = std::max(x1, x + 1);
                    y1 = std::max(y1, y + 1);
                }
            }
        bool diff = x0 < x1;
        if (diff || repaint)
            changed = now;
        if (!force && !repaint && !diff && (base || now - changed < .30)) {
            if (now - pan >= .24)
                keep();
            ++duplicate;
            return;
        }
        bool partial = diff && unsigned((x1 - x0) * (y1 - y0)) * 5 < N && !repaint;
        bool jpg = force == 3 || (!force && (repaint || (diff && !partial)));
        bool rect = !force && partial && base && now - key < 2.0;
        if (force == 2 && base) {
            rect = true;
            x0 = 192;
            y0 = 396;
            x1 = 288;
            y1 = 460;
        }
        ++seq;
        Bytes header{175, BYTE(rect ? 105 : 104)}, payload;
        if (rect) {
            for (int v : {x0, y0, x1 - x0, y1 - y0})
                big(header, v, 2);
            big(header, base, 4);
        } else {
            header.push_back(jpg ? 3 : 1);
            x0 = y0 = 0;
            x1 = W;
            y1 = H;
        }
        big(header, seq, 4);
        if (jpg)
            payload = encoder.jpeg(next.data(), quality);
        else {
            payload.reserve((x1 - x0) * (y1 - y0) * 2);
            for (int y = y0; y < y1; y++)
                for (int x = x0; x < x1; x++) {
                    auto c = next[y * W + x];
                    unsigned v = ((c >> 8) & 0xf800) | ((c >> 5) & 0x7e0) | ((c >> 3) & 31);
                    payload.push_back(BYTE(v));
                    payload.push_back(BYTE(v >> 8));
                }
        }
        encodeMs+=(seconds()-now)*1000;
        write(header);
        for (unsigned off = 0; off < payload.size();) {
            unsigned n = std::min(131040U, unsigned(payload.size()) - off);
            Bytes part{175, 103};
            big(part, off, 3);
            big(part, n, 3);
            part.insert(part.end(), payload.begin() + off, payload.begin() + off + n);
            if (!(part.size() % port.packetSize))
                part.push_back(0);
            write(part);
            off += n;
        }
        keep();
        last.swap(next);
        base = jpg ? 0 : seq;
        repaint = false;
        if (jpg)
            ++jpegs;
        else if (rect)
            ++patches;
        else {
            ++raw;
            key = pan;
        }
        if (jpg && !force) {
            const bool fs = port.packetSize == 64;
            const double target = fs ? .04 : 1. / 47;
            if (pan - now > interval * 1.15) {
                interval = std::min(.18, (pan - now) * 1.05);
                quality = std::max(fs ? 45 : 70, quality - 5);
                ++slowed;
            } else {
                interval = std::max(target, interval * .985);
                if (seq % 30 == 0)
                    quality = std::min(fs ? 75 : 90, quality + 5);
            }
        }
    }
};
} // namespace hub
