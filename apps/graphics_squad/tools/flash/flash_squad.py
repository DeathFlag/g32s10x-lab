"""Flash Graphics Squad on the APS256XXN G32S107 COM18 / USB fixture."""
import argparse
import ctypes
import hashlib
import json
import os
import re
import subprocess
import sys
import time
from contextlib import contextmanager
from dataclasses import dataclass
from datetime import datetime
from pathlib import Path

PORT = "COM18"
ADAPTER = "5CF7020601"
USB_IDS = (0xA108, 0xC309)
SPL_SHA = "a6993f0411e920d959d743e6a4a5026721424fe69e1335c81ff4c7e0e14a4462"
SLOT_END = 0x400000
ERASE_BLOCK = 0x20000
PROFILE = "G32S10/G32S10_sfc_nand"
PROFILE_SNAPSHOT = "sha256:ab1198b0d14002fd414d155770bf9d6993b0a4f189d608352ffa4770ba30e32e"
DEFAULT_CLONER = Path(r"C:\tools\Workbench-1.0.3-windows-x64-portable-new"
                      r"\resources\cloner\ingenic-cloner.exe")
DEFAULT_RUNTIME = (Path.home() / "Documents" / "deepseek_games" /
                   "_diskinfer_mcu" / "llm_bench" / "runtime-big")
DEFAULT_REPORTS = Path(__file__).resolve().parent.parent / "flash-reports"
FAILURES = (OSError, RuntimeError, ValueError, KeyError, TypeError)
CLI_FAILURES = FAILURES + (ImportError,)


@dataclass(frozen=True)
class Image:
    identity: str
    path: Path
    sha: str
    size: int
    slot: int

    @classmethod
    def check(cls, args):
        identity, filename, sha = args
        if not re.fullmatch(r"[0-9a-f]{12}", identity):
            raise ValueError("The firmware ID must contain 12 lowercase hex digits.")
        path = Path(filename).resolve(strict=True)
        size = path.stat().st_size
        if not 0x10000 < size < SLOT_END:
            raise ValueError(f"{path.name}: image size is outside the firmware slot.")
        data = path.read_bytes()
        if len(data) != size or hashlib.sha256(data).hexdigest() != sha.lower():
            raise ValueError(f"{path.name}: whole-image SHA256 mismatch.")
        if hashlib.sha256(data[:0x6800]).hexdigest() != SPL_SHA:
            raise ValueError(f"{path.name}: expected the APS256XXN 800 MHz NAND SPL.")
        if identity.encode("ascii") not in data:
            raise ValueError(f"{path.name}: build identity is missing from the image.")
        slot = (size + ERASE_BLOCK - 1) // ERASE_BLOCK * ERASE_BLOCK
        return cls(identity, path, sha.lower(), size, slot)


def cloner(options, action, args=(), report=None, timeout=25):
    cmd = [str(options.cloner), action, "--runtime", str(options.runtime),
           *args, "--output", "json"]
    try:
        proc = subprocess.run(cmd, capture_output=True, timeout=timeout)
    except subprocess.TimeoutExpired as exc:
        if report:
            report.write_bytes(exc.stdout or b"")
            report.with_suffix(".stderr.log").write_bytes(exc.stderr or b"")
        raise TimeoutError(f"Cloner {action} timed out after {timeout} seconds.") from exc
    if report:
        report.write_bytes(proc.stdout)
        if proc.stderr:
            report.with_suffix(".stderr.log").write_bytes(proc.stderr)
    try:
        events = json.loads(proc.stdout)["events"]
        result = events[-1]
    except (ValueError, KeyError, IndexError, TypeError) as exc:
        detail = proc.stderr.decode(errors="replace").strip()
        raise RuntimeError(f"Cloner {action} produced no JSON result. {detail}") from exc
    if (proc.returncode != 0 or result.get("event") != "result"
            or result.get("status") != "ok" or result.get("exit_code") != 0):
        raise RuntimeError(f"Cloner {action}: {result.get('code')} "
                           f"{result.get('message', '')}".strip())
    return events, result


