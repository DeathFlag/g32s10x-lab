#!/usr/bin/env python3
"""G32S107 Lab build front end. Never configure or build in IM_SDK_ROOT."""
import argparse
import fcntl
import hashlib
import json
import os
from pathlib import Path
import re
import shlex
import shutil
import subprocess
import sys

sys.dont_write_bytecode = True
import lab_package
from im_sdk import SDK_LOCKS, check, compile_sdk, configure, inputs, make_view, sha, snapshot, write_changed

LAB = Path(__file__).resolve().parents[1]
TARGETS = json.loads((LAB / 'targets/g32s107_evb.json').read_bytes())['production']


def external(key):
    return Path(os.environ[key]).resolve(strict=True) if os.environ.get(key) else None


def record(root, spec, lock, assets, worker, state):
    out = root / 'build'
    base = 'g32s10_' + spec['core']
    art = out / 'artifacts'
    elf = art / (base + '.elf')
    image = art / (base + '.bin')
    pkg = image
    if spec['core'] == 'v1':
        pkg = art / 'spl_with_zero.bin'
        spl = root / 'sdk' / lock['spl']
        check(spl.stat().st_size == 32768 and sha(spl) == assets['board/' + spl.name],
              'Unexpected boot loader')
        check(pkg.read_bytes() == spl.read_bytes() + image.read_bytes(), 'Package differs from SPL + payload')
    payload = image.read_bytes()
    check(not any(s in payload for s in [b'/mnt/' + b'c/', b'/' + b'home/', b'/dev/shm/', b'POISONED_SDK_LEGACY_COPY']),
          'Embedded local path or poison marker')
    commands = json.loads((out / 'compile_commands.json').read_bytes())
    roots = {root / 'sdk': 'SDK', out: 'BUILD', LAB: 'LAB'}
    private = external('LAB_PRIVATE_ASSETS_ROOT')
    if private:
        roots[private] = 'ASSETS'

    def logical(p):
        p = Path(os.path.abspath(p))
        for base_dir in sorted(roots, key=lambda x: -len(x.parts)):
            if base_dir in p.parents:
                return roots[base_dir] + '/' + str(p.relative_to(base_dir))
        raise ValueError(f'Unattributed compilation input {p}')

    sources = {}
    flags = set()
    for row in commands:
        src = Path(row['directory']) / row['file']
        sources[logical(src)] = sha(src)
        args = shlex.split(row['command'])
        flags.update(a for a in args if a.startswith(('-march=', '-mabi=', '-O', '-flto', '-mfpu=')))
    nm = next((root / 'sdk/tools/toolchains').glob('*/bin/riscv32-unknown-elf-nm'))
    syms = subprocess.check_output([nm, '-nS', elf])
    (out / 'symbols.txt').write_bytes(syms)
    sections = subprocess.check_output([nm.with_name(nm.name[:-2] + 'size'), '-A', elf], text=True)
    sizes = {m[1]: int(m[2]) for m in re.finditer(r'^(\.\S+)\s+(\d+)\s+', sections, re.M)}
    deps = sorted(out.rglob('*.d'))
    linker = art / (base + '.map')
    check(deps and syms and sizes and linker.stat().st_size, 'Missing dependency, symbol or link evidence')
    legacy = re.compile(rb'/code/middleware/(?:graphics(?:3d)?|image_accel)(?:/|[ \n])|POISONED_SDK_LEGACY_COPY')
    evidence = [out / 'compile_commands.json', linker, out / 'symbols.txt'] + deps
    libraries = set()
    for file in evidence:
        data = file.read_bytes()
        if file.name == 'compile_commands.json':
            data = re.sub(rb'-ffile-prefix-map=[^"]*?=SDK/code/middleware', b'', data)
        check(not legacy.search(data), f'Legacy SDK dependency: {file}')
        libraries.update(m.decode() for m in re.findall(rb'/libs/(graphics3d|graphics|image_accel|coproc)/', data))
    check(any(q.startswith('LAB/apps/') for q in sources), 'Application source not supplied by Lab')
    report = dict(target=root.name, core=spec['core'], board='g32s107_evb', profile=spec.get('profile', 'production'),
                  options=spec, sdk=spec.get('sdk', 'inputs'), sdk_before_after=state,
                  sources=sources, libraries=sorted(libraries), dependencies=len(deps),
                  private=assets, worker=sha(worker) if worker else None,
                  defconfig=sha(LAB / spec['config']), config=sha(root / 'sdk/.config'),
                  tool_inputs=hashlib.sha256(json.dumps(lock['sha256'], sort_keys=True).encode()).hexdigest(),
                  linker_scripts={str(p.relative_to(out)): sha(p) for p in (out / 'generated').rglob('*.ld')},
                  flags=sorted(flags), sections=sizes, compiler=sha(Path(shlex.split(commands[0]['command'])[0])),
                  map=sha(linker), elf=sha(elf), payload=sha(image), image=sha(pkg),
                  package=pkg.name, bytes=pkg.stat().st_size)
    report['sdk_lock'] = os.environ['LAB_SDK_LOCK']
    report['sdk_pinned_files'] = len(lock['sha256'])
    report['image_path'] = pkg.relative_to(root).as_posix()
    metadata = lab_package.build_metadata(LAB, root.name, spec, report['worker'], report['compiler'])
    report.update(metadata)
    if root.name in lab_package.GAMES:
        tag = lab_package.GAMES[root.name]
        identity = metadata['build_digest'][:12]
        main = LAB / 'apps' / root.name / 'main.c'
        defs = [[arg for arg in shlex.split(row['command']) if arg.startswith(f'-D{tag}_BOARD_IDENTITY=')]
                for row in commands if Path(row['directory']) / row['file'] == main]
        check(defs and all(d == [f'-D{tag}_BOARD_IDENTITY="{identity}"'] for d in defs)
              and identity.encode() + b'\0' in payload,
              'Game source, compiled identity and payload disagree')
        report['identity'] = identity
    return report


