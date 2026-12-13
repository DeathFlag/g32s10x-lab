#pragma once
#include "ipc.hpp"
namespace hub {
// One outstanding message per connection. Reject stale requests before USB.
struct Broker {
    Wire& port;
    HANDLE pipe = INVALID_HANDLE_VALUE;
    ULONG session = 0, generation = 0, seq = 0;
    bool connected = false;
    DWORD last = 0;
    unsigned accepted = 0, rejected = 0, opens = 0;
    explicit Broker(Wire& p) : port(p) {
        auto sid = userSid(GetCurrentProcess());
        if (sid.empty())
            throw E_ACCESSDENIED;
        auto acl = L"D:P(A;;GA;;;" + sid + L")";
        PSECURITY_DESCRIPTOR d = nullptr;
        if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(acl.c_str(), SDDL_REVISION_1, &d, nullptr))
            throw E_ACCESSDENIED;
        SECURITY_ATTRIBUTES sa{sizeof(sa), d, FALSE};
        pipe = CreateNamedPipeW(address().c_str(), PIPE_ACCESS_DUPLEX | FILE_FLAG_FIRST_PIPE_INSTANCE,
                                PIPE_TYPE_MESSAGE | PIPE_READMODE_MESSAGE | PIPE_NOWAIT |
                                    PIPE_REJECT_REMOTE_CLIENTS,
                                1, 4096, 4096, 0, &sa);
        LocalFree(d);
        if (pipe == INVALID_HANDLE_VALUE)
            throw E_HANDLE;
    }
    void drop() {
        if (session && port.usb && !port.busy)
            port.send(10, generation, {});
        session = seq = generation = 0;
        DisconnectNamedPipe(pipe);
        connected = false;
    }
    ~Broker() {
        drop();
        CloseHandle(pipe);
    }
    void step() {
        if (!connected) {
            if (!ConnectNamedPipe(pipe, nullptr) && GetLastError() != ERROR_PIPE_CONNECTED) {
                if (GetLastError() == ERROR_NO_DATA)
                    drop();
                return;
            }
            if (!peer(pipe, true)) {
                drop();
                return;
            }
            connected = true;
            last = GetTickCount();
        }
        DWORD n = 0;
        if (!PeekNamedPipe(pipe, nullptr, 0, nullptr, &n, nullptr) || GetTickCount() - last > 2600) {
            drop();
            return;
        }
        if (!n)
            return;
        Message m{};
        if (!ReadFile(pipe, &m, sizeof(m), &n, nullptr) || n != sizeof(m) || !valid(m, generation) ||
            !m.session || m.seq != seq + 1 || (session ? m.op == 5 || m.session != session : m.op != 5)) {
            ++rejected;
            drop();
            return;
        }
        last = GetTickCount();
        seq = m.seq;
        Reply r{m.session, m.gen, m.seq, 0, port.packetSize};
        if (m.op == 5) {
            if (port.startSession()) {
                session = m.session;
                r.mask = 64;
                ++opens;
            }
        } else {
            if (m.op == 6) {
                generation = m.gen;
                m.body[16] &= BYTE(0xfb); // Desktop owner never auto-opens music.
            }
            r.mask = port.send(BYTE(m.op), m.gen, Bytes(m.body, m.body + m.len));
            if (m.op == 10)
                session = 0;
        }
        if (!r.mask)
            ++rejected;
        else
            ++accepted;
        if (!WriteFile(pipe, &r, sizeof(r), &n, nullptr) || n != sizeof(r) || !r.mask)
            drop();
    }
};
} // namespace hub
