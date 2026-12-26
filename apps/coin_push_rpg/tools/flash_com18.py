"""Flash the isolated Coin Push RPG build using only the approved Workbench 1.0.3."""
import argparse
import ctypes
from ctypes import wintypes
import hashlib
import json
import os
import re
import socket
import subprocess
import sys
import time
from pathlib import Path

APP = Path(__file__).resolve().parents[1]
BOARD = APP / "out" / "board"


def source_files(app=APP):
    """App-only inputs shared by the source identity and VM archive."""
    files = [p for d in (app, app / "src") for p in d.glob("*.[ch]") if p.is_file()]
    files.extend([app / "CMakeLists.txt", app / "g32s107_evb_cpr_defconfig"])
    return sorted(files, key=lambda p: p.relative_to(app).as_posix())


def source_identity(app=APP):
    """Mirror CMake's sorted source SHA list after LF normalization."""
    sha = hashlib.sha256(b"cpr_board=g32s107_60hz")
    for path in source_files(app):
        digest = hashlib.sha256(path.read_bytes().replace(b"\r\n", b"\n")).hexdigest()
        sha.update(b"\n" + digest.encode("ascii"))
    return sha.hexdigest()[:12]


def check_image(img):
    size = img.stat().st_size
    if not 0 < size <= MAX_IMAGE_BYTES:
        raise ValueError(f"Image size {size} outside 4 MiB limit")
    identity, digest = img.with_name("cpr_manifest.txt").read_text(encoding="ascii").split()
    if hashlib.sha256(img.read_bytes()).hexdigest() != digest or identity != source_identity():
        raise ValueError("Source, firmware and build manifest disagree. Rebuild before flashing.")
    return identity


def check_boot(lines, expected):
    started = any("payload entered" in line for line in lines)
    ready = [line for line in lines if "CPR ready version=" in line]
    matched = len(ready) == 1 and re.search(
        rf"CPR ready version=1\.0\.0 hash={re.escape(expected)} width=854 height=480 "
        r"panel=480x854 rot=90 lcd_hz=60(?:\s|$)",
        ready[0]) is not None
    print("判定A 启动:", "PASS" if started else "FAIL")
    print("判定B 身份:", "MATCH" if matched else "MISMATCH", "expected=" + expected)
    if not started or not matched:
        raise RuntimeError("Boot or identity gate failed")


WORKBENCH_103_DIR = Path(r"C:\tools\Workbench-1.0.3-windows-x64-portable-new")
WORKBENCH_103_EXE = WORKBENCH_103_DIR / "workbench.exe"
WORKBENCH_103_DATA = WORKBENCH_103_DIR / "data"
DEVICE_NAME = "test"
CHIP_NAME = "G32S10"
MCP_URL = "http://127.0.0.1:8765/mcp"
MAX_IMAGE_BYTES = 4 * 1024 * 1024

# Reuse the proven stdlib-only MCP client from firmware_hub_v2 (read-only import).
HUB_TOOLS = Path(r"C:\Users\user\Documents\deepseek_games\_usbdisp\firmware_hub_v2\tools")