def build_one(root, spec, sdk, worker):
    view = root / 'sdk'
    out = root / 'build'
    assets = external('LAB_PRIVATE_ASSETS_ROOT')
    lock, used = inputs(LAB, sdk, assets, spec, os.environ['LAB_SDK_LOCK'])
    make_view(sdk, view, assets, spec, lock)
    configure(view, LAB / spec['config'], spec, worker)
    options = dict(LAB_TREE=LAB, LAB_BOARD='g32s107_evb', LAB_APP=spec['app'], LAB_ASSETS=assets or '',
                   CMAKE_PROJECT_INCLUDE=LAB / 'cmake/Paths.cmake')
    if root.name in lab_package.GAMES:
        compiler, = (view / 'tools/toolchains').glob('*/bin/riscv32-unknown-elf-gcc')
        metadata = lab_package.build_metadata(LAB, root.name, spec,
                                              sha(worker) if worker else None, sha(compiler))
        options['LAB_BUILD_IDENTITY'] = metadata['build_digest'][:12]
    compile_sdk(view, out, LAB / 'ports/im_sdk', spec, options, int(os.environ['LAB_JOBS']))
    report = record(root, spec, lock, used, worker, json.loads(os.environ['LAB_STATE']))
    write_changed(root / '.manifest.pending', (json.dumps(report, indent=2, sort_keys=True) + '\n').encode())
    print(root.name, report['image'], flush=True)


def sandbox(root, name, sdk, worker, jobs, mode, spec):
    # A private, writable mount for this target only. The SDK, Lab sources, host
    # home, private assets and even other targets' work directories stay read-only.
    state = snapshot(sdk)
    env = dict(PATH='/usr/local/bin:/usr/bin:/bin', LANG='C.UTF-8', LC_ALL='C.UTF-8',
               GIT_OPTIONAL_LOCKS='0', PYTHONDONTWRITEBYTECODE='1', HOME=str(root / 'home'),
               TMPDIR=str(root / 'tmp'), TMP=str(root / 'tmp'), TEMP=str(root / 'tmp'),
               XDG_CACHE_HOME=str(root / 'tmp'), LAB_STATE=json.dumps(state),
               LAB_SDK_LOCK=mode, LAB_SPEC=json.dumps(spec), LAB_JOBS=str(jobs), LAB_PRIVATE_ASSETS_ROOT=str(external('LAB_PRIVATE_ASSETS_ROOT') or ''))
    for d in ('home', 'tmp'):
        check(not (root / d).is_symlink(), 'Unsafe scratch directory')
        (root / d).mkdir(exist_ok=True)
    # Keep caller inputs visible if located beneath /tmp. TMPDIR is already private.
    hide_tmp = not any(p and Path('/tmp') in p.parents
                       for p in (root, LAB, sdk, external('LAB_PRIVATE_ASSETS_ROOT')))
    temp_mount = ['--bind', root / 'tmp', '/tmp'] if hide_tmp else []
    cmd = ['bwrap', '--die-with-parent', '--unshare-pid', '--unshare-net', '--ro-bind', '/', '/',
           '--proc', '/proc', '--dev', '/dev', '--ro-bind', '/dev/shm', '/dev/shm', '--bind', root, root, *temp_mount,
           '--chdir', root, sys.executable, '-B', Path(__file__).resolve(), '_compile', name,
           sdk, str(worker or '')]
    try:
        subprocess.run(cmd, env=env, check=True)
    finally:
        check(snapshot(sdk) == state, 'Original SDK status or .config changed')


