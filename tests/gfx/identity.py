"""Check the preflight input identity on relocated input trees without connecting hardware."""
import json
import os
from pathlib import Path
from unittest.mock import patch
import shutil
import sys
import tempfile

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / 'tools'))
import lab_package as pkg


def check_simulated_port(repo, app):
    """Check the real preflight against an offline package fixture."""
    name = app.name
    port = repo / 'ports/sim'
    port.mkdir()
    for filename in ('sim.c', 'sim.cmake'):
        shutil.copyfile(Path(__file__).with_name(filename), port / filename)
    shutil.copyfile(repo / 'ports/soc/g32s10/evb/evb_display.h', port / 'evb_display.h')
    board = repo / 'targets/g32s107_evb.json'
    original = board.read_bytes()
    evb = pkg.source_identity(app)
    board.write_text(json.dumps(dict(json.loads(original), display_port='sim/sim.cmake')))
    meta = pkg.build_metadata(repo, name)
    inputs = meta['build_inputs']
    identity = meta['build_digest'][:12]
    assert identity != evb and inputs['display_port'] == 'sim/sim.cmake'
    spl_name = Path(json.loads((repo / 'sdk/hub.json').read_bytes())['spl']).name
    spl = (Path(os.environ['LAB_PRIVATE_ASSETS_ROOT']) / 'board' / spl_name).read_bytes()
    payload = identity.encode() + b'\0'
    package = repo / 'fixture' / name
    image = package / pkg.PACKAGE
    image.parent.mkdir(parents=True)
    image.write_bytes(spl + payload)
    manifest = dict(meta, target=name, board=inputs['board'], core='v1', profile='production',
                    package=image.name, image_path=pkg.PACKAGE.as_posix(), identity=identity,
                    options=inputs['target'], compiler=inputs['compiler'], worker=inputs['worker'],
                    defconfig=inputs['defconfig'], image=pkg.digest(spl + payload),
                    payload=pkg.digest(payload), bytes=len(spl + payload),
                    sources={'LAB/ports/sim/sim.c': pkg.digest((port / 'sim.c').read_bytes())})
    (package / 'manifest.json').write_text(json.dumps(manifest))
    with patch.object(pkg, 'LAB', repo):
        assert pkg.verify(image, name) == (identity, manifest['image'])
        for filename in ('sim.c', 'evb_display.h', 'sim.cmake'):
            path = port / filename
            content = path.read_bytes()
            path.write_bytes(content + b'\n')
            changed = pkg.build_metadata(repo, name)
            key = 'ports/sim/' + filename
            assert changed['shared_inputs'][key] != meta['shared_inputs'][key]
            assert changed['build_digest'][:12] != identity
            try:
                pkg.verify(image, name)
            except ValueError as exc:
                assert 'stale shared' in str(exc)
            else:
                raise AssertionError('preflight accepted stale ' + key)
            path.write_bytes(content)
            assert pkg.verify(image, name)[0] == identity
            print('PASS', name, key, identity, '->', changed['build_digest'][:12], 'stale rejected')
    board.write_bytes(original)
    shutil.rmtree(port)


with tempfile.TemporaryDirectory() as directory:
    repo = Path(directory)
    for part in ('sdk', 'cmake', 'targets', 'libs', 'ports'):
        shutil.copytree(pkg.LAB / part, repo / part)
    for name in pkg.GAMES:
        app = repo / 'apps' / name
        shutil.copytree(pkg.LAB / 'apps' / name, app)
        data = pkg.build_metadata(repo, name)
        assert pkg.build_metadata(pkg.LAB, name) == data
        baseline = data['build_digest'][:12]
        assert pkg.source_identity(app) == baseline
        for target in ('libs/graphics/graphics565.c', 'libs/graphics/include/gfx.h',
                       'libs/graphics3d/graphics3d.c', 'libs/image_accel/image_accel.c',
                       'libs/coproc/coproc.h', 'ports/soc/g32s10/display.c',
                       'ports/soc/g32s10/evb/evb_display.c', 'ports/soc/g32s10/evb/evb.cmake'):
            p = repo / target
            original = p.read_bytes()
            p.write_bytes(original + b'\n/* isolated dependency change */\n')
            changed = pkg.build_metadata(repo, name)
            assert data['build_inputs']['app'] == changed['build_inputs']['app']
            assert changed['shared_inputs'][target] != data['shared_inputs'][target]
            assert changed['build_digest'][:12] != baseline
            print(name, target, baseline, '->', changed['build_digest'][:12])
            p.write_bytes(original)
        check_simulated_port(repo, app)
        config = dict(data['build_inputs']['target'], hz=48)
        assert pkg.build_metadata(repo, name, config)['build_digest'] != data['build_digest']
        assert pkg.build_metadata(repo, name, compiler='0' * 64)['build_digest'] != data['build_digest']
        assert pkg.source_identity(app) == baseline
    name = 'graphics_showcase'
    shutil.copytree(pkg.LAB / 'apps' / name, repo / 'apps' / name)
    assert pkg.build_metadata(repo, name, worker='1' * 64)['build_digest'] != \
        pkg.build_metadata(repo, name, worker='2' * 64)['build_digest']
    print('PASS application unchanged, library, port, compiler, settings, worker, relocation')
