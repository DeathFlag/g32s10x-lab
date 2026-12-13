#pragma once
#include "wire.hpp"
#include <sddl.h>
#pragma comment(lib, "advapi32")
namespace hub {
constexpr auto running = L"Local\\TheHubDesktopActive6";
constexpr auto hold = L"Local\\TheHubConsole6";
constexpr auto finish = L"Local\\TheHubStop6";
inline bool raised(const wchar_t* name) {
    HANDLE h = OpenEventW(SYNCHRONIZE, FALSE, name);
    if (!h)
        return false;
    bool b = WaitForSingleObject(h, 0) == WAIT_OBJECT_0;
    CloseHandle(h);
    return b;
}
inline wstring address() {
    DWORD s = 0;
    ProcessIdToSessionId(GetCurrentProcessId(), &s);
    return L"\\\\.\\pipe\\TheHubMusic6-" + std::to_wstring(s);
}
inline wstring userSid(HANDLE process) {
    HANDLE h;
    if (!OpenProcessToken(process, TOKEN_QUERY, &h))
        return {};
    DWORD n = 0;
    GetTokenInformation(h, TokenUser, nullptr, 0, &n);
    Bytes b(n);
    LPWSTR str = nullptr;
    bool ok = GetTokenInformation(h, TokenUser, b.data(), n, &n) &&
              ConvertSidToStringSidW(((TOKEN_USER*)b.data())->User.Sid, &str);
    CloseHandle(h);
    if (!ok)
        return {};
    wstring result = str;
    LocalFree(str);
    return result;
}
inline bool peer(HANDLE pipe, bool client) {
    ULONG pid = 0;
    DWORD us, them;
    if (!(client ? GetNamedPipeClientProcessId(pipe, &pid) : GetNamedPipeServerProcessId(pipe, &pid)) ||
        !ProcessIdToSessionId(pid, &them) || !ProcessIdToSessionId(GetCurrentProcessId(), &us) || us != them)
        return false;
    HANDLE p = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!p)
        return false;
    auto sid = userSid(p);
    CloseHandle(p);
    return !sid.empty() && sid == userSid(GetCurrentProcess());
}
struct Message {
    ULONG session, gen, seq, op, len;
    BYTE body[2060];
};
struct Reply {
    ULONG session, gen, seq, mask, mps;
};
inline bool valid(const Message& m, ULONG gen) {
    switch (m.op) {
    case 5:
        return !m.gen && !m.len;
    case 6:
        return m.gen && m.gen >= gen && m.len >= 21 && m.len <= 442 && (m.body[16] & 2);
    case 7:
    case 8:
        return gen && m.gen == gen && m.len > 12 && m.len <= sizeof(m.body);
    case 9:
        return gen && m.gen == gen && m.len == 36;
    case 10:
        return !m.len;
    default:
        return false;
    }
}
} // namespace hub