def production_options(name, spec):
    """Translate only known legacy inputs. Never forward the caller's environment."""
    legacy = {
        'coin_push_rpg': ['CPR_BUILD', 'CPR_PROJ'],
        'neon_pinball_dungeon': ['NPD_BUILD'],
        'plant_life': ['GARDEN_BUILD', 'GARDEN_ACCEL_V0_BIN'],
        'mountain': ['MTN_BUILD'],
    }
    graphics = name in ('graphics_showcase', 'graphics_squad')
    unsupported = ['LAB_BUILD', 'LAB_V0_BIN'] if graphics else legacy.get(name, [])
    fixed = {}
    if name == 'plant_life':
        fixed['GARDEN_IMAGE_ACCEL'] = 'OFF'  # ON is an experimental diagnostic
    if graphics or name == 'plant_life':
        fixed['IMAGE_ACCEL_V0_SHARED_PSRAM'] = 'OFF'
    if name in ('graphics_squad', 'mountain'):
        fixed['SQUAD_CLOCK_PROFILE'] = '0'
    invalid = [k for k in unsupported if os.environ.get(k)]
    invalid += [k for k, v in fixed.items() if os.environ.get(k) and os.environ[k] != v]
    check(not invalid, 'Unsupported production override(s): ' + ', '.join(invalid)
          + '. Unset them. Use --out / LAB_OUT for output and IM_SDK_ROOT / IM_HUB_SDK_ROOT for SDKs.'
          + ' Workers, shared PSRAM, diagnostic acceleration and clock profiles are fixed.')
    options = dict(spec['options'])
    for key in fixed:
        if os.environ.get(key):
            options[key] = fixed[key]
    result = dict(spec, options=options)
    if graphics or name == 'plant_life':
        key = 'LAB_LCD_HZ' if graphics else 'GARDEN_LCD_HZ'
        hz = os.environ.get(key)
        if hz:
            valid = range(25, 51)
            check(hz in map(str, valid), f'{key} must be {valid[0]}..{valid[-1]} for {name}')
            result['hz'] = int(hz)
    return result


PROFILES = ('production', 'G32S107_FULL', 'NO_V0', 'NO_TNPU', 'V1_ONLY', 'SCALAR', 'PLANT_DIAG')


def device_profile(name, spec, profile):
    if profile == 'production':
        return spec
    if profile == 'PLANT_DIAG':
        check(name == 'plant_life', 'PLANT_DIAG requires Plant Life')
        return dict(spec, profile=profile, worker='image_accel_v0',
                    options=dict(spec['options'], GARDEN_IMAGE_ACCEL='ON',
                                 IMAGE_ACCEL_V0_SHARED_PSRAM='OFF'))
    check(name in ('mountain', 'graphics_showcase') or
          (name == 'graphics_squad' and profile == 'NO_V0'), 'Unsupported device profile')
    result = dict(spec, profile=profile, overlay=dict(spec.get('overlay', {})))
    if profile in ('NO_V0', 'V1_ONLY', 'SCALAR'):
        result.pop('worker', None)
        result['overlay'].update(G32S10_V1_BOOT_V0='n', G32S10_V0_IPC='n')
    if profile in ('NO_TNPU', 'V1_ONLY', 'SCALAR'):
        result['overlay'].update(MIDDLEWARE_TNPU='n', DRIVER_TNPU='n')
    if profile == 'SCALAR':
        result['overlay']['ENABLE_AIE'] = 'n'
    return result


# The image and particle protocols both use ABI 1. Check service and
# payload independently of the integer ABI before configuring the main core.
WORKERS = {
    'graphics_showcase': 'image_accel_v0',
    'graphics_squad': 'particles_v0', 'mountain': 'rays_v0',
    'plant_life': 'image_accel_v0',
}
WORKER_APPS = {'image_accel_v0': 'image_accel_v0',
               'particles_v0': 'graphics_squad/particles_v0', 'rays_v0': 'mountain/rays_v0'}


def verified_worker(name, spec, source, manifest):
    target = spec['worker']
    check(target == WORKERS.get(name) and spec['app'] == name and
          (name != 'plant_life' or spec.get('profile') == 'PLANT_DIAG'),
          'Unexpected worker service for ' + name)
    check(manifest.get('target') == target and manifest.get('core') == 'v0' and
          manifest.get('board') == 'g32s107_evb' and
          manifest.get('options', {}).get('app') == WORKER_APPS[target] and
          manifest.get('worker') is None, 'Wrong worker manifest')
    data = source.read_bytes()
    check(data and hashlib.sha256(data).hexdigest() == manifest.get('image') ==
          manifest.get('payload'), 'Worker payload changed')
    return data


