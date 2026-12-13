#pragma once
namespace panel {
// Guarded by the frame slot mutex. The USB process renews only after a
// successful transport handshake. Time is monotonic in milliseconds.
class Lease {
    unsigned long owner = 0;
    unsigned long long last = 0;

  public:
    static constexpr unsigned timeout = 2800;
    bool online(unsigned long long now) const { return owner && now - last < timeout; }
    bool accept(unsigned long pid, unsigned long long now) {
        if (!pid || (owner != pid && online(now)))
            return false;
        owner = pid;
        last = now;
        return true;
    }
    void release(unsigned long pid) {
        if (pid == owner)
            clear();
    }
    void clear() {
        owner = 0;
        last = 0;
    }
};
} // namespace panel
