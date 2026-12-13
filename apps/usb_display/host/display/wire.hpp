#pragma once
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <string>
#include <vector>
#include <cstdint>
#include <setupapi.h>
#include <hidsdi.h>
#include <winusb.h>
#include <bcrypt.h>
#pragma comment(lib, "setupapi")
#pragma comment(lib, "hid")
#pragma comment(lib, "winusb")
#pragma comment(lib, "bcrypt")

namespace hub {
using std::wstring;
using Bytes = std::vector<uint8_t>;
inline void append(Bytes& b, uint32_t v) {
    for (int i = 0; i < 4; i++)
        b.push_back(uint8_t(v >> (8 * i)));
}
inline uint32_t crc(const Bytes& b, uint32_t sum = 0) {
    sum = ~sum;
    for (auto v : b) {
        sum ^= v;
        for (int j = 0; j < 8; j++)
            sum = (sum >> 1) ^ (0xedb88320U & (0U - (sum & 1)));
    }
    return ~sum;
}
inline wstring pathFor(GUID guid, const wchar_t* match) {
    auto list = SetupDiGetClassDevsW(&guid, nullptr, nullptr, DIGCF_DEVICEINTERFACE | DIGCF_PRESENT);
    if (list == INVALID_HANDLE_VALUE)
        return {};
    wstring path;
    SP_DEVICE_INTERFACE_DATA info{sizeof(info)};
    for (DWORD i = 0; SetupDiEnumDeviceInterfaces(list, nullptr, &guid, i, &info); i++) {
        DWORD n = 0;
        SetupDiGetDeviceInterfaceDetailW(list, &info, nullptr, 0, &n, nullptr);
        if (!n || n > 65536)
            continue;
        Bytes buffer(n);
        auto d = reinterpret_cast<SP_DEVICE_INTERFACE_DETAIL_DATA_W*>(buffer.data());
        d->cbSize = sizeof(*d);
        if (!SetupDiGetDeviceInterfaceDetailW(list, &info, d, n, nullptr, nullptr))
            continue;
        wstring p = d->DevicePath;
        CharLowerBuffW(p.data(), DWORD(p.size()));
        if (match && p.find(match) == wstring::npos)
            continue;
        if (!path.empty()) {
            path.clear();
            break;
        }
        path = p;
    }
    SetupDiDestroyDeviceInfoList(list);
    return path;
}

// One physical writer. ACKs only carry the low 16 sequence bits on protocol 3.
struct Wire {
    bool busy = false, automatic = false, music = false, gotPage = false;
    unsigned rotation = 0;
    void notice(const uint8_t (&b)[7]) {
        if (b[2] != 0x48 || b[5] != 0x47 || b[6] != 0x32)
            return;
        if (b[3] == 0x45)
            busy = b[4] != 3;
        if (b[3] == 0x44)
            automatic = b[4] == 1;
        if (b[3] == 0x42) {
            gotPage = true;
            music = b[4] & 1;
            rotation = (b[4] >> 1) & 3;
        }
    }
    HANDLE hid = INVALID_HANDLE_VALUE, file = INVALID_HANDLE_VALUE;
    WINUSB_INTERFACE_HANDLE usb = nullptr;
    HANDLE signal = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    uint32_t seq = 0, sid = 0, tx = 0, rx = 0, art = 0, words = 0;
    ~Wire() {
        close();
        CloseHandle(signal);
    }
    void close() {
        if (usb)
            WinUsb_Free(usb);
        usb = nullptr;
        if (file != INVALID_HANDLE_VALUE)
            CloseHandle(file);
        if (hid != INVALID_HANDLE_VALUE)
            CloseHandle(hid);
        hid = file = INVALID_HANDLE_VALUE;
        sid = seq = 0;
    }
    // Receive only our six-byte vendor replies. MI_04 is never opened.
    bool read(uint8_t (&b)[7], DWORD wait) {
        OVERLAPPED ov{};
        ov.hEvent = signal;
        ResetEvent(signal);
        DWORD n = 0;
        if (!ReadFile(hid, b, sizeof(b), &n, &ov)) {
            if (GetLastError() != ERROR_IO_PENDING)
                return false;
            if (WaitForSingleObject(signal, wait) != WAIT_OBJECT_0) {
                CancelIoEx(hid, &ov);
                GetOverlappedResult(hid, &ov, &n, TRUE);
                return false;
            }
            if (!GetOverlappedResult(hid, &ov, &n, TRUE))
                return false;
        }
        rx += n;
        return n == 7 && b[1] == 0x80;
    }
    unsigned packetSize = 64;
    int connect(bool needBulk, bool display = false) {
        close();
        automatic = busy = music = gotPage = false;
        GUID hidGuid;
        HidD_GetHidGuid(&hidGuid);
        auto path = pathFor(hidGuid, L"vid_a108&pid_ad13&mi_01");
        if (path.empty())
            return 1;
        hid = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                          OPEN_EXISTING, FILE_FLAG_OVERLAPPED, nullptr);
        wchar_t serial[64]{};
        if (hid == INVALID_HANDLE_VALUE || !HidD_GetSerialNumberString(hid, serial, sizeof(serial)) ||
            wcscmp(serial, L"ad100"))
            return 2;
        DWORD start = GetTickCount();
        bool ready = false;
        while (GetTickCount() - start < 1800) {
            uint8_t b[7]{};
            if (!read(b, 1200))
                continue;
            notice(b);
            if (b[2] == 0x48 && b[3] == 0x45 && b[5] == 0x47 && b[6] == 0x32) {
                if (b[4] != 3)
                    return 3;
                ready = true;
            }
            if (ready && (!display || (automatic && gotPage)))
                break;
        }
        if (display && (!automatic || !gotPage))
            return 4;
        if (!ready)
            return 4;
        if (!needBulk)
            return 11;
        GUID bulk = {0x8237b03f, 0x1fdb, 0x44bd, {0x82, 0x22, 0xd1, 0xdb, 0x08, 0x7a, 0x24, 0x28}};
        path = pathFor(bulk, L"vid_a108&pid_ad13&mi_00");
        if (path.empty())
            return 5;
        file = CreateFileW(path.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING,
                           FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OVERLAPPED, nullptr);
        if (file == INVALID_HANDLE_VALUE || !WinUsb_Initialize(file, &usb))
            return 6;
        USB_INTERFACE_DESCRIPTOR desc{};
        WINUSB_PIPE_INFORMATION pipe{};
        if (!WinUsb_QueryInterfaceSettings(usb, 0, &desc) || desc.bInterfaceNumber != 0 ||
            !WinUsb_QueryPipe(usb, 0, 0, &pipe) || pipe.PipeType != UsbdPipeTypeBulk || pipe.PipeId != 1 ||
            (pipe.MaximumPacketSize != 64 && pipe.MaximumPacketSize != 512))
            return 7;
        packetSize = pipe.MaximumPacketSize;
        ULONG timeout = 400;
        if (!WinUsb_SetPipePolicy(usb, 1, PIPE_TRANSFER_TIMEOUT, sizeof(timeout), &timeout))
            return 8;
        // Confirm that the independently enumerated MI_00 belongs to this board.
        USB_DEVICE_DESCRIPTOR device{};
        ULONG count = 0;
        UCHAR id[128]{};
        if (!WinUsb_GetDescriptor(usb, USB_DEVICE_DESCRIPTOR_TYPE, 0, 0, (PUCHAR)&device, sizeof(device),
                                  &count) ||
            count != sizeof(device) || !device.iSerialNumber ||
            !WinUsb_GetDescriptor(usb, USB_STRING_DESCRIPTOR_TYPE, device.iSerialNumber, 0x409, id,
                                  sizeof(id), &count) ||
            count != 12 || memcmp(id + 2, L"ad100", 10) != 0)
            return 7;
        if (display)
            return 0;
        return startSession() ? 0 : 10;
    }
    bool startSession() {
        seq = 0;
        if (BCryptGenRandom(nullptr, (PUCHAR)&sid, 4, BCRYPT_USE_SYSTEM_PREFERRED_RNG) || !sid)
            return false;
        // Randomize the first token and flush reports left from the last connection.
        seq = (sid ^ (sid >> 16)) & 65535;
        HidD_FlushQueue(hid);
        Bytes b;
        append(b, 3200);
        return send(5, 0, b) != 0;
    }
    unsigned send(uint8_t op, uint32_t gen, const Bytes& body) {
        Bytes packet{0xaf, 0x70, op, 3};
        append(packet, sid);
        append(packet, gen);
        append(packet, ++seq);
        append(packet, crc(body, crc(packet)));
        packet.insert(packet.end(), body.begin(), body.end());
        ULONG n = 0;
        if (!WinUsb_WritePipe(usb, 1, packet.data(), ULONG(packet.size()), &n, nullptr) || n != packet.size())
            return 0;
        tx += n;
        if (op == 7)
            art += n - 32;
        if (op == 8)
            words += n - 32;
        DWORD start = GetTickCount();
        while (GetTickCount() - start < 500) {
            uint8_t b[7]{};
            if (!read(b, 410))
                break;
            notice(b);
            if (b[2] == 0x53 && b[6] == 3 && (b[3] | b[4] << 8) == int(seq & 65535))
                return (b[5] & 64) ? b[5] : 0;
        }
        return 0;
    }
};
} // namespace hub