def build(args, name):
    spec = TARGETS[name]
    root = args.out.resolve() / args.board / args.profile / name
    check(root == root.resolve(), 'Symlinked target directory')
    for src in [LAB] + [Path(os.environ[k]).resolve() for k in
                        ('IM_SDK_ROOT', 'IM_HUB_SDK_ROOT', 'LAB_PRIVATE_ASSETS_ROOT') if os.environ.get(k)]:
        check(not src or (root != src and src not in root.parents and root not in src.parents),
              'Keep build output separate from all sources')
    root.mkdir(parents=True, exist_ok=True)
    check(not (root / '.lock').is_symlink(), 'Unsafe lock path')
    with (root / '.lock').open('a') as fp:
        fcntl.flock(fp, fcntl.LOCK_EX)
        stamp = root / 'owner.json'
        if stamp.is_file() and not stamp.is_symlink():
            (root / 'manifest.json').unlink(missing_ok=True)
        check(1 <= args.jobs <= 64, 'Invalid job count')
        if name == args.target:
            spec = device_profile(name, production_options(name, spec), args.profile)
        sdk = external('IM_HUB_SDK_ROOT') if spec.get('sdk') == 'hub' else None
        sdk = sdk or external('IM_SDK_ROOT')
        check(sdk, 'Set IM_SDK_ROOT')
        pin = json.dumps([str(sdk), str(LAB), str(external('LAB_PRIVATE_ASSETS_ROOT')), spec])
        check(not stamp.is_symlink(), 'Unsafe owner stamp')
        if stamp.exists():
            check(stamp.read_text() == pin, 'Different inputs. Use a fresh --out directory.')
        else:
            check(set(root.iterdir()) == {root / '.lock'}, 'Foreign output directory')
            write_changed(stamp, pin.encode())
        inputs(LAB, sdk, external('LAB_PRIVATE_ASSETS_ROOT'), spec, args.sdk_lock)
        worker = None
        if spec.get('worker'):
            source = build(args, spec['worker'])
            worker = root / 'worker.bin'
            manifest = json.loads((source.parents[2] / 'manifest.json').read_bytes())
            write_changed(worker, verified_worker(name, spec, source, manifest))
        sandbox(root, name, sdk, worker, args.jobs, args.sdk_lock, spec)
        if worker:
            linked = json.loads((root / '.manifest.pending').read_bytes())
            check(linked['worker'] == manifest['image'] == sha(worker),
                  'Worker changed during parent build')
        # Publish success only after the sandbox and the SDK post-check both succeeded.
        (root / '.manifest.pending').replace(root / 'manifest.json')
        return root / 'build/artifacts' / ('g32s10_' + spec['core'] + '.bin')


def main():
    if sys.argv[1:2] == ['_compile'] and 'LAB_STATE' in os.environ:
        _, _, name, sdk, worker = sys.argv
        build_one(Path.cwd(), json.loads(os.environ['LAB_SPEC']), Path(sdk), Path(worker) if worker else None)
        return
    parser = argparse.ArgumentParser(description=__doc__)
    cmds = parser.add_subparsers(dest='command', required=True)
    cmds.add_parser('list')
    test = cmds.add_parser('test')
    test.add_argument('--host', action='store_true', required=True)
    make = cmds.add_parser('build')
    make.add_argument('target', choices=sorted(TARGETS))
    make.add_argument('--board', choices=['g32s107_evb'], default='g32s107_evb')
    make.add_argument('--profile', choices=PROFILES, default='production')
    make.add_argument('--sdk-lock', choices=SDK_LOCKS, default='patches')
    make.add_argument('--jobs', type=int, default=6)
    make.add_argument('--out', type=Path, default=os.environ.get('LAB_OUT', '/dev/shm/lab-' + str(os.getuid())))
    args = parser.parse_args()
    if args.command == 'list':
        for name, target in sorted(TARGETS.items()):
            print(name, target['core'], target['config'], target.get('worker', '-'))
    elif args.command == 'test':
        sdk = external('IM_SDK_ROOT')
        assets = external('LAB_PRIVATE_ASSETS_ROOT')
        check(sdk and assets, 'Host tests need IM_SDK_ROOT and LAB_PRIVATE_ASSETS_ROOT')
        for source in ('private', 'host'):
            for key, digest in json.loads((LAB / 'targets' / (source + '.json')).read_bytes()).items():
                if key.startswith(('llm_chat/', 'usb_display/')):
                    check((assets / key).is_file() and sha(assets / key) == digest,
                          f'Host asset missing or changed: {key}')
        state = snapshot(sdk)
        try:
            subprocess.run(['bash', LAB / 'tools/host.sh'], cwd=LAB, check=True,
                           env=dict(os.environ, IM_SDK_ROOT=str(sdk), LAB_PRIVATE_ASSETS_ROOT=str(assets)))
        finally:
            check(snapshot(sdk) == state, 'SDK changed during host tests')
    else:
        build(args, args.target)


if __name__ == '__main__':
    try:
        main()
    except (ValueError, OSError, subprocess.CalledProcessError) as exc:
        sys.exit(f'lab: {exc}')
