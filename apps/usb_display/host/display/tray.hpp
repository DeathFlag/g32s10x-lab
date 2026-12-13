#pragma once
#include "ipc.hpp"
#include <shellapi.h>
#include <thread>
#include <atomic>

namespace hub {
enum class Owner { waiting, claiming, initializing, initFailed, reporting, reportFailed, mode, disabled,
    chain, chainFailed, first, timeout, writing, desktop, shared, stationary, music, console, retry, incompatible };
inline std::atomic<Owner> owner = Owner::waiting;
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
        return L"等待适配器或 USB 设备";
    }
}
#ifndef HUB_LAB
struct Tray {
    HANDLE idle, stop;
    NOTIFYICONDATAW data{};
    Owner shown = Owner::waiting;
    UINT restart = RegisterWindowMessageW(L"TaskbarCreated");
    std::thread ui;
    void update(DWORD operation) {
        shown = owner.load();
        swprintf_s(data.szTip, L"THE HUB · %ls", label(shown));
        Shell_NotifyIconW(operation, &data);
    }
    static LRESULT CALLBACK proc(HWND win, UINT msg, WPARAM w, LPARAM l) {
        auto self = (Tray*)GetWindowLongPtrW(win, GWLP_USERDATA);
        if (!self)
            return DefWindowProcW(win, msg, w, l);
        if (msg == self->restart && self->restart) {
            self->update(NIM_ADD);
            return 0;
        }
        if (msg == WM_APP + 33)
            return 100 + int(owner.load()); // Read-only status, no pixels or music metadata.
        if (msg == WM_TIMER) {
            if (WaitForSingleObject(self->stop, 0) == WAIT_OBJECT_0)
                DestroyWindow(win);
            else if (self->shown != owner.load())
                self->update(NIM_MODIFY);
            return 0;
        }
        if (msg == WM_APP + 32 && (l == WM_RBUTTONUP || l == WM_LBUTTONUP)) {
            HMENU menu = CreatePopupMenu();
            bool paused = WaitForSingleObject(self->idle, 0) == WAIT_OBJECT_0;
            AppendMenuW(menu, MF_GRAYED, 0, label(owner.load()));
            AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
            AppendMenuW(menu, MF_STRING, 1,
                        paused ? L"恢复副屏（请先关闭旧控制台）" : L"暂停副屏并交给旧控制台");
            AppendMenuW(menu, MF_STRING, 2, L"退出副屏");
            POINT pt;
            GetCursorPos(&pt);
            SetForegroundWindow(win);
            int answer = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON, pt.x, pt.y, 0, win, nullptr);
            DestroyMenu(menu);
            if (answer == 1) {
                if (paused)
                    ResetEvent(self->idle);
                else
                    SetEvent(self->idle);
            }
            if (answer == 2)
                SetEvent(self->stop);
            return 0;
        }
        if (msg == WM_ENDSESSION && w)
            SetEvent(self->stop);
        if (msg == WM_DESTROY) {
            self->update(NIM_DELETE);
            SetEvent(self->stop);
            PostQuitMessage(0);
            return 0;
        }
        return DefWindowProcW(win, msg, w, l);
    }
    void serve() {
        WNDCLASSW cls{};
        cls.hInstance = GetModuleHandleW(nullptr);
        cls.lpfnWndProc = proc;
        cls.lpszClassName = L"TheHubDesktop6";
        RegisterClassW(&cls);
        HWND win = CreateWindowW(cls.lpszClassName, L"THE HUB Display", 0, 0, 0, 0, 0, nullptr, nullptr,
                                 cls.hInstance, nullptr);
        if (!win)
            return;
        SetWindowLongPtrW(win, GWLP_USERDATA, (LONG_PTR)this);
        data.cbSize = sizeof(data);
        data.uID = 1;
        data.hWnd = win;
        data.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP;
        data.uCallbackMessage = WM_APP + 32;
        data.hIcon = LoadIconW(nullptr, IDI_APPLICATION);
        update(NIM_ADD);
        SetTimer(win, 1, 250, nullptr);
        MSG msg;
        while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
    }
    Tray(HANDLE pause, HANDLE shutdown) : idle(pause), stop(shutdown), ui([this] { serve(); }) {}
    ~Tray() {
        SetEvent(stop);
        ui.join();
    }
};
#endif
} // namespace hub
