"""Negative tests for V1 consumer, V0 service and stale bytes."""
from pathlib import Path
import hashlib
import sys
import tempfile

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / 'tools'))
from lab import TARGETS, WORKERS, WORKER_APPS, device_profile, verified_worker


def rejects(*args):
    try:
        verified_worker(*args)
    except ValueError:
        return
    raise AssertionError('accepted a mismatched worker')


with tempfile.TemporaryDirectory() as temp:
    image = Path(temp) / 'worker.bin'
    for name, expected in WORKERS.items():
        spec = TARGETS[name]
        if name == 'plant_life':
            assert 'worker' not in spec
            spec = device_profile(name, spec, 'PLANT_DIAG')
        assert spec['worker'] == expected
        for candidate, app in WORKER_APPS.items():
            data = candidate.encode()
            image.write_bytes(data)
            digest = hashlib.sha256(data).hexdigest()
            record = dict(core='v0', target=candidate, options=TARGETS[candidate],
                          board='g32s107_evb', worker=None, image=digest, payload=digest)
            assert record['options']['app'] == app
            if candidate != expected:
                rejects(name, spec, image, record)
                rejects(name, dict(spec, worker=candidate), image, record)
                rejects(name, spec, image, dict(record, target=expected))
                continue
            assert verified_worker(name, spec, image, record) == data
            for key, value in [('core','v1'), ('board','other'), ('worker',digest),
                               ('image','0'*64), ('payload','0'*64)]:
                rejects(name, spec, image, dict(record, **{key: value}))
            image.write_bytes(data + b'!')
            rejects(name, spec, image, record)
        print(name, expected, 'PASS')
    assert 'worker' not in device_profile('graphics_squad', TARGETS['graphics_squad'], 'NO_V0')
