#include "video.hpp"
#include "test_window.hpp"
using namespace hub;
int wmain(int argc, wchar_t** args) {
    setvbuf(stdout, nullptr, _IONBF, 0);
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    try {
        Wire wire;
        int code = wire.connect(true, true);
        printf("connect=%d mps=%u auto=%d music=%d\n", code, wire.packetSize, wire.automatic, wire.music);
        if (code)
            return code;
        Video v(wire);
        v.config();
        auto f = std::make_unique<Frame>();
        TestWindow target;
        int misses = 0;
        auto start = seconds(), next = start, report = start;
        while (seconds() - start < (argc > 1 ? _wtoi(args[1]) : 10)) {
            if (seconds() < next) {
                Sleep(1);
                continue;
            }
            next = std::max(seconds(), next) + v.interval;
            if (!target.fetch(*f)) {
                if (++misses > 60)
                    throw E_FAIL;
                continue;
            }
            v.submit(*f);
            if (seconds() - report > 1) {
                report = seconds();
                printf("t=%.3f tick=%lu seq=%lu miss=%d crc=%08x MB=%.3f Q=%d\n", report - start, f->sequence,
                       v.seq, misses, crc(Bytes((BYTE*)f->pixels, (BYTE*)(f->pixels + N))), v.bytes / 1.e6,
                       v.quality);
            }
        }
        v.write({175, 32, 31, 2});
        printf("frames=%lu\n", v.seq);
        return v.seq ? 0 : 12;
    } catch (HRESULT h) {
        printf("hr %08x err=%lu\n", h, GetLastError());
        return 20;
    }
}
