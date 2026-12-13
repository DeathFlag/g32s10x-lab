#pragma once
// Opt-in lab build only. Use a disposable test window on the preexisting MTT
// secondary. No redirection of a primary monitor or a user's other windows.
#include <dwmapi.h>
#pragma comment(lib, "dwmapi")
struct TestWindow {
    HWND win = nullptr;
    RECT area{};
    HDC desktop = nullptr, memory = nullptr;
    HBITMAP bitmap = nullptr;
    HGDIOBJ saved = nullptr;
    void* buffer = nullptr;
    ULONG tick = 0;
    TestWindow() {
        SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
        EnumDisplayMonitors(
            nullptr, nullptr,
            [](HMONITOR m, HDC, LPRECT, LPARAM p) -> BOOL {
                MONITORINFOEXW info{};
                info.cbSize = sizeof(info);
                if (!GetMonitorInfoW(m, &info))
                    return TRUE;
                DISPLAY_DEVICEW id{sizeof(id)};
                auto r = info.rcMonitor;
                if (EnumDisplayDevicesW(info.szDevice, 0, &id, 0)) {
                    wprintf(L"output %ls %ls %ld %ld %ld %ld primary=%d\n", info.szDevice, id.DeviceID,
                            r.left, r.top, r.right, r.bottom, info.dwFlags & 1);
                    if (!(info.dwFlags & 1) && wcsstr(id.DeviceID, L"MTT1337") && r.right - r.left == 480 &&
                        r.bottom - r.top == 854)
                        *reinterpret_cast<RECT*>(p) = r;
                }
                return TRUE;
            },
            LPARAM(&area));
        if (!area.right && !area.left)
            throw E_INVALIDARG;
        win = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_TOPMOST, L"STATIC",
                              L"THE HUB live test", WS_POPUP, 64, 64, 480, 854, nullptr, nullptr,
                              GetModuleHandle(nullptr), nullptr);
        if (!win)
            throw E_FAIL;
        ShowWindow(win, SW_SHOWNOACTIVATE);
        for (int i = 0; i <= 16; i++) {
            SetWindowPos(win, nullptr, 64 + (area.left - 64) * i / 16, 64 + (area.top - 64) * i / 16, 480,
                         854, SWP_NOZORDER | SWP_NOACTIVATE);
            paint();
            Sleep(24);
        }
        desktop = GetDC(nullptr);
        memory = CreateCompatibleDC(desktop);
        BITMAPINFO b{};
        b.bmiHeader = {sizeof(BITMAPINFOHEADER), 480, -854, 1, 32, BI_RGB};
        bitmap = CreateDIBSection(desktop, &b, DIB_RGB_COLORS, &buffer, nullptr, 0);
        if (!bitmap)
            throw E_FAIL;
        saved = SelectObject(memory, bitmap);
        printf("moved 64 64 -> %ld %ld\n", area.left, area.top);
    }
    void paint() {
        MSG msg;
        while (PeekMessage(&msg, nullptr, 0, 0, PM_REMOVE)) {
            TranslateMessage(&msg);
            DispatchMessage(&msg);
        }
        HDC dc = GetDC(win);
        auto fill = [&](int x, int y, int w, int h, COLORREF color) {
            RECT r{x, y, x + w, y + h};
            SetDCBrushColor(dc, color);
            FillRect(dc, &r, (HBRUSH)GetStockObject(DC_BRUSH));
        };
        fill(0, 0, 480, 854, RGB(12, 33, 50));
        for (int n = 0; n < 16; n++) {
            int x = (tick * 5 + n * 53) % 580 - 100;
            fill(x, 130 + 42 * n, 100, 32, RGB(48 + 10 * n, 204, 160));
        }
        wchar_t s[80];
        swprintf_s(s, L"THE HUB   /   Windows    %06lu", tick++);
        SetBkMode(dc, TRANSPARENT);
        SetTextColor(dc, RGB(255, 255, 255));
        TextOutW(dc, 38, 60, s, int(wcslen(s)));
        fill(8, 8, 8, 8, RGB(222, 41, 167));
        ReleaseDC(win, dc);
    }
    bool fetch(panel::Frame& f) {
        paint();
        DwmFlush();
        if (!BitBlt(memory, 0, 0, 480, 854, desktop, area.left, area.top, SRCCOPY | CAPTUREBLT))
            return false;
        GdiFlush();
        auto p = (ULONG*)buffer;
        if ((p[480 * 10 + 10] & 0xffffff) != 0xde29a7)
            return false;
        f.width = 480;
        f.height = 854;
        f.sequence = tick;
        memcpy(f.pixels, p, sizeof f.pixels);
        return true;
    }
    ~TestWindow() {
        SelectObject(memory, saved);
        DeleteObject(bitmap);
        DeleteDC(memory);
        ReleaseDC(nullptr, desktop);
        DestroyWindow(win);
    }
};