def flash_args(image, selector):
    return ["--chip", "G32S10", "--storage", "nand", "--erase-mode", "0",
            "--policy", f"firmware:0x0,{image.slot:#x}", "--image", str(image.path),
            "--device", selector]


def verify_plan(events, image, selector):
    plans = [event["data"] for event in events if event["event"] == "plan"]
    if len(plans) != 1:
        raise RuntimeError("Cloner did not return exactly one plan.")
    plan = plans[0]
    target = plan["target"]
    if (plan["profile_id"] != PROFILE
            or plan["profile_snapshot_digest"] != PROFILE_SNAPSHOT
            or target["soc"] != "g32s10"
            or target["storage"] != "sfc0-nand"
            or target["usb_boot_strategy"] != "embedded-ddr-ginfo"
            or plan["device"]["selector"] != selector
            or plan["erase_mode"] != 0 or plan["erase_scope"] != "partition"):
        raise RuntimeError("Cloner plan selected an unexpected device, profile, or erase mode.")
    writes = plan["writes"]
    if len(writes) != 1:
        raise RuntimeError("Cloner planned more or fewer than one write.")
    write = writes[0]
    if (write["policy_id"] != "firmware" or write["partition"] != "firmware"
            or write["storage"] != "sfc0-nand" or int(write["offset"], 0) != 0
            or int(write["length"], 0) != image.size
            or int(write["slot_length"], 0) != image.slot
            or write["sha256"].lower() != image.sha):
        raise RuntimeError("Cloner plan fields do not match the validated firmware image.")


def plan(options, image, selector, report=None, fake=False):
    args = flash_args(image, selector)
    if fake:
        args.extend(["--fake", "--fake-devices", "1"])
    events, result = cloner(options, "plan", args, report)
    if result.get("code") != "OK_PLAN_READY":
        raise RuntimeError("Cloner did not mark the plan ready.")
    verify_plan(events, image, selector)
    print(f"{'Offline plan' if fake else 'USB plan'}: {image.identity}, "
          f"{image.size:#x} bytes, firmware slot [0, {image.slot:#x}), "
          f"partition erase, SHA256 {image.sha}", flush=True)


def loader(options):
    _, result = cloner(options, "list")
    devices = result["devices"]
    if result["count"] == 0 and not devices:
        return None
    if result["count"] != 1 or len(devices) != 1:
        raise RuntimeError("Expected one G32S107 USB ROM loader. Check USB connections.")
    device = devices[0]
    if ((int(device["vid"], 16), int(device["pid"], 16)) != USB_IDS
            or not device["selector"].startswith("usb:")):
        raise RuntimeError("Found an unexpected USB loader.")
    return device["selector"]


@contextmanager
def reserve_fixture():
    # The same named mutex is used by the existing G32S107 host utilities.
    from ctypes import wintypes

    kernel = ctypes.WinDLL("kernel32", use_last_error=True)
    kernel.CreateMutexW.argtypes = [ctypes.c_void_p, wintypes.BOOL, wintypes.LPCWSTR]
    kernel.CreateMutexW.restype = wintypes.HANDLE
    kernel.WaitForSingleObject.argtypes = [wintypes.HANDLE, wintypes.DWORD]
    kernel.WaitForSingleObject.restype = wintypes.DWORD
    kernel.ReleaseMutex.argtypes = [wintypes.HANDLE]
    kernel.CloseHandle.argtypes = [wintypes.HANDLE]
    handle = kernel.CreateMutexW(None, False, r"Local\Ingenic_G32S107_COM18_5CF7020601_firmware")
    if not handle:
        raise ctypes.WinError(ctypes.get_last_error())
    try:
        if kernel.WaitForSingleObject(handle, 0) not in (0, 0x80):
            raise RuntimeError("COM18 firmware fixture is reserved by another process.")
        try:
            yield
        finally:
            kernel.ReleaseMutex(handle)
    finally:
        kernel.CloseHandle(handle)


