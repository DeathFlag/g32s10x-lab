#define NOMINMAX
#include <windows.h>
#include <setupapi.h>
#include <newdev.h>
#include <initguid.h>
#include <devpkey.h>
#include <cstdio>
#include <string>
#include <vector>
#pragma comment(lib, "setupapi")
#pragma comment(lib, "newdev")
namespace {
constexpr wchar_t hardware[] = L"ROOT\\THEHUBDISPLAY\0";
constexpr wchar_t instance[] = L"ROOT\\THEHUBDISPLAY\\0000";
constexpr GUID display = {0x4d36e968, 0xe325, 0x11ce, {0xbf, 0xc1, 0x08, 0x00, 0x2b, 0xe1, 0x03, 0x18}};
struct Set {
    HDEVINFO id = SetupDiCreateDeviceInfoList(&display, nullptr);
    ~Set() {
        if (id != INVALID_HANDLE_VALUE)
            SetupDiDestroyDeviceInfoList(id);
    }
};
int fail(const char* what, DWORD code = GetLastError()) {
    fprintf(stderr, "%s failed (%lu)\n", what, code);
    return 1;
}
bool matches(HDEVINFO set, SP_DEVINFO_DATA& d) {
    WCHAR hw[256]{};
    DWORD n = 0, type = 0;
    return d.ClassGuid == display &&
           SetupDiGetDeviceRegistryPropertyW(set, &d, SPDRP_HARDWAREID, &type, (PBYTE)hw, sizeof(hw), &n) &&
           type == REG_MULTI_SZ && n == sizeof(hardware) && !_wcsicmp(hw, hardware);
}
bool binding(HDEVINFO set, SP_DEVINFO_DATA& d, wchar_t (&name)[MAX_PATH]) {
    DEVPROPTYPE type{};
    if (!SetupDiGetDevicePropertyW(set, &d, &DEVPKEY_Device_DriverInfPath, &type, (PBYTE)name,
                                   sizeof(name), nullptr, 0)) {
        if (GetLastError() != ERROR_NOT_FOUND)
            return false;
        name[0] = 0;
        return true;
    }
    return type == DEVPROP_TYPE_STRING && !name[MAX_PATH - 1];
}
// Deliberately omit DIGCF_PRESENT. A phantom device may still use the package.
int references(const wchar_t* inf, bool allowRoot) {
    HDEVINFO set = SetupDiGetClassDevsW(nullptr, nullptr, nullptr, DIGCF_ALLCLASSES);
    if (set == INVALID_HANDLE_VALUE)
        return fail("inventory");
    int result = 0;
    for (DWORD i = 0;; ++i) {
        SP_DEVINFO_DATA d{sizeof(d)};
        if (!SetupDiEnumDeviceInfo(set, i, &d)) {
            DWORD error = GetLastError();
            if (!i || error != ERROR_NO_MORE_ITEMS)
                result = fail("device inventory", error);
            break;
        }
        wchar_t name[MAX_PATH]{};
        if (!binding(set, d, name)) {
            result = fail("read binding");
            break;
        }
        if (_wcsicmp(name, inf))
            continue;
        wchar_t id[MAX_PATH]{};
        if (!SetupDiGetDeviceInstanceIdW(set, &d, id, ARRAYSIZE(id), nullptr)) {
            result = fail("read device ID");
            break;
        }
        if (!allowRoot || _wcsicmp(id, instance) || !matches(set, d)) {
            fwprintf(stderr, L"%ls still referenced by %ls\n", inf, id);
            result = 3;
            break;
        }
    }
    SetupDiDestroyDeviceInfoList(set);
    return result;
}
} // namespace
int wmain(int argc, wchar_t** argv) {
    if (argc < 2)
        return 2;
    std::wstring op = argv[1];
    if (op == L"references" && argc == 4)
        return references(argv[2], !wcscmp(argv[3], L"allow-root"));
    if (op != L"status" && op != L"remove" && op != L"install")
        return 2;
    Set set;
    if (set.id == INVALID_HANDLE_VALUE)
        return fail("enumeration");
    SP_DEVINFO_DATA d{sizeof(d)};
    bool found = SetupDiOpenDeviceInfoW(set.id, instance, nullptr, 0, &d) != 0;
    if (!found && GetLastError() != ERROR_NO_SUCH_DEVINST && GetLastError() != ERROR_NOT_FOUND)
        return fail("open node");
    if (found && !matches(set.id, d))
        return fail("hardware ID check", ERROR_INVALID_DATA);
    if (op == L"status") {
        puts(found ? "present" : "absent");
        return 0;
    }
    BOOL restart = FALSE;
    if (op == L"remove") {
        wchar_t current[MAX_PATH]{};
        if (argc != 3 || (found && (!binding(set.id, d, current) ||
            _wcsicmp(*current ? current : L"unbound", argv[2]))))
            return fail("binding changed", ERROR_INVALID_DATA);
        if (found && !DiUninstallDevice(nullptr, set.id, &d, 0, &restart))
            return fail("uninstall node");
        return restart ? 3010 : 0;
    }
    if (argc != 3)
        return 2;
    wchar_t inf[MAX_PATH]{};
    DWORD len = GetFullPathNameW(argv[2], MAX_PATH, inf, nullptr);
    if (!len || len >= MAX_PATH || GetFileAttributesW(inf) == INVALID_FILE_ATTRIBUTES)
        return fail("INF path");
    if (!found) {
        if (!SetupDiCreateDeviceInfoW(set.id, instance, &display, L"THE HUB lab display", nullptr, 0, &d) ||
            !SetupDiSetDeviceRegistryPropertyW(set.id, &d, SPDRP_HARDWAREID, (const BYTE*)hardware,
                                               sizeof(hardware)) ||
            !SetupDiCallClassInstaller(DIF_REGISTERDEVICE, set.id, &d))
            return fail("register ROOT device");
    }
    if (!UpdateDriverForPlugAndPlayDevicesW(nullptr, hardware, inf, INSTALLFLAG_NONINTERACTIVE, &restart)) {
        DWORD error = GetLastError();
        if (error == ERROR_NO_MORE_ITEMS && found)
            return 0; // Check provider and INF in the installer.
        if (!found)
            DiUninstallDevice(nullptr, set.id, &d, 0, &restart);
        return fail("bind package", error);
    }
    return restart ? 3010 : 0;
}
