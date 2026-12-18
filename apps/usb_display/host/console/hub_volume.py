"""Windows default-output volume, using Core Audio (no external dependency).

Reference: Microsoft endpointvolume.h / IMMDeviceEnumerator. Objects are created
and released in the calling HID thread, including COM apartment initialization.
"""
import contextlib
import ctypes as C
import uuid


class GUID(C.Structure):
    _fields_ = [("data1", C.c_uint32), ("data2", C.c_uint16),
                ("data3", C.c_uint16), ("data4", C.c_ubyte * 8)]

    @classmethod
    def parse(cls, text):
        return cls.from_buffer_copy(uuid.UUID(text).bytes_le)


def _check(hr):
    if hr < 0:
        raise OSError("Core Audio HRESULT 0x%08X" % (hr & 0xFFFFFFFF))


def _method(ptr, index, *args):
    table = C.cast(ptr, C.POINTER(C.POINTER(C.c_void_p))).contents
    return C.WINFUNCTYPE(C.c_long, C.c_void_p, *args)(table[index])


@contextlib.contextmanager
def _endpoint():
    ole = C.WinDLL("ole32")
    ole.CoInitializeEx.argtypes = [C.c_void_p, C.c_uint32]
    ole.CoInitializeEx.restype = C.c_long
    hr = ole.CoInitializeEx(None, 0)
    initialized = hr >= 0
    # RPC_E_CHANGED_MODE means the caller has an existing apartment we can use.
    if not initialized and (hr & 0xFFFFFFFF) != 0x80010106:
        _check(hr)
    enumerator, device, endpoint = C.c_void_p(), C.c_void_p(), C.c_void_p()
    try:
        clsid = GUID.parse("BCDE0395-E52F-467C-8E3D-C4579291692E")
        iid = GUID.parse("A95664D2-9614-4F35-A746-DE8DB63617E6")
        volume_iid = GUID.parse("5CDF2C82-841E-4546-9722-0CF74078229A")
        ole.CoCreateInstance.argtypes = [C.POINTER(GUID), C.c_void_p, C.c_uint32,
                                        C.POINTER(GUID), C.POINTER(C.c_void_p)]
        ole.CoCreateInstance.restype = C.c_long
        _check(ole.CoCreateInstance(C.byref(clsid), None, 23, C.byref(iid), C.byref(enumerator)))
        _check(_method(enumerator, 4, C.c_int, C.c_int, C.POINTER(C.c_void_p))(
            enumerator, 0, 1, C.byref(device)))  # eRender / eMultimedia
        _check(_method(device, 3, C.POINTER(GUID), C.c_uint32, C.c_void_p, C.POINTER(C.c_void_p))(
            device, C.byref(volume_iid), 23, None, C.byref(endpoint)))
        yield endpoint
    finally:
        for ptr in (endpoint, device, enumerator):
            if ptr.value:
                _method(ptr, 2)(ptr)
        if initialized:
            ole.CoUninitialize()


class SystemVolume:
    def read(self):
        with _endpoint() as ep:
            level, muted = C.c_float(), C.c_int()
            _check(_method(ep, 9, C.POINTER(C.c_float))(ep, C.byref(level)))
            _check(_method(ep, 15, C.POINTER(C.c_int))(ep, C.byref(muted)))
            return max(0, min(100, round(level.value * 100))), bool(muted.value)

    def set(self, percent):
        if isinstance(percent, bool) or not isinstance(percent, int) or not 0 <= percent <= 100:
            raise ValueError("音量必须在 0～100 之间")
        with _endpoint() as ep:
            _check(_method(ep, 7, C.c_float, C.c_void_p)(ep, percent / 100.0, None))
            # An intentional upward drag should be audible when Windows was muted.
            if percent > 0:
                _check(_method(ep, 14, C.c_int, C.c_void_p)(ep, 0, None))
