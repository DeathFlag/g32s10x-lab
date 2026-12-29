"""Offline V1 package checks shared by Lab, Windows staging and both board tools."""
import hashlib
import json
import os
import re
from pathlib import Path
import sys

LAB = Path(__file__).resolve().parents[1]
GAMES = {'coin_push_rpg': 'CPR', 'neon_pinball_dungeon': 'NPD'}
PACKAGE = Path('build/artifacts/spl_with_zero.bin')
MAX_BYTES = 4 * 1024 * 1024


def digest(data):
    return hashlib.sha256(data).hexdigest()


def source_files(app):
    files = [p for folder in (app, app / 'src') for p in folder.glob('*.[ch]') if p.is_file()]
    files.extend([app / 'CMakeLists.txt', *app.glob('*defconfig')])
    return sorted(files, key=lambda p: p.relative_to(app).as_posix())


def canonical(value):
    return digest(json.dumps(value, sort_keys=True, separators=(',', ':')).encode())


def shared_inputs(lab):
    """Version the production libraries as a unit, including optional backends.

    Use relative paths, excluding test fixtures, build products and manifests.
    """
    result = {}
    for folder in ('libs/graphics', 'libs/graphics3d', 'libs/image_accel',
                   'libs/coproc', 'ports', 'cmake'):
        for p in (lab / folder).rglob('*'):
            rel = p.relative_to(lab)
            if {'tests', 'test', 'build', 'CMakeFiles'}.intersection(rel.parts[:-1]) or not p.is_file():
                continue
            if (p.suffix.lower() in ('.c', '.cc', '.cpp', '.cxx', '.h', '.hh', '.hpp', '.hxx',
                                     '.s', '.asm', '.inc', '.inl', '.cmake', '.in')
                    or p.name == 'CMakeLists.txt'):
                result[rel.as_posix()] = digest(p.read_bytes())
    return result


def build_metadata(lab, name, spec=None, worker=None, compiler=None):
    """Compute the stable input ID before CMake and again after linking."""
    board = json.loads((lab / 'targets/g32s107_evb.json').read_bytes())
    if spec is None:
        spec = board['production'][name]
    app = lab / 'apps' / spec['app']
    family = spec.get('sdk', 'inputs')
    lock = json.loads((lab / 'sdk' / (family + '.json')).read_bytes())
    if compiler is None:
        compiler, = [v for k, v in lock['sha256'].items() if k.endswith('/riscv32-unknown-elf-gcc')]
    deps = json.loads((lab / 'sdk' / ('deps-' + family + '.json')).read_bytes())
    groups = {k: v for k, v in deps.items() if app.name in k.split(',')}
    shared = shared_inputs(lab)
    if bool(spec.get('worker')) != bool(worker):
        raise ValueError('Missing or unexpected worker digest')
    if worker is not None and not re.fullmatch('[a-f0-9]{64}', worker):
        raise ValueError('Invalid worker digest')
    files = {p.relative_to(app).as_posix(): digest(p.read_bytes()) for p in source_files(app)}
    # The CMake entry point and its sibling sources must be production inputs.
    # Hash all ports so dependencies shared across board directories count too.
    port = board.get('display_port')
    if (not isinstance(port, str) or not re.fullmatch(r'[a-zA-Z0-9_-][a-zA-Z0-9_/-]*[.]cmake', port)
            or 'ports/' + port not in shared):
        raise ValueError('Invalid or missing production display port')
    material = dict(schema=3, display_port=port, name=name, target=spec, board='g32s107_evb', app=files,
                    defconfig=digest((lab / spec['config']).read_bytes()),
                    shared=canonical(shared), compiler=compiler, worker=worker,
                    sdk=canonical([lock, groups]), spl=spl_digest(lab) if spec['core'] == 'v1' else None)
    return dict(build_inputs=material, shared_inputs=shared, build_digest=canonical(material))


def source_identity(app):
    return build_metadata(app.parents[1], app.name)['build_digest'][:12]


def build_root(name):
    out = os.environ.get('LAB_OUT') or '/dev/shm/lab-' + str(os.getuid())
    return Path(out) / 'g32s107_evb' / 'production' / name


def windows_root(name):
    return LAB / 'artifacts' / 'windows' / name


def default_image(name):
    return (windows_root(name) if os.name == 'nt' else build_root(name)) / PACKAGE


def image_from_manifest(path):
    if path.name != 'manifest.json':
        raise ValueError('Expected the target manifest.json')
    return path.parent / PACKAGE


def spl_digest(lab=LAB):
    spl = 'board/' + Path(json.loads((lab / 'sdk/hub.json').read_bytes())['spl']).name
    return json.loads((lab / 'targets/private.json').read_bytes())[spl]