def list_wb103_pids():
    """Return PIDs of workbench.exe strictly matching WORKBENCH_103_EXE path."""
    target = str(WORKBENCH_103_EXE).lower()
    ps = (
        "$ErrorActionPreference='Stop'; Get-CimInstance Win32_Process -Filter \"Name='workbench.exe'\" | "
        "Select-Object ProcessId, ExecutablePath | ConvertTo-Json -Compress"
    )
    res = subprocess.run(
        ["powershell", "-NoProfile", "-Command", ps],
        capture_output=True, text=True, check=True,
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
    # Recheck the executable through a retained process handle before stopping
    # that process alone. No image-name or process-tree termination.
    for pid in list_wb103_pids():
        ps = (
            "$ErrorActionPreference='Stop';"
            f"$p=[Diagnostics.Process]::GetProcessById({pid});"
            "$null=$p.Handle;"
            f"if ($p.MainModule.FileName -ine '{WORKBENCH_103_EXE}') {{throw 'PID changed'}};"
            "$p.Kill(); if (!$p.WaitForExit(5000)) {throw 'Workbench stop timeout'}"
        )
        subprocess.run(["powershell", "-NoProfile", "-Command", ps], check=True)
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        if not list_wb103_pids() and not mcp_port_open(0.2):
            time.sleep(0.4)
            return
        time.sleep(0.25)
    raise RuntimeError("Workbench 1.0.3 did not stop or another process owns 8765")


def require_listener(pid):
    ps = (
        "$ErrorActionPreference='Stop';"
        "$owners=@(Get-NetTCPConnection -LocalPort 8765 -State Listen | "
        "Select-Object -ExpandProperty OwningProcess -Unique);"
        f"if ($owners.Count -ne 1 -or $owners[0] -ne {pid}) {{throw 'Wrong MCP owner'}};"
        f"if ((Get-Process -Id {pid}).Path -ine '{WORKBENCH_103_EXE}') {{throw 'Wrong MCP path'}}"
    )
    subprocess.run(["powershell", "-NoProfile", "-Command", ps], check=True)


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
    sys.dont_write_bytecode = True
    if str(HUB_TOOLS) not in sys.path:
        sys.path.insert(0, str(HUB_TOOLS))
    import workbench_mcp

    token = os.environ.get("WORKBENCH_MCP_TOKEN") or None
    last_err = None
    for _ in range(retries):
        try:
            client = workbench_mcp.McpClient(MCP_URL, token=token, timeout=320.0)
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
    partitions = {}
    section = None
    for raw in cfg.read_text(encoding="utf-8-sig").splitlines():
        line = raw.strip()
        if not line or line.startswith("#"):
            continue
        if line.startswith("[") and line.endswith("]"):
            section = line[1:-1]
            continue
        if section == "storage.nand" and line.startswith("Partition"):
            _, val = line.split("=", 1)
            fields = [f.strip() for f in val.strip().strip('"').split(",")]
            if len(fields) >= 3 and fields[0] in ("uboot", "data"):
                if fields[0] in partitions:
                    raise ValueError("Duplicate NAND partition")
                partitions[fields[0]] = int(fields[1], 0), int(fields[2], 0)
    start, length = partitions["data"]
    if not (partitions["uboot"][1] <= start <= 1009 * 131072
            and start + length >= 1014 * 131072):
        raise ValueError("CPR save blocks are outside the configured data partition")
    return partitions["uboot"]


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
    if isinstance(found, dict):
        found = next((found[k] for k in ("targets", "devices", "items") if found.get(k)), [])
    if not isinstance(found, list) or not found:
        return False
    if len(found) != 1:
        raise RuntimeError("Ambiguous USB cloner targets")
    description = json.dumps(found[0]).upper()
    return bool(re.search(r"VID[_:= ](?:0X)?A108.*PID[_:= ](?:0X)?C309|A108:C309", description)) or (
        isinstance(found[0], dict)
        and str(found[0].get("vid", "")).upper() in {"A108", "0XA108", str(0xA108)}
        and str(found[0].get("pid", "")).upper() in {"C309", "0XC309", str(0xC309)})


def require_success(result):
    if not isinstance(result, dict):
        raise RuntimeError(f"No completion status: {result}")
    status = result.get("state") or result.get("status")
    if (str(status).lower() not in ("succeeded", "completed", "ok", "success")
            or result.get("error") or result.get("errors") or result.get("ok") is False
            or result.get("success") is False or result.get("timedOut")):
        raise RuntimeError(f"Flash did not succeed: {result}")


def flash_image(image_path, port="COM18"):
    if port != "COM18":
        raise ValueError("Only COM18 is supported")
    img = Path(image_path).resolve()
    expected = check_image(img)
    size = img.stat().st_size
    slot_off, slot_size = read_device_uboot_slot()
    if slot_off != 0 or size > slot_size or size > MAX_IMAGE_BYTES:
        raise ValueError(f"Unexpected uboot geometry: {slot_off}+{slot_size} image={size}")
    print(f"[1/6] Verified {img.name} bytes={size} identity={expected}")
    print("[2/6] Refreshing Workbench 1.0.3")
    stop_wb103_only()
    try:
        pid = start_wb103()
        require_listener(pid)
        connect_mcp().list_tools()
    finally:
        stop_wb103_only()

    print("[3/6] Entering USB burn mode on COM18")
    enter_burn_mode_dtr(port)
    print("[4/6] Waiting for a single A108:C309 target")
    try:
        pid = start_wb103()
        require_listener(pid)
        client = connect_mcp()
        deadline = time.monotonic() + 20.0
        while time.monotonic() < deadline:
            found = client.call_tool("workbench.burntool.list_devices", {"deviceName": DEVICE_NAME})
            if target_present(found):
                break
            time.sleep(0.5)
        else:
            raise RuntimeError("A108:C309 did not enumerate within 20 seconds")
        args = {
            "deviceName": DEVICE_NAME, "chip": CHIP_NAME, "storage": "nand",
            "scope": "partitions",
            "writes": [{"name": "uboot", "offset": hex(slot_off),
                        "size": hex(slot_size), "imagePath": str(img)}],
        }
        print("[5/6] Planning uboot write")
        plan = client.call_tool("workbench.burntool.plan", args)
        if (not isinstance(plan, dict) or not plan or plan.get("ok") is False
                or plan.get("errors") or plan.get("error")):
            raise RuntimeError(f"Burn plan failed: {plan}")
        require_listener(pid)
        if check_image(img) != expected:
            raise RuntimeError("Firmware changed during planning")
        executed = client.call_tool("workbench.burntool.execute", args)
        op_id = executed.get("operationId") or executed.get("id")
        if not op_id:
            raise RuntimeError(f"Missing operation id: {executed}")
        print("Flashing operationId=" + str(op_id), flush=True)
        waited = client.call_tool("workbench.operation.wait", {
            "operationId": op_id, "timeoutMs": 300000,
        })
        require_success(waited)
        if waited.get("operationId", op_id) != op_id:
            raise RuntimeError("MCP returned a different operation id")
    finally:
        stop_wb103_only()

    print("[6/6] Normal boot via 86 ms DTR")
    lines = reset_and_capture(port)
    img.with_name("boot.txt").write_text("\n".join(lines) + "\n", encoding="utf-8")
    check_boot(lines, expected)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--image", type=Path, default=BOARD / "spl_with_zero.bin")
    ap.add_argument("--port", choices=["COM18"], default="COM18")
    ap.add_argument("--source-identity", action="store_true", help="Offline source hash only")
    ap.add_argument("--reset-only", action="store_true")
    args = ap.parse_args()
    if args.source_identity:
        print(source_identity())
    elif args.reset_only:
        expected = check_image(args.image)
        check_boot(reset_and_capture(args.port), expected)
    else:
        flash_image(args.image, args.port)


if __name__ == "__main__":
    main()