@contextmanager
def console():
    import serial
    from serial.tools.list_ports import comports

    ports = [item for item in comports() if item.device.upper() == PORT]
    if (len(ports) != 1 or ports[0].serial_number != ADAPTER
            or (ports[0].vid, ports[0].pid) != (0x1A86, 0x55D3)):
        raise RuntimeError(f"{PORT} is not the expected CH343 adapter ({ADAPTER}).")
    with serial.Serial(port=None, baudrate=115200, timeout=0.12, write_timeout=1) as uart:
        uart.port = PORT
        uart.dtr = False
        uart.rts = False
        uart.open()
        yield uart


def exchange(uart, command, parse, timeout, log):
    uart.reset_input_buffer()
    uart.write(command.encode("ascii") + b"\r")
    received = bytearray()
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        chunk = uart.read(uart.in_waiting or 1)
        received.extend(chunk)
        if log:
            log.write(chunk)
            log.flush()
        parsed = parse(bytes(received).replace(b"\r", b""))
        if parsed is not None:
            return parsed
    tail = received[-300:].decode(errors="replace")
    raise TimeoutError(f"No valid response to {command!r}. Last UART output: {tail!r}")


def parse_identity(raw):
    row = re.search(rb"GLAB identity=[^\n]*\n", raw)
    if row is None:
        return None
    match = re.search(rb"\bhash=([0-9a-f]{12})(?=\s|$)", row[0])
    return match[1].decode("ascii") if match else None


def parse_guard(raw):
    checksum = re.search(rb"path=dma checksum=0x([a-fA-F0-9]+)", raw)
    if checksum is None:
        return None
    rows = re.findall(rb"(?m)^[0-9a-fA-F]{4}:((?: [0-9a-fA-F]{2})+)[ \t]*\n", raw)
    value = bytes.fromhex(b" ".join(rows).decode("ascii"))
    if len(value) != 256:
        return None
    fnv = 2166136261
    for byte in value:
        fnv = ((fnv ^ byte) * 16777619) & 0xFFFFFFFF
    return value if fnv == int(checksum[1], 16) else None


def inspect_board(expected, log=None):
    with console() as uart:
        uart.write(b"\x03")
        time.sleep(0.12)
        actual = exchange(uart, "graphics_lab identity", parse_identity, 7, log)
        if expected and actual != expected:
            raise RuntimeError(f"Running firmware ID {actual} differs from expected {expected}.")
        guard = exchange(uart, "sfc_nand_dma_read 32 0 0 256 1", parse_guard, 8, log)
    print(f"{PORT} running {actual}; NAND 0x400000 sample SHA256 "
          f"{hashlib.sha256(guard).hexdigest()}", flush=True)
    return guard


def pulse_reset(bootloader):
    with console() as uart:
        uart.rts = bootloader
        if bootloader:
            time.sleep(0.010)
        uart.dtr = True
        time.sleep(0.086)
        uart.dtr = False
        time.sleep(0.100)
        uart.rts = False
    time.sleep(1.5)


def enter_loader(options):
    if loader(options) is not None:
        raise RuntimeError("A USB loader is already present before COM18 reset.")
    pulse_reset(bootloader=True)
    deadline = time.monotonic() + 12
    while time.monotonic() < deadline:
        selector = loader(options)
        if selector:
            return selector
        time.sleep(0.3)
    raise TimeoutError("The COM18 reset did not enumerate the A108:C309 loader.")


def reset_claimed_fixture(options, selector):
    visible = loader(options)
    if visible is not None and visible != selector:
        raise RuntimeError("A different USB loader is present. Check the cables before recovery.")
    pulse_reset(bootloader=False)


def burn(options, image, selector, report):
    print(f"Writing firmware {image.identity} through {selector}", flush=True)
    events, result = cloner(options, "burn", flash_args(image, selector), report, timeout=165)
    verify_plan(events, image, selector)
    completed = any(event.get("phase") == "write" and event.get("step") == "firmware"
                    and int(event.get("done", 0)) == int(event.get("total", 0)) == image.size
                    for event in events)
    if result.get("code") != "OK" or not completed:
        raise RuntimeError("Cloner did not confirm completion of the whole firmware write.")


def check_boot(options, image, selector, log):
    try:
        return inspect_board(image.identity, log)
    except TimeoutError:
        reset_claimed_fixture(options, selector)
        return inspect_board(image.identity, log)