def verify(image, name, restore_sha256=None):
    """Return (boot ID, package SHA). No MCP, serial or process access."""
    image = Path(image)
    if image.parts[-3:] != PACKAGE.parts or image.is_symlink():
        raise ValueError('Use the Lab build/artifacts/spl_with_zero.bin and its manifest.json')
    if not 32768 < image.stat().st_size <= MAX_BYTES:
        raise ValueError('Package outside SPL / 4 MiB limit')
    path = image.parents[2] / 'manifest.json'
    if path.is_symlink():
        raise ValueError('Unexpected manifest link')
    m = json.loads(path.read_bytes())
    expected = dict(target=name, board='g32s107_evb', profile='production', core='v1',
                    package=PACKAGE.name, image_path=PACKAGE.as_posix())
    if not isinstance(m, dict) or any(m.get(k) != v for k, v in expected.items()):
        raise ValueError('Wrong target, board, profile or package')
    if not isinstance(m.get('identity'), str) or not re.fullmatch('[a-f0-9]{12}', m['identity']):
        raise ValueError('Invalid boot identity')
    raw = image.read_bytes()
    if restore_sha256 is not None:
        if not re.fullmatch('[a-fA-F0-9]{64}', restore_sha256) or digest(raw) != restore_sha256.lower():
            raise ValueError('Historical restore SHA-256 mismatch')
    else:
        now = build_metadata(LAB, name)
        if m.get('shared_inputs') != now['shared_inputs']:
            raise ValueError('Missing or stale shared library inputs. Rebuild with Lab.')
        inputs = now['build_inputs']
        expected = dict(now, identity=now['build_digest'][:12], options=inputs['target'],
                        compiler=inputs['compiler'], worker=inputs['worker'], defconfig=inputs['defconfig'])
        if any(k not in m or m[k] != v for k, v in expected.items()):
            raise ValueError('Stale build identity or target inputs. Rebuild with Lab.')
        sources = m.get('sources')
        if not isinstance(sources, dict) or not sources:
            raise ValueError('Missing source evidence')
        for key, value in sources.items():
            if not key.startswith('LAB/'):
                continue
            rel = key[4:]
            if rel.startswith(('libs/', 'ports/')) and now['shared_inputs'].get(rel) != value:
                raise ValueError('Stale compiled library source: ' + key)
            if rel.startswith('apps/' + name + '/') and inputs['app'].get(rel[len('apps/' + name + '/'):]) != value:
                raise ValueError('Stale application source: ' + key)
    locked = spl_digest()
    if (len(raw) != m.get('bytes') or digest(raw) != m.get('image')
            or digest(raw[:32768]) != locked or digest(raw[32768:]) != m.get('payload')
            or m['identity'].encode() + b'\0' not in raw[32768:]):
        raise ValueError('Stale manifest, SPL, image SHA-256 or payload identity mismatch')
    return m['identity'], m['image']


def run_cli(app, flash_image, reset_and_capture, check_boot):
    import argparse
    parser = argparse.ArgumentParser()
    paths = parser.add_mutually_exclusive_group()
    paths.add_argument('--image', type=Path)
    paths.add_argument('--manifest', type=Path)
    parser.add_argument('--port', choices=['COM18'], default='COM18')
    parser.add_argument('--restore-sha256', metavar='SHA256',
                        help='Explicitly pin a historical package instead of current build inputs')
    actions = parser.add_mutually_exclusive_group()
    actions.add_argument('--source-identity', action='store_true')
    actions.add_argument('--reset-only', action='store_true')
    actions.add_argument('--preflight', action='store_true', help='Offline package checks only')
    actions.add_argument('--boot-log', type=Path, help='Offline package and simulated boot checks')
    args = parser.parse_args()
    if args.restore_sha256 is not None and (args.source_identity or not (args.image or args.manifest)):
        parser.error('Historical restore requires an explicit package or manifest')
    if args.source_identity:
        print(source_identity(app))
        return
    image = (image_from_manifest(args.manifest) if args.manifest is not None else
             args.image or default_image(app.name))
    identity, sha = verify(image, app.name, args.restore_sha256)
    print(f'PRECHECK {app.name} {image} hash={identity} sha256={sha}')
    if args.boot_log is not None:
        check_boot(args.boot_log.read_text(encoding='utf-8', errors='replace').splitlines(), identity)
    elif args.reset_only:
        check_boot(reset_and_capture(args.port), identity)
    elif not args.preflight:
        return flash_image(image, args.port, restore_sha256=args.restore_sha256)


def stage(name):
    """WSL to Windows handoff. The manifest is the last file published."""
    import tempfile
    if name not in GAMES:
        raise ValueError('Unknown game')
    src, dst = build_root(name), windows_root(name)
    if dst.resolve() != dst:
        raise ValueError('Unexpected staging root')
    dst.mkdir(parents=True, exist_ok=True)
    (dst / 'manifest.json').unlink(missing_ok=True)
    verify(src / PACKAGE, name)
    with tempfile.TemporaryDirectory(dir=dst) as tmp:
        root = Path(tmp)
        (root / PACKAGE).parent.mkdir(parents=True)
        for rel in (PACKAGE, Path('manifest.json')):
            (root / rel).write_bytes((src / rel).read_bytes())
        verify(root / PACKAGE, name)
        parent = (dst / PACKAGE).parent
        if parent.resolve() != parent:
            raise ValueError('Unexpected staging path')
        parent.mkdir(parents=True, exist_ok=True)
        (root / PACKAGE).replace(dst / PACKAGE)
        (root / 'manifest.json').replace(dst / 'manifest.json')
    print('Published', dst / 'manifest.json')


if __name__ == '__main__':
    stage(sys.argv[1])
