"""PID-safe Workbench 1.0.3 MCP flasher & COM18 verifier for Neon Pinball Dungeon.

SAFETY INVARIANTS:
- NEVER runs `taskkill /IM workbench.exe` (which would kill a running Workbench 1.0.4!).
- Only manages processes whose ExecutablePath matches Workbench 1.0.3 portable exe.
- Targets COM18 explicitly and writes ONLY the `uboot` slot with image <= 4 MiB.
"""
import argparse
import ctypes
from ctypes import wintypes
import json
import os
import re
import socket
import subprocess
import sys
import time
from pathlib import Path

WORKBENCH_103_DIR = Path(r"C:\tools\Workbench-1.0.3-windows-x64-portable-new")
WORKBENCH_103_EXE = WORKBENCH_103_DIR / "workbench.exe"
WORKBENCH_103_DATA = WORKBENCH_103_DIR / "data"
DEVICE_NAME = "test"
CHIP_NAME = "G32S10"
MCP_URL = "http://127.0.0.1:8765/mcp"
MAX_IMAGE_BYTES = 4 * 1024 * 1024

# Reuse the proven stdlib-only MCP client from firmware_hub_v2 (read-only import).
HUB_TOOLS = Path(r"C:\Users\user\Documents\deepseek_games\_usbdisp\firmware_hub_v2\tools")
if str(HUB_TOOLS) not in sys.path:
    sys.path.insert(0, str(HUB_TOOLS))
import workbench_mcp  # noqa: E402


def list_wb103_pids():
    """Return PIDs of workbench.exe strictly matching WORKBENCH_103_EXE path."""
    target = str(WORKBENCH_103_EXE).lower()
    ps = (
        "Get-CimInstance Win32_Process -Filter \"Name='workbench.exe'\" | "
        "Select-Object ProcessId, ExecutablePath | ConvertTo-Json -Compress"
    )
    res = subprocess.run(
        ["powershell", "-NoProfile", "-Command", ps],
        capture_output=True, text=True, check=False,
    )
    raw = (res.stdout or "").strip()
    if not raw:
        return []
    data = json.loads(raw)
    if isinstance(data, dict):
        data = [data]
    pids = []
    for item in data:
        exe = (item.get("ExecutablePath") or "").lower()
        pid = int(item.get("ProcessId") or 0)
        if not pid:
            continue
        if exe == target:
            pids.append(pid)
        else:
            print(f"  [SAFE] Preserving unrelated workbench.exe PID={pid} ({exe})", flush=True)
    return pids


def stop_wb103_only(timeout=10.0):
    """Stop ONLY Workbench 1.0.3 PIDs (never touches Workbench 1.0.4)."""
    pids = list_wb103_pids()
    if not pids:
        return True
    for pid in pids:
        print(f"  Stopping Workbench 1.0.3 PID={pid}...", flush=True)
        subprocess.run(
            ["taskkill", "/PID", str(pid), "/T", "/F"],
            capture_output=True, text=True, check=False,
        )
    deadline = time.time() + timeout
    while time.time() < deadline:
        if not list_wb103_pids() and not mcp_port_open(0.2):
            time.sleep(0.4)
            return True
        time.sleep(0.25)
    return not list_wb103_pids()


def mcp_port_open(timeout=0.5):
    try:
        with socket.create_connection(("127.0.0.1", 8765), timeout=timeout):
            return True
    except OSError:
        return False


def hide_windows(pid, attempts=30, interval=0.3):
    u = ctypes.windll.user32
    EnumProc = ctypes.WINFUNCTYPE(ctypes.c_bool, wintypes.HWND, wintypes.LPARAM)

    def visible():
        found = []
        def cb(hwnd, _lp):
            owner = wintypes.DWORD()
            u.GetWindowThreadProcessId(hwnd, ctypes.byref(owner))
            if owner.value == pid and u.IsWindowVisible(hwnd):
                found.append(hwnd)
            return True
        u.EnumWindows(EnumProc(cb), 0)
        return found

    hidden = 0
    for _ in range(attempts):
        wins = visible()
        if wins:
            for h in wins:
                u.ShowWindow(h, 0)
                hidden += 1
            time.sleep(interval)
            if not visible():
                return hidden
        else:
            time.sleep(interval)
    return hidden


