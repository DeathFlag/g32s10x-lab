#!/usr/bin/env python3
"""Local/CI dependency gate. Run from any directory with Python 3 and a host cc."""
import hashlib
import json
import os
from pathlib import Path
import re
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[1]
TREES = ['libs/' + x for x in ('graphics', 'graphics3d', 'image_accel', 'coproc')]
TREES += ['apps', 'benchmarks/graphics_ops', 'examples']
# These are processors' private device implementations and transport headers,
# never public algorithm dependencies. The two clock shells are board probes.
HARDWARE = {
    'libs/image_accel/image_accel_tnpu.c', 'libs/image_accel/image_accel_v0_host.c',
    'libs/image_accel/include/image_accel_v0_wire.h',
    'libs/image_accel/include/image_accel_v0_psram_wire.h',
    'apps/graphics_showcase/graphics_lab_clocks.c',
    'apps/graphics_squad/squad_clocks.c',
    'apps/plant_life/garden_image_clocks.c',
    # Dedicated device firmware implements the wire protocol, never a V1 application.
    'apps/image_accel_v0/main.c',
}
# M2 direct video plane and scan telemetry. Only these exact reviewed
# bytes may use the existing board service calls. No directory exemption.
DIRECT_VIDEO = {
    'apps/usb_display/usb_display.c':
        'da637107fa96c6b2a4ba6fcc9f626b6d002f8fa7ff69ae4e9c74aca129f3d2ab',
    'apps/usb_display/usb_display_hub.c':
        '713e66d564eadeeff3ebd29a3fe2a38adf981da856c5fdfc2e4c2a98a6d9b10b',
    'apps/usb_display/usb_display_bench.c':
        '3aab03fd4fd73ce8a7be38ac7cee665861472fc16d9e6462a74e6f4c837972bd',
    'apps/usb_display/ui/themes/handheld_rt/rt_worker.c':
        'a6bfa2263828603809cc9c737611b26ebc1d3758bc2663497accdc26e30fa4f3',
}
BAD = re.compile(r'(?:hal|ll)_dpu|dpu_regs|\bDPU\s*[,)]|(?:DPU|CPM|DSI|LCD|IPU|TFT)\s*->|layer_site|'
                 r'(?:G32S1[01]|TFT0[57]0|FW050|ST7102|KWH035|ST77\d\d|JD9\d{3}|ILI9\d{3}|V30A05T)|'
                 r'0x(?:[89a-f]2|12)0[01][\da-f]{4}|0x3100\b|IMAGE_ACCEL_V0_SRAM_|'
                 r'\b(?:fb_dpu\w*|fb_pan_display|fb_set_layer\w*|board_lcd_\w*|ipc_msg_\w*)\b|'
                 r'\b(?:dsi_regs|fb_dpu|board_lcd|ipc_msg)\.h\b|'
                 r'image_accel_v0(?:_psram)?_wire\.h|(?:^|/)ports/soc/g32s10/', re.I)
TOKEN = re.compile(r'//[^\n]*|/\*.*?\*/|"(?:[^"\\]|\\.)*"', re.S)


def violations(src):
    # Preserve quoted include names. The existing model badge in the game is
    # UI content. Recognize only that call, never a configuration dependency.
    src = TOKEN.sub(lambda m: m[0] if m[0].startswith('"') else ' ' + '\n'*m[0].count('\n'),
                    src.replace('\\\n', ''))
    return [(n, m[0]) for n, line in enumerate(src.splitlines(), 1)
            for m in [BAD.search(line)] if m]


def cmake_violations(src):
    return [(n, line.strip()) for n, line in enumerate(src.splitlines(), 1)
            if not line.lstrip().startswith('#') and
            re.search(r'ports/+soc/+', line.replace('\\', '/'), re.I)]


def main():
    if not cmake_violations('include("${LAB_ROOT}/ports/soc/other/panel.cmake")'):
        sys.exit('checker missed board-specific CMake path')
    probes = ('#include "dpu_regs.h"', 'DPU /*x*/ ->status', 'DPU->layer_site',
                  'CONFIG_G32S107', 'TFT050_V30A05T', '0x12000000U', '0x12010000',
                  'll_dpu_get_status(DPU)', '#include "hal_dpu.h"', 'fb_pan_display(handle, 1)',
                  'fb_dpu_register_buffers(panel,2)', '#include "board_lcd.h"',
                  'ipc_msg_send_to_core(id, message, size)', 'board_lcd_backlight_set(1)')
    for probe in probes:
        if not violations(probe):
            sys.exit('checker missed ' + probe)
    errors = {}
    checked = {}
    for path in sorted((ROOT / 'apps').rglob('CMakeLists.txt')):
        name = path.relative_to(ROOT).as_posix()
        raw = path.read_bytes()
        checked[name] = hashlib.sha256(raw).hexdigest()
        matches = cmake_violations(raw.decode('utf8'))
        if matches:
            errors[name] = matches
    for tree in TREES:
        for path in sorted((ROOT / tree).rglob('*')):
            if path.suffix not in ('.h', '.c', '.inc', '.inl'):
                continue
            name = path.relative_to(ROOT).as_posix()
            if name in HARDWARE or 'tests' in path.parts or 'perf_tests' in path.parts or 'hub_tests' in path.parts:
                continue
            raw = path.read_bytes()
            src = raw.decode('utf8')
            checked[name] = hashlib.sha256(raw).hexdigest()
            if name.startswith('apps/coin_push_rpg/'):
                # Legacy optimized renderer build flag, also used by host emulation.
                src = re.sub(r'(?m)^#ifdef CPR_BOARD_G32S107$', '#ifdef CPR_OPTIMIZED', src)
                if name.endswith('/cpr_font.c'):
                    src = src.replace(',0x3100,0x6000,', ',12544,0x6000,')
            matches = violations(src)
            if DIRECT_VIDEO.get(name) == checked[name]:
                matches = [(line, token) for line, token in matches if token not in {
                    'fb_pan_display', 'board_lcd_backlight_set', 'board_lcd_init',
                    'board_lcd.h', 'fb_dpu_on_scan_end'}]
            if matches:
                errors[name] = matches
    standalone = ['gfx.h', 'gfx_display.h', 'gfx_device.h', 'graphics565.h',
                  'graphics565_damage.h', 'graphics3d.h', 'coproc.h', 'image_accel.h']
    for header in standalone:
        subprocess.run([os.environ.get('CC', 'cc'), '-std=c11', '-Werror', '-fsyntax-only',
                        '-Ilibs/graphics/include', '-Ilibs/graphics3d/include',
                        '-Ilibs/image_accel/include', '-Ilibs/coproc', '-xc', '-'], cwd=ROOT,
                       input='#include "' + header + '"\n', text=True, check=True,
                       env={k: v for k, v in os.environ.items()
                            if k not in ('CPATH', 'C_INCLUDE_PATH', 'CPLUS_INCLUDE_PATH')})
    print(json.dumps(dict(checked=len(checked), fingerprints=checked,
                          standalone=standalone, hardware=sorted(HARDWARE),
                          direct_video=DIRECT_VIDEO, counterexamples=len(probes) + 1, violations=errors), indent=2))
    if errors:
        sys.exit(str(errors))
    if not DIRECT_VIDEO.keys() <= checked.keys():
        sys.exit('missing direct video sources')
    if len(checked) < 50:
        sys.exit('missing required sources')


if __name__ == '__main__':
    main()
