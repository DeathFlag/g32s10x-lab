"""Select exactly one THE HUB vendor collection, independent of HID order."""
import os
import re


def vendor_path(hid, vid, pid, serial="ad100"):
    matches = []
    for d in hid.enumerate(vid, pid):
        path = d.get("path")
        if not path or (d.get("vendor_id", vid), d.get("product_id", pid)) != (vid, pid):
            continue
        name = os.fsdecode(path).lower()
        mi = re.search(r"&mi_([0-9a-f]{2})(?:[&#]|$)", name)
        if mi and int(mi[1], 16) != 1:
            continue
        iface = d.get("interface_number")
        if iface != 1 and not (iface in (-1, None) and mi):
            continue
        page, usage = d.get("usage_page"), d.get("usage")
        if page not in (None, 0, 0xFF00) or usage not in (None, 0, 1):
            continue
        sn = d.get("serial_number")
        if sn and sn != serial:
            continue
        if not page or not usage or not sn:
            # Only verify paths independently identified as MI_01.
            dev = hid.device()
            try:
                dev.open_path(path)
                descriptor = bytes(dev.get_report_descriptor())
                if dev.get_serial_number_string() != serial:
                    continue
                if not descriptor.startswith(bytes.fromhex("06 00 ff 09 01 a1 01")):
                    continue
            finally:
                dev.close()
        matches.append(path)
    if len(matches) > 1:
        raise OSError("Ambiguous THE HUB MI_01 vendor HID")
    return matches[0] if matches else None
