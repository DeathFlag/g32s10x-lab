"""Exercise the real application include with two profiles in a disposable Lab."""
import hashlib
import json
import os
from pathlib import Path
import shutil
import subprocess
import tempfile

root = Path(__file__).resolve().parents[2]
cmake, = (Path(os.environ['IM_SDK_ROOT']) / 'tools/cmake').glob('*/cmake-*/bin/cmake')


def app_tree():
    return {p.relative_to(app): hashlib.sha256(p.read_bytes()).hexdigest()
            for p in app.rglob('*') if p.is_file()}


with tempfile.TemporaryDirectory() as d:
    lab = Path(d)
    for part in ['ports', 'libs/graphics', 'cmake', 'apps/space_sandbox', 'targets']:
        shutil.copytree(root / part, lab / part)
    app = lab / 'apps/space_sandbox'
    before = app_tree()
    (lab / 'targets/sim.json').write_text(json.dumps({'display_port': 'sim/sim.cmake'}))
    port = lab / 'ports/sim'
    port.mkdir()
    shutil.copyfile(root / 'tests/gfx/sim.cmake', port / 'sim.cmake')
    shutil.copyfile(root / 'tests/gfx/sim.c', port / 'sim.c')
    shutil.copyfile(lab / 'ports/soc/g32s10/evb/evb_display.h', port / 'evb_display.h')
    (port / 'run.c').write_text("""
#include "evb_display.h"
#include "sandbox_board.h"
#include <assert.h>
int main(void)
{
    gfx_surface_t s;
    assert(!evb_chain_start(SANDBOX_WIDTH, SANDBOX_HEIGHT, 0, false));
    assert(evb_chain_active());
    assert(!gfx_swapchain_acquire(gfx_panel_chain(), &s));
    assert(s.width == SANDBOX_WIDTH && s.height == SANDBOX_HEIGHT);
    assert(!gfx_swapchain_present(gfx_panel_chain(), 17, NULL));
    assert(gfx_panel_chain()->pipeline.presented == 1);
    assert(!evb_chain_stop() && !evb_chain_active());
}
""")
    (lab / 'CMakeLists.txt').write_text('''
cmake_minimum_required(VERSION 3.19)
project(port_test C)
set(SDK_FIRMWARE_TARGET firmware)
add_library(firmware STATIC)
set(LAB_APP space_sandbox)
set(CONFIG_MIDDLEWARE_FB ON)
set(CONFIG_DRIVER_DPU ON)
set(CONFIG_DRIVER_DSI ON)
set(CONFIG_DEVICE_LCD_TFT050_V30A05T ON)
include(ports/im_sdk/CMakeLists.txt)
''')
    for board in ('g32s107_evb', 'sim'):
        build = lab / board
        subprocess.run([cmake, '-S', lab, '-B', build, '-DLAB_BOARD=' + board,
                        '-DCMAKE_EXPORT_COMPILE_COMMANDS=ON'], check=True)
        cmds = json.loads((build / 'compile_commands.json').read_bytes())
        files = {Path(row['file']).name for row in cmds}
        assert {'sandbox_board.c', 'main.c', 'graphics565_swapchain.c'} <= files
        assert ({'evb_display.c', 'display.c', 'sim.c'} & files) == (
            {'sim.c'} if board == 'sim' else {'evb_display.c', 'display.c'})
        assert all('-Werror=incompatible-pointer-types' in row['command'] for row in cmds
                   if '/ports/' in row['file'])
        if board == 'sim':
            import shlex
            # Build the actual source subset selected by the unmodified app.
            objects = []
            for row in cmds:
                if Path(row['file']).name in {'sim.c', 'graphics565_damage.c', 'graphics565_swapchain.c'}:
                    args = shlex.split(row['command'])
                    obj = build / (Path(row['file']).stem + '.o')
                    args[args.index('-o') + 1] = str(obj)
                    subprocess.run(args, cwd=build, check=True)
                    objects.append(obj)
            exe = build / 'probe'
            subprocess.run(['cc', '-I', port, '-I', app, '-I', lab / 'libs/graphics/include',
                            port / 'run.c', *objects, '-o', exe], check=True)
            subprocess.run([exe], check=True)
        assert before == app_tree()
        print('PASS', board, 'space_sandbox selection, identical application and CMake')
    # Run the actual command on an injected path. Other checks must still succeed.
    for part in ['tools', 'libs/graphics3d', 'libs/image_accel', 'libs/coproc', 'apps/usb_display']:
        shutil.copytree(root / part, lab / part)
    f = app / 'CMakeLists.txt'
    with f.open('a') as out:
        print('include("${LAB_ROOT}/ports/soc/other/board.cmake")', file=out)
    bad = subprocess.run(['python3', lab / 'tools/check_gfx.py'], capture_output=True)
    assert bad.returncode == 1 and list(json.loads(bad.stdout)['violations']) == [
        'apps/space_sandbox/CMakeLists.txt'], bad.stderr
    print('PASS injected ports/soc/ include rejected')
