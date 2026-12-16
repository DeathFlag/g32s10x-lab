#pragma once
#include "video.hpp"
namespace hub {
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
} // namespace hub
