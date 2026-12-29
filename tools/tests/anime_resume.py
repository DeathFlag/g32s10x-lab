"""Synthetic checkpoint ABI and rollback probe. No model files or devices needed."""
import argparse
import hashlib
from pathlib import Path
import re
import subprocess as sp
import tempfile

APP = Path(__file__).resolve().parents[2] / 'apps/anime_gen'
PROBE = r'''
#include "anime_checkpoint.h"
#include <stdio.h>
#include <string.h>
int main(int argc, char **argv) {
    AnimeOptions opt={.directory=".",.prompt="review",.resume=1,.seed=777,.size=256,.steps=8};
    AnimeCheckpoint ck;
    float data[]={1,2,3,4};
    uint32_t rng=0;
    anime_ck_init(&ck,&opt,ANIME_CK_ANIMA_PROGRESSIVE);
    if(argc==2 && !strcmp(argv[1],"save")) {
        anime_ck_save(&ck,2,data,4,122);
        anime_ck_save(&ck,3,data,4,123);
    } else if(argc==2 && !strcmp(argv[1],"finish")) {
        anime_ck_finish(&ck);
    } else if(argc==2 && !strcmp(argv[1],"refine")) {
        anime_ck_init(&ck,&opt,ANIME_CK_ANIMA_FAST_SIX);
        anime_refine_save(&ck,data,4,1,42);
        return 0;
    }
    memset(data,0,sizeof(data));
    unsigned step=anime_ck_load(&ck,data,4,&rng);
    printf("key=%u step=%u rng=%u last=%.0f\n",ck.encoding_bytes,step,rng,data[3]);
    return 0;
}
'''


def probe(root, old_source, old_id, new_id):
    def run(binary, op, expected):
        text = sp.check_output([root / binary, op], cwd=root, text=True)
        print(binary, op, text.strip().replace('\n', ' / '))
        if expected not in text:
            raise RuntimeError('Expected ' + expected)

    def frozen():
        return {f.name: hashlib.sha256(f.read_bytes()).hexdigest() for f in root.glob('*.BIN')}

    if old_id == new_id or not all(re.fullmatch('[0-9a-f]{64}', v) for v in (old_id, new_id)):
        raise ValueError('Use the two distinct ANIMA_PREFIX_BUILD_ID values from compile_commands')
    print('A', old_id, 'new', new_id)
    (root / 'probe.c').write_text(PROBE)
    for model in ('qwen', 'pre', 'dit0', 'dit1', 'dit2', 'dit3'):
        (root / (model + '.anq')).write_bytes(b'synthetic-test-only' * 10)
    for name, version, src in (('A', old_id, old_source), ('new', new_id, APP / 'anime_checkpoint.c')):
        sp.run(['cc', '-std=gnu11', '-O2', '-Wall', '-Wextra', '-Werror', '-I', APP,
                f'-DANIMA_PREFIX_BUILD_ID="{version}"', 'probe.c', src, '-o', name], cwd=root, check=True)
    resumed = 'step=3 rng=123 last=4'
    run('A', 'save', resumed)
    run('A', 'refine', 'refinement saved')
    before = frozen()
    assert set(before) == {'ACSPD0.BIN', 'ACSPD1.BIN', 'ACREFINE.BIN'}
    run('new', 'load', 'step=0 rng=0 last=0')
    for op in ('save', 'finish', 'refine'):
        run('new', op, 'preserved')
        assert frozen() == before
        run('A', 'load', resumed)
    print('rollback preserved', before)
    for f in root.glob('*.BIN'):
        f.unlink()
    run('new', 'save', resumed)
    run('new', 'load', resumed)
    run('new', 'save', resumed)
    run('new', 'finish', 'step=0 rng=0')
    assert not frozen()
    path = root / 'ACSPD1.BIN'
    path.write_bytes(b'truncated')
    run('new', 'save', 'preserved')
    run('new', 'finish', 'preserved')
    assert path.read_bytes() == b'truncated'


if __name__ == '__main__':
    parser = argparse.ArgumentParser()
    parser.add_argument('old_source', type=Path)
    parser.add_argument('old_id')
    parser.add_argument('new_id')
    args = parser.parse_args()
    with tempfile.TemporaryDirectory() as d:
        probe(Path(d), args.old_source.resolve(strict=True), args.old_id, args.new_id)
