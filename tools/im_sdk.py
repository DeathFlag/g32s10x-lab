"""Read-only IMDE integration for G32S107 on Linux/WSL."""
import hashlib
import json
import os
from pathlib import Path
import shutil
import subprocess

LEGACY = {'code/middleware/' + name for name in ('graphics', 'graphics3d', 'image_accel')}
PANEL = 'code/devices/lcd/tft050_v30a05t/Kconfig'


def sha(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def check(condition, message):
    if not condition:
        raise ValueError(message)


def snapshot(root):
    state = {}
    for sub in ('.', 'app', 'test', 'components', 'code/third_party/lvgl8'):
        folder = root / sub
        if (folder / '.git').exists():
            status = subprocess.check_output(
                ['git', '--no-optional-locks', 'status', '-zbuall', '--porcelain=v1'], cwd=folder)
            state[sub] = hashlib.sha256(status).hexdigest()
    dot = root / '.config'
    state['.config'] = sha(dot) if dot.is_file() else None
    return state


def write_changed(path, data):
    check(not path.is_symlink(), f'Unsafe output link: {path}')
    if not path.exists() or path.read_bytes() != data:
        tmp = path.with_name(path.name + '.lab-new')
        with tmp.open('xb') as stream:
            stream.write(data)
        tmp.replace(path)


SDK_LOCKS = ('strict', 'patches', 'off')


def inputs(lab, sdk, assets, spec, sdk_lock='patches'):
    check(sdk_lock in SDK_LOCKS, 'Unknown SDK lock mode')
    family = spec.get('sdk', 'inputs')
    lock = json.loads((lab / 'sdk' / (family + '.json')).read_bytes())
    # The base maps contain the 27 patched code paths and the 792-specific
    # drivers. Classify these before merging vendor dependency lists.
    base = lock['sha256']
    required = {p for p in base if p.startswith('code/')}
    required.update(('Kconfig', 'CMakeLists.txt', 'imde.json', lock['spl']))
    target = Path(spec['app']).name
    if sdk_lock != 'off':
        extra = lab / 'sdk' / ('deps-' + family + '.json')
        for group, items in json.loads(extra.read_bytes()).items():
            if target in group.split(','):
                for key, value in items.items():
                    check(base.setdefault(key, value) == value, f'Conflicting SDK locks: {key}')
    pinned = {}
    for name, expected in base.items():
        f = sdk / name
        check(f.is_file(), f'Missing SDK input: {name}')
        if sdk_lock == 'strict' or (sdk_lock == 'patches' and name in required):
            check(sha(f) == expected, f'SDK input mismatch: {name} (see sdk/patches.md)')
            pinned[name] = expected
    # The manifest digest covers only hashes actually enforced by this mode.
    lock['sha256'] = pinned
    private = json.loads((lab / 'targets/private.json').read_bytes())
    groups = set(spec.get('assets', []))
    if 'usb_display' in groups and assets:
        check(not (assets / 'usb_display/ui/core/fonts/music_cn.h').exists(),
              'Unpinned optional HUB music_cn.h in production assets')
    if spec['core'] == 'v1':
        groups.add('board')
    used = {k: v for k, v in private.items() if k.split('/')[0] in groups}
    for name, expected in used.items():
        check(assets and (assets / name).is_file(), f'Missing LAB_PRIVATE_ASSETS_ROOT/{name}')
        check(sha(assets / name) == expected, f'Private asset SHA-256 mismatch: {name}')
    return lock, used


def make_view(sdk, view, assets, spec, lock):
    """Materialize control files. Only data/source leaves and tool distributions are links."""
    spl = lock['spl']
    if view.exists():
        check(not view.is_symlink() and (view / '.lab-ready').is_file(), 'Incomplete or foreign view')
    view.mkdir(exist_ok=True)
    for sub in ['CMakeLists.txt', 'Kconfig', 'CMakePresets.json', 'imde.json', '.clang-format']:
        if (sdk / sub).exists():
            write_changed(view / sub, (sdk / sub).read_bytes())
    (view / 'tools').mkdir(exist_ok=True)
    for name in ['python', 'make', 'cmake', 'toolchains']:
        link = view / 'tools' / name
        src = sdk / 'tools' / name
        if not link.is_symlink():
            link.symlink_to(src)
        check(link.resolve() == src.resolve(), f'Unexpected tool path {link}')
    for sub in ('cmake', 'tools/imde', 'tools/secure_image', 'main', 'config',
                'code', 'components', 'test'):
        for base, dirs, files in os.walk(sdk / sub):
            rel = Path(base).relative_to(sdk)
            dirs[:] = [d for d in dirs if d not in ('.git', '__pycache__')
                       and str(rel / d) not in LEGACY | {'test/g32s10/module/llm_bench'}]
            dest = view / rel
            check(not dest.is_symlink(), f'Unsafe directory: {rel}')
            dest.mkdir(exist_ok=True)
            for name in files:
                key = str(rel / name)
                src, dst = sdk / key, view / key
                if key == spl and spec['core'] == 'v1':
                    write_changed(dst, (assets / 'board' / name).read_bytes())
                elif key == PANEL:
                    data = src.read_bytes()
                    if spec.get('hz') == 60:
                        data = data.replace(b'range 25 50', b'range 25 60')
                    write_changed(dst, data)
                elif sub in ('cmake', 'tools/imde', 'tools/secure_image', 'main', 'config') or (
                        'Kconfig' in name or name.endswith(('.cmake', 'CMakeLists.txt', '.py', '.ld'))):
                    write_changed(dst, src.read_bytes())
                    if os.access(src, os.X_OK):
                        dst.chmod(0o755)
                elif not dst.is_symlink():
                    dst.symlink_to(src)
                else:
                    check(os.readlink(dst) == str(src), f'Unexpected SDK leaf {key}')
    write_changed(view / '.lab-ready', b'M1\n')


def configure(view, config, spec, worker):
    import sys
    sys.path.insert(0, str(next((view / 'tools/imde/wheels').rglob('kconfiglib.py')).parent))
    import kconfiglib
    os.environ['srctree'] = str(view)
    k = kconfiglib.Kconfig(str(view / 'Kconfig'), warn=False)
    k.load_config(str(config))
    for key, value in spec.get('overlay', {}).items():
        k.syms[key].set_value(value)
        check(k.syms[key].str_value == value, key)
    if worker:
        for key in ['G32S10_V1_BOOT_V0', 'G32S10_V0_IPC']:
            k.syms[key].set_value(2)
            check(k.syms[key].str_value == 'y', key)
        k.syms['G32S10_V1_BOOT_V0_BIN_FILE'].set_value(str(worker))
        check(k.syms['G32S10_V1_BOOT_V0_BIN_FILE'].str_value == str(worker), 'Worker path rejected')
    if 'hz' in spec:
        hz = k.syms['LCD_TFT050_V30A05T_REFRESH_HZ']
        hz.set_value(str(spec['hz']))
        check(hz.str_value == str(spec['hz']), 'Panel clock overlay rejected')
    expected = (['BUILD_CORE_V0', 'G32S10_V0_RUN_IN_SRAM_ONLY', 'G32S10_V0_IPC']
                if spec['core'] == 'v0' else ['BUILD_CORE_V1', 'BOARD_G32S107_EVB',
                'SPL_BIN_G32S10_SPL_SFCNAND_EFUSE_792_UART0', 'FIRMWARE_PREPEND_SPL'])
    for name in expected:
        check(k.syms[name].str_value == 'y', f'Invalid defconfig: {name}')
    tmp = view / '.lab-config'
    k.write_config(str(tmp), save_old=False)
    write_changed(view / '.config', tmp.read_bytes())
    tmp.unlink()


def compile_sdk(view, out, app, spec, options, jobs):
    tools = view / 'tools'
    imde = [tools / 'python/linux/bin/python3', tools / 'imde/imde.py',
            '-C', view, '-B', out, '--no-preset']
    cache = dict(SDK_APP_DIR=app, CMAKE_BUILD_TYPE='Release',
                 CMAKE_EXPORT_COMPILE_COMMANDS='ON', **spec['options'], **options)
    flags = [arg for k, v in cache.items() for arg in ('-D', f'{k}={v}')]
    subprocess.run(imde + flags + ['configure'], cwd=view, check=True)
    ninja = tools / 'make/linux/ninja'
    subprocess.run([ninja, '-d', 'keepdepfile', '-j', str(jobs)], cwd=out, check=True)