def start_wb103(wait=25.0):
    if not WORKBENCH_103_EXE.is_file():
        raise FileNotFoundError(f"Workbench 1.0.3 not found: {WORKBENCH_103_EXE}")
    child = subprocess.Popen(
        [str(WORKBENCH_103_EXE)],
        cwd=str(WORKBENCH_103_DIR),
        creationflags=subprocess.DETACHED_PROCESS,
        stdin=subprocess.DEVNULL,
        stdout=subprocess.DEVNULL,
        stderr=subprocess.DEVNULL,
    )
    print(f"  Started Workbench 1.0.3 PID={child.pid}", flush=True)
    hide_windows(child.pid)
    deadline = time.time() + wait
    while time.time() < deadline:
        if mcp_port_open(0.4):
            return child.pid
        time.sleep(0.3)
    raise TimeoutError("Workbench 1.0.3 MCP port 8765 did not open in time")


def connect_mcp(retries=15):
    token = os.environ.get("WORKBENCH_MCP_TOKEN") or None
    last_err = None
    for _ in range(retries):
        try:
            client = workbench_mcp.McpClient(MCP_URL, token=token, timeout=120.0)
            client.initialize()
            return client
        except Exception as exc:
            last_err = exc
            time.sleep(0.5)
    raise RuntimeError(f"MCP connect failed: {last_err}")


def read_device_uboot_slot():
    cfg = WORKBENCH_103_DATA / "Workbench" / DEVICE_NAME / "burn-config" / CHIP_NAME / f"{CHIP_NAME}_sfc_nand.cfg"
    if not cfg.is_file():
        raise FileNotFoundError(f"Device burn config missing: {cfg}")
    section = None
    for raw in cfg.read_text(encoding="utf-8").splitlines():
        line = raw.strip()
        if not line or line.startswith("#"):
            continue
        if line.startswith("[") and line.endswith("]"):
            section = line[1:-1]
            continue
        if section == "storage.nand" and line.startswith("Partition"):
            _, val = line.split("=", 1)
            fields = val.strip().strip('"').split(",")
            if len(fields) >= 3 and fields[0] == "uboot":
                return int(fields[1], 0), int(fields[2], 0)
    raise KeyError(f"No uboot partition in {cfg}")


def open_serial_clean(port, baud=115200, timeout=0.35):
    import serial
    ser = serial.Serial()
    ser.port = port
    ser.baudrate = baud
    ser.timeout = timeout
    ser.dtr = False
    ser.rts = False
    ser.open()
    return ser


def enter_burn_mode_dtr(port, retries=10):
    last_err = None
    for attempt in range(retries):
        try:
            ser = open_serial_clean(port)
            try:
                ser.rts = True
                time.sleep(0.05)
                ser.dtr = True
                time.sleep(0.086)
                ser.dtr = False
                time.sleep(0.5)
                ser.rts = False
                print(f"  Triggered RTS(BOOT)+DTR(RESET) on {port} (attempt {attempt + 1})", flush=True)
                return
            finally:
                ser.close()
        except Exception as exc:
            last_err = exc
            time.sleep(0.5)
    raise RuntimeError(f"Failed to enter burn mode on {port}: {last_err}")


def reset_and_capture(port, capture_s=6.0):
    ser = open_serial_clean(port, timeout=0.25)
    lines = []
    try:
        ser.reset_input_buffer()
        ser.dtr = True
        time.sleep(0.086)
        ser.dtr = False
        deadline = time.time() + capture_s
        buf = b""
        while time.time() < deadline:
            chunk = ser.read(4096)
            if not chunk:
                continue
            buf += chunk
            while b"\n" in buf:
                raw, buf = buf.split(b"\n", 1)
                line = raw.decode("utf-8", "replace").replace("\r", "").strip()
                if line:
                    lines.append(line)
                    print(f"  [BOOT] {line}", flush=True)
        return lines
    finally:
        ser.close()


def target_present(found):
    text = json.dumps(found, ensure_ascii=False)
    if isinstance(found, dict):
        for k in ("devices", "targets", "items"):
            arr = found.get(k)
            if isinstance(arr, list) and len(arr) > 0:
                return True
    if isinstance(found, list) and len(found) > 0:
        return True
    return "C309" in text.upper() or "CLONER" in text.upper() or "BURNER" in text.upper()


