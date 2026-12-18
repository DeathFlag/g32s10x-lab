# graphics3d host differential tests

Deterministic, host-only comparison of the public optimized raster paths
(`GRAPHICS3D_INCREMENTAL`, `GRAPHICS3D_INCREMENTAL_CUTOUT`) against the public
reference paths (`GRAPHICS3D_REFERENCE`, `GRAPHICS3D_REFERENCE_CUTOUT`).
No hardware, network, private SDK, or external project content is used.

## Run (from `libs/graphics3d`)

Strict build and run:

```sh
gcc -std=c11 -O2 -Wall -Wextra -Werror -Iinclude \
    tests/differential/differential.c graphics3d.c -lm -o /tmp/g3d_diff
/tmp/g3d_diff
```

Expected output:

```text
== graphics3d differential host test ==
checked=2284 cases=2227 triangles=2330 compared_pixels=6294549 failures=0
PASS differential
```

Sanitizer verification (clang):

```sh
clang -std=c11 -O1 -g -fsanitize=address,undefined -fno-omit-frame-pointer \
    -Iinclude tests/differential/differential.c graphics3d.c -lm -o /tmp/g3d_diff_san
/tmp/g3d_diff_san
```

Existing library host tests (also sanitizer-clean):

```sh
gcc -std=c11 -O2 -Wall -Wextra -Werror -Iinclude tests/host.c graphics3d.c -lm -o /tmp/g3d_host && /tmp/g3d_host
gcc -std=c11 -O2 -Wall -Wextra -Werror -Iinclude tests/indexed.c graphics3d.c -lm -o /tmp/g3d_indexed && /tmp/g3d_indexed
```

## Coverage

Fixed-seed boundary cases: golden top-left/depth/scissor/affine/perspective/
cutout checks; thin and long slivers on scanline boundaries; degenerate
(duplicate/collinear/zero-area/offscreen) triangles; full `+/-4096 px`
coordinate extrema; narrow/non-narrow and tall (`>192` rows) triangles;
non-tight target color/depth strides, plane offsets and guard elements; a
fixed matrix of 3 target stride/offset/prefill configurations
(far/random/sparse depth) crossed with 5 texture layouts (5x4 non-pow2
stride 7 offset 1, 8x8 pow2 stride, 1x32 stride 7 offset 1, 32x1 stride 40
offset 2, 16x16 keyed 0xf81f stride 17); small `<=8x8` affine/interior-UV
and small perspective fast-path cases; scissor clipping. Every case compares
full color/depth planes, stats and sentinel/guard cells, and verifies source
textures are unmodified. Allocation failure aborts with a non-zero exit.

## Limits

Host simulation only; no RISC-V/AIE intrinsic path, hardware, or performance
measurement is exercised. No library error was found, so `graphics3d.c` and its
public API are unchanged.
