#pragma once
// Private device interface on ROOT\THEHUBDISPLAY, never on a USB interface.
namespace panel {
inline constexpr GUID interfaceId = {
    0xd0173edd, 0xa754, 0x46c1, {0x95, 0xca, 0x3f, 0x58, 0x4a, 0xc0, 0x6a, 0x91}};
constexpr ULONG poll =
    CTL_CODE(FILE_DEVICE_UNKNOWN, 0x801, METHOD_OUT_DIRECT, FILE_READ_ACCESS | FILE_WRITE_ACCESS);
constexpr ULONG offline =
    CTL_CODE(FILE_DEVICE_UNKNOWN, 0x802, METHOD_BUFFERED, FILE_READ_ACCESS | FILE_WRITE_ACCESS);
constexpr unsigned W = 480, H = 854, N = W * H;
constexpr ULONG version = 0x06010002;
struct Request {
    ULONG protocol, serial, last, epoch, watch;
};
constexpr ULONG board = 0xad100;
// Always return a header, even when the desktop is unchanged. Never use
// zero-byte success to mean either "idle" or "adapter unavailable".
enum class Stage : ULONG {
    initializing, initFailed, reporting, reportFailed, awaitingMode, disabled,
    awaitingChain, chainFailed, awaitingFrame, ready
};
struct Frame {
    ULONG protocol, epoch;
    Stage stage;
    LONG error;
    ULONG sequence, width, height, dropped;
    ULONG pixels[N];
};
constexpr ULONG headerBytes = 8 * sizeof(ULONG);
static_assert(sizeof(Frame) == headerBytes + N * sizeof(ULONG));
inline bool size(unsigned w, unsigned h) {
    return (w == W && h == H) || (w == H && h == W);
}
inline unsigned offset(unsigned x, unsigned y, unsigned rotation) {
    switch (rotation & 3) {
    case 1:
        return (W - 1 - x) * H + y;
    case 2:
        return (H - 1 - y) * W + W - 1 - x;
    case 3:
        return x * H + H - 1 - y;
    default:
        return y * W + x;
    }
}
} // namespace panel