def flash_image(image_path, port="COM18"):
    img = Path(image_path).resolve()
    if not img.is_file():
        raise FileNotFoundError(f"Image not found: {img}")
    size = img.stat().st_size
    if size > MAX_IMAGE_BYTES:
        raise ValueError(f"Image {size} B exceeds 4 MiB safety ceiling!")

    slot_off, slot_size = read_device_uboot_slot()
    if size > slot_size:
        raise ValueError(f"Image {size} B exceeds uboot slot {slot_size} B!")
    print(f"[1/6] Image verified: {img.name} ({size:,} B = {size/1048576:.2f} MiB), uboot slot=0x{slot_off:x}+0x{slot_size:x}", flush=True)

    # Clear stale cloner session: stop 1.0.3 -> start 1.0.3 -> connect -> stop 1.0.3
    print("[2/6] Refreshing Workbench 1.0.3 cloner state (preserving Workbench 1.0.4)...", flush=True)
    stop_wb103_only()
    start_wb103()
    client = connect_mcp()
    client.list_tools()
    stop_wb103_only()

    # Put COM18 into USB burn mode via RTS+DTR
    print(f"[3/6] Putting {port} into USB burn mode (RTS+DTR)...", flush=True)
    enter_burn_mode_dtr(port)

    # Restart Workbench 1.0.3 & flash uboot slot
    print("[4/6] Starting Workbench 1.0.3 MCP and waiting for USB cloner...", flush=True)
    try:
        start_wb103()
        client = connect_mcp()
        deadline = time.time() + 20.0
        seen = False
        while time.time() < deadline:
            found = client.call_tool("workbench.burntool.list_devices", {"deviceName": DEVICE_NAME})
            if target_present(found):
                seen = True
                print(f"  USB target detected: {json.dumps(found, ensure_ascii=False)[:200]}", flush=True)
                break
            time.sleep(0.5)
        if not seen:
            raise RuntimeError("USB burn target did not enumerate within 20s")

        writes = [{
            "name": "uboot",
            "offset": hex(slot_off),
            "size": hex(slot_size),
            "imagePath": str(img),
        }]
        flash_args = {
            "deviceName": DEVICE_NAME,
            "chip": CHIP_NAME,
            "storage": "nand",
            "scope": "partitions",
            "writes": writes,
        }
        print("[5/6] Planning & executing NAND flash on uboot partition...", flush=True)
        plan = client.call_tool("workbench.burntool.plan", flash_args)
        print(f"  Plan ok: {json.dumps(plan, ensure_ascii=False)[:220]}", flush=True)
        executed = client.call_tool("workbench.burntool.execute", flash_args)
        op_id = (executed or {}).get("operationId") or (executed or {}).get("id")
        if not op_id:
            raise RuntimeError(f"burntool.execute returned no operationId: {executed}")
        print(f"  Flashing operationId={op_id}...", flush=True)
        waited = client.call_tool("workbench.operation.wait", {
            "operationId": op_id,
            "timeoutMs": 300000,
        })
        print(f"  Flash result: {json.dumps(waited, ensure_ascii=False)[:300]}", flush=True)
        status_str = json.dumps(waited).lower()
        if "failed" in status_str or "error" in status_str and '"error": null' not in status_str and '"errors": []' not in status_str:
            if (isinstance(waited, dict) and waited.get("status") not in ("succeeded", "completed", "ok", "success")):
                raise RuntimeError(f"Flash did not succeed: {waited}")
    finally:
        print("  Closing Workbench 1.0.3 cleanly (COM18 released)...", flush=True)
        stop_wb103_only()

    print(f"[6/6] Resetting {port} via DTR (86 ms) and capturing boot log...", flush=True)
    time.sleep(0.3)
    lines = reset_and_capture(port, capture_s=6.0)
    boot_ok = any("payload entered" in l for l in lines) and any("NPD" in l for l in lines)
    print(f"DONE: captured {len(lines)} boot lines, boot_ok={boot_ok}", flush=True)
    return 0 if boot_ok else 1


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--image", default=r"C:\Users\user\Documents\deepseek_games\_usbdisp\neon-pinball-dungeon\out\board\spl_with_zero.bin")
    ap.add_argument("--port", default="COM18")
    ap.add_argument("--reset-only", action="store_true")
    args = ap.parse_args()
    if args.reset_only:
        lines = reset_and_capture(args.port, capture_s=5.0)
        return 0 if lines else 1
    return flash_image(args.image, args.port)


if __name__ == "__main__":
    raise SystemExit(main())
