"""Build a true standalone single-file Windows executable for THE HUB V3 Console.

Bundles Python runtime, all Python modules, native libusb/hidapi DLLs,
app.ico, and G32MusicCapture.exe into ONE single self-contained .exe.

Usage:
    python build_onefile.py
    python build_onefile.py --output C:\\path\\to\\THE_HUB_Console_V3.exe
"""
from __future__ import annotations

import argparse
import hashlib
from pathlib import Path
import shutil
import subprocess
import sys


def sha256(path: Path) -> str:
    h = hashlib.sha256()
    with path.open("rb") as f:
        for chunk in iter(lambda: f.read(65536), b""):
            h.update(chunk)
    return h.hexdigest()


def main() -> int:
    here = Path(__file__).resolve().parent
    default_out = here.parents[3] / "artifacts" / "THE_HUB_Console_V3.exe"

    parser = argparse.ArgumentParser(description="Build standalone single-file THE HUB Console .exe")
    parser.add_argument("--name", default="THE_HUB_Console_V3", help="Executable base name")
    parser.add_argument("--output", default=str(default_out), help="Final output .exe path")
    parser.add_argument("--clean", action="store_true", help="Clean temporary build dir after finish")
    args = parser.parse_args()

    entry = here / "g32_console.py"
    icon = here / "app.ico"
    music_helper = here / "G32MusicCapture.exe"
    for req in (entry, icon, music_helper):
        if not req.is_file():
            raise FileNotFoundError(f"Missing required build input: {req}")

    work_root = here / "_build_onefile"
    dist_dir = work_root / "dist"
    build_dir = work_root / "build"
    spec_dir = work_root / "spec"
    if work_root.exists():
        shutil.rmtree(work_root, ignore_errors=True)
    work_root.mkdir(parents=True, exist_ok=True)

    hidden_imports = [
        "anchorage_scene",
        "hub_bridge",
        "hub_music",
        "hub_music_assets",
        "hub_music_source",
        "hub_volume",
        "usb_display_stream",
        "usb.backend.libusb1",
        "libusb_package",
        "hid",
        "mss",
        "bettercam",
        "comtypes",
        "comtypes.stream",
        "PIL._tkinter_finder",
    ]

    excludes = [
        "matplotlib",
        "scipy",
        "pandas",
        "pytest",
        "IPython",
        "jupyter",
        "notebook",
        "PyQt5",
        "PyQt6",
        "PySide6",
        "wx",
        "torch",
        "tensorflow",
        "sklearn",
    ]

    cmd = [
        sys.executable, "-m", "PyInstaller",
        "--noconfirm",
        "--clean",
        "--onefile",
        "--windowed",
        "--name", args.name,
        "--icon", str(icon),
        "--distpath", str(dist_dir),
        "--workpath", str(build_dir),
        "--specpath", str(spec_dir),
        "--paths", str(here),
        "--add-data", f"{icon};.",
        "--add-binary", f"{music_helper};.",
        "--collect-data", "libusb_package",
        "--collect-binaries", "libusb_package",
        "--collect-binaries", "hid",
        "--collect-submodules", "bettercam",
        "--collect-submodules", "comtypes",
    ]
    for mod in hidden_imports:
        cmd.extend(["--hidden-import", mod])
    for ex in excludes:
        cmd.extend(["--exclude-module", ex])
    cmd.append(str(entry))

    print("Running PyInstaller --onefile build...")
    res = subprocess.run(cmd, cwd=str(here))
    if res.returncode != 0:
        return res.returncode

    built_exe = dist_dir / f"{args.name}.exe"
    if not built_exe.is_file():
        raise RuntimeError(f"Expected output not found: {built_exe}")

    out_path = Path(args.output).resolve()
    out_path.parent.mkdir(parents=True, exist_ok=True)
    shutil.copy2(built_exe, out_path)

    size_mb = out_path.stat().st_size / (1024 * 1024)
    digest = sha256(out_path)
    print("\n============================================================")
    print(f"SINGLE-FILE EXE READY: {out_path}")
    print(f"  Size   : {out_path.stat().st_size:,} bytes ({size_mb:.2f} MiB)")
    print(f"  SHA-256: {digest}")
    print("============================================================")

    if args.clean:
        shutil.rmtree(work_root, ignore_errors=True)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