def ensure_guard(before, after):
    if before != after:
        raise RuntimeError("Protected NAND sample at 0x400000 changed. Stop and investigate.")


def flash(options, current, candidate):
    with reserve_fixture():
        reports = options.reports / (datetime.now().strftime("%Y%m%d-%H%M%S-%f")
                                     + f"-{candidate.identity}")
        reports.mkdir(parents=True)
        print(f"Reports: {reports}", flush=True)
        with (reports / "uart.log").open("wb") as log:
            plan(options, current, "usb:fake-1", reports / "rollback-offline-plan.json", fake=True)
            plan(options, candidate, "usb:fake-1", reports / "candidate-offline-plan.json", fake=True)
            if loader(options) is not None:
                raise RuntimeError("A USB loader is already visible. Start with this board running.")
            guard = inspect_board(current.identity, log)
            selector = enter_loader(options)
            try:
                plan(options, candidate, selector, reports / "candidate-usb-plan.json")
            except FAILURES:
                reset_claimed_fixture(options, selector)
                raise
            try:
                burn(options, candidate, selector, reports / "candidate-burn.json")
                updated_guard = check_boot(options, candidate, selector, log)
            except FAILURES as error:
                print(f"Update failed: {error}. Attempting one firmware rollback.", flush=True)
                try:
                    if loader(options) is not None:
                        reset_claimed_fixture(options, selector)
                    recovery = enter_loader(options)
                    if recovery != selector:
                        raise RuntimeError("USB selector changed before rollback.")
                    plan(options, current, recovery, reports / "rollback-usb-plan.json")
                    burn(options, current, recovery, reports / "rollback-burn.json")
                    ensure_guard(guard, check_boot(options, current, recovery, log))
                except FAILURES as recovery_error:
                    raise RuntimeError(f"Rollback could not be verified: {recovery_error}. "
                                       f"See {reports}") from error
                raise RuntimeError(f"Previous firmware {current.identity} restored and verified. "
                                   f"See {reports}") from error
            ensure_guard(guard, updated_guard)
            print(f"Updated to {candidate.identity}; protected NAND sample matches.", flush=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--cloner", type=Path, default=DEFAULT_CLONER)
    parser.add_argument("--runtime", type=Path, default=DEFAULT_RUNTIME)
    parser.add_argument("--reports", type=Path, default=DEFAULT_REPORTS)
    commands = parser.add_subparsers(dest="command", required=True)
    offline = commands.add_parser("plan", help="Validate a candidate using a simulated USB loader")
    offline.add_argument("image", nargs=3, metavar="ID_IMAGE_SHA")
    inspect = commands.add_parser("inspect", help="Read the running board, without reset or flash")
    inspect.add_argument("--expect", metavar="ID")
    update = commands.add_parser("flash", help="Write the firmware slot and verify the running board")
    update.add_argument("--current", nargs=3, required=True, metavar=("ID", "IMAGE", "SHA"))
    update.add_argument("--next", nargs=3, required=True, metavar=("ID", "IMAGE", "SHA"))
    options = parser.parse_args()
    try:
        if os.name != "nt":
            raise RuntimeError("Run this CLI on the Windows host connected to the fixture.")
        options.cloner = options.cloner.resolve(strict=True)
        options.runtime = options.runtime.resolve(strict=True)
        options.reports = options.reports.resolve()
        if options.command == "plan":
            plan(options, Image.check(options.image), "usb:fake-1", fake=True)
        elif options.command == "inspect":
            with reserve_fixture():
                if loader(options) is not None:
                    raise RuntimeError("Boot ROM is visible. Inspect needs the running firmware.")
                inspect_board(options.expect)
        else:
            flash(options, Image.check(options.current), Image.check(options.next))
    except CLI_FAILURES as exc:
        print(f"Error: {exc}", file=sys.stderr)
        return 1
    except KeyboardInterrupt:
        print("Interrupted. Check the report and board state before any retry.", file=sys.stderr)
        return 130
    return 0


if __name__ == "__main__":
    sys.exit(main())
