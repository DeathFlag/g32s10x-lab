# image_accel host tests

Host-only simulation tests for `libs/image_accel/image_accel.c` and
`image_accel_reference.c`. No device, SDK, serial port, Workbench, or network is
used. Backends V0/TNPU are mocked in `mock_backends.c` to exercise the queue,
ticket, pending/discard and unavailable-engine paths; the CPU reference and
actual `image_accel_submit`/`poll`/`discard` code run unmodified.

## Rerun (Windows PowerShell, from repository root)

```powershell
pwsh -NoProfile -File libs\image_accel\tests\host\run.ps1
```

`run.ps1` checks for `clang` (or `gcc`) before creating a uniquely named temp
directory under `libs/image_accel/tests/host/`. On exit it removes only the
exact `.exe`/`.o` paths created by that run, then removes the empty temp
directory without recursive or force deletion; cleanup failures are reported
and fail the run. It uses `-std=c11 -Wall -Wextra -Werror -pedantic`, compiles
`image_accel.c` standalone with V0/TNPU enabled and disabled combinations, and
runs:

- `test_image_accel.c` (with `IMAGE_ACCEL_ENABLE_V0=1` and
  `IMAGE_ACCEL_ENABLE_TNPU=1`): normal blend/filter/bank, max count, all alpha
  values, reference sweep, tail/alignment boundaries, in-place forms, queue
  full, ticket wrap, mock V0/TNPU pending and discard, mock failures leaving no
  slot/output writes, and overlap/alignment/wrap rejection cases preserving
  ticket and memory.
- `test_unavailable.c` (no backend defines): V0/TNPU return
  `IMAGE_ACCEL_UNAVAILABLE`, reject without output writes or slot use, and
  the same jobs succeed on CPU.
- `sim_aie.c` plus `sim_include/riscv_aie.h` (host-only 128-bit vector
  simulation): builds the real `image_accel.c` with `__riscv_xingenicaie` and
  `__RISCV_FEATURE_AIE_BITS=128` and a host vector typedef header that exists
  only under `tests/host/sim_include/` (never in production). A counted
  scalar wrapper verifies the TNPU-in-flight fallback branch: before any TNPU
  ticket, during a pending TNPU ticket (scalar fallback), after poll reaping
  and after discard (AIE resumes), and with an unrelated V0 ticket (AIE still
  used).

Both test C files include the real queue source with
`#include "../../image_accel.c"`.

The CPU `BLEND565` vector path is controlled by `IMAGE_ACCEL_AIE_BLEND`
(default `1`). It is compiled only when `__riscv_xingenicaie` is defined and
`__RISCV_FEATURE_AIE_BITS == 128`; otherwise the original
`image_accel_blend_cpu` path is used. Compiling with
`-DIMAGE_ACCEL_AIE_BLEND=0` restores the original call on AIE targets.
When TNPU support is enabled and any queue slot still holds a valid ticket
for an in-flight `IMAGE_ACCEL_TNPU` job, the CPU `BLEND565` path calls the
original scalar `image_accel_blend_cpu` instead of the 128-bit vector path.
This is a conservative fallback based on live tickets, not on historical
`tnpu_used` state; standalone CPU blend continues to use AIE. `run.ps1` builds
and runs both macro states; the reference implementation in
`image_accel_reference.c` is unchanged.

## Scope and limits

- This is host simulation only; TNPU/V0 kernels and hardware registers are not
  exercised. TNPU/V0 arithmetic and cache behavior remain verified on device by
  the existing application paths.
- The 128-bit vector path in production requires the real RISC-V AIE header and
  intrinsics. Host C tests verify the scalar fallback, bounds, alignment,
  TNPU-ticket branch and queue semantics; vector semantics, cross-compilation
  and board timing are verified separately by the integrator with
  `IMAGE_ACCEL_AIE_BLEND` enabled.
- Mapped-address probing is intentionally not performed; only pointer-span
  overflow and `uintptr_t` wrap are checked before reading `alpha`.
- Safe in-place blend (`out == base` or `out == tint`, including `base == tint`)
  and padded non-overlapping filter rows are preserved.
