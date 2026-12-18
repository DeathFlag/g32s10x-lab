"""Synthetic trace generator used ONLY by self-tests (temp files cleaned up).

Every generated file is marked source=synthetic. Nothing here is board data.
"""
import hashlib
import os
import shutil
import sys
import uuid

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
if ROOT not in sys.path:
    sys.path.insert(0, ROOT)
sys.dont_write_bytecode = True

from graphics_trace import COLUMNS, FORMAT_V1  # noqa: E402

COL = {name: i for i, name in enumerate(COLUMNS)}
SEGS = ["draw_us", "transfer_us", "cache_us", "queue_us", "wait_us", "retire_us"]
DEFAULT_SEGS_2 = [
    {"draw_us": 1000, "transfer_us": 500, "cache_us": 400,
     "queue_us": 500, "wait_us": 1000, "retire_us": 400},
    {"draw_us": 2000, "transfer_us": 1000, "cache_us": 600,
     "queue_us": 500, "wait_us": 1000, "retire_us": 600},
]


def h64(label):
    return hashlib.sha256(label.encode("utf-8")).hexdigest()


def fmt_ms(us):
    if us % 1000 == 0:
        return str(us // 1000)
    return "%d.%03d" % (us // 1000, us % 1000)


def base_meta():
    return {
        "format": FORMAT_V1, "run_id": "run-x", "side": "A", "seq": "1",
        "source": "synthetic", "config_id": "cfg-1", "quality_id": "q-1",
        "log_config_id": "logcfg-1",
        "content_sha256": h64("content"), "input_sha256": h64("input"),
        "compile_sha256": h64("compile"), "build_sha256": h64("build"),
        "log_sha256": h64("log"), "warmup_ms": "1000", "time_unit": "ms",
        "counter_bits": "32", "cpu_hz": "1000000",
    }


def make_tempdir(testcase):
    # Deliberately os.makedirs (default inherited ACL), not tempfile.mkdtemp:
    # mkdtemp's 0700 ACL became undeletable under the low-integrity sandbox token.
    d = os.path.join(HERE, "gt_selftest_" + uuid.uuid4().hex[:12])
    os.makedirs(d)
    testcase.addCleanup(shutil.rmtree, d, True)
    return d


def write_trace(path, rows, extra_meta=None, drop_meta=(), sha_override=None,
                raw_lines=None, **updates):
    meta = base_meta()
    meta.update({k: str(v) for k, v in updates.items()})
    if extra_meta:
        meta.update(extra_meta)
    csv_lines = [",".join(COLUMNS)] + [",".join(r) for r in rows]
    sha = hashlib.sha256(("\n".join(csv_lines) + "\n").encode("utf-8")).hexdigest()
    meta["data_sha256"] = sha
    for k in drop_meta:
        meta.pop(k, None)
    if sha_override is not None:
        meta["data_sha256"] = sha_override
    text = "".join("#meta %s=%s\n" % (k, v) for k, v in meta.items())
    if raw_lines is not None:
        text += raw_lines
    else:
        text += "\n".join(csv_lines) + "\n"
    with open(path, "w", encoding="utf-8", newline="") as fh:
        fh.write(text)
    return path


def row(epoch, frame_id, scan_index, done_us, submit_us, render_us,
        first_us, segs, cpu, bytes_, err, fb, under):
    vals = [str(epoch), str(frame_id), str(scan_index), fmt_ms(done_us),
            "?" if submit_us is None else fmt_ms(submit_us),
            "?" if render_us is None else fmt_ms(render_us),
            "?" if first_us is None else fmt_ms(first_us)]
    vals += [str(segs[k]) for k in SEGS]
    vals += ["?" if v is None else str(v) for v in (cpu, bytes_, err, fb, under)]
    return vals


def frame_rows(epoch, frame_id, start_us, interval_us, n_scans,
               submit_off_us, render_off_us, first_off_us, segs,
               cpu_base, bytes_base, err_base, fb_base, under_base,
               cpu_step, bytes_step, counters=True, bits=32):
    """Build rows for one frame. Offsets are relative to frame start time."""
    rows = []
    for si in range(n_scans):
        done = start_us + (si + 1) * interval_us // n_scans + 0
        first = start_us + first_off_us if si == 0 else None
        submit = start_us + submit_off_us if si == 0 else None
        render = start_us + render_off_us if si == 0 else None
        seg = segs[si % len(segs)]
        mask = (1 << bits) - 1
        cpu = (cpu_base + cpu_step) & mask if si == n_scans - 1 else None
        byt = (bytes_base + bytes_step) & mask if si == n_scans - 1 else None
        err = (err_base + 0) if si == n_scans - 1 else None
        fb = (fb_base + 0) if si == n_scans - 1 else None
        und = (under_base + 0) if si == n_scans - 1 else None
        if not counters:
            cpu = byt = err = fb = und = None
        rows.append(row(epoch, frame_id, si + 1, done, submit, render, first, seg,
                        cpu, byt, err, fb, und))
    return rows


def timing_rows(n_frames, interval_us=20000, warmup_frames=2, n_scans=2,
                render_off_us=None, first_off_us=None, submit_off_us=None,
                cpu_step=None, bytes_step=1000, start_us=1000000,
                segs=None, counters=True, frame0_id=1, epoch=0,
                cpu_hz=1000000, src="synthetic", side="A", seq=1,
                run_id=None, start_cpu=100000, start_bytes=500000,
                time_semantics="dispatch_then_render", **meta_updates):
    """Fully valid default trace: 2 scans/frame.

    dispatch_then_render: submit_done (work dispatch) < render_done < first scan.
    render_then_submit:   render_done (CPU draw) < submit_done (display submit) < first scan.
    first_scan_done_t_ms is ALWAYS the first scan's actual scan_done_t_ms.
    """
    segs = segs or DEFAULT_SEGS_2
    if time_semantics == "dispatch_then_render":
        if submit_off_us is None:
            submit_off_us = 2000
        if render_off_us is None:
            render_off_us = 4000
    elif time_semantics == "render_then_submit":
        if render_off_us is None:
            render_off_us = 2000
        if submit_off_us is None:
            submit_off_us = 4000
    else:
        raise ValueError("unknown time_semantics %r" % time_semantics)
    if first_off_us is None:
        # must be the frame's first actual scan completion: (start + 1*interval//n_scans)
        first_off_us = interval_us // n_scans
    first_scan_actual = interval_us // n_scans
    if first_off_us != first_scan_actual:
        raise ValueError("first_off_us must equal first actual scan_done offset %d" % first_scan_actual)
    if cpu_step is None:
        # default busy >= segment sum to avoid advisory warnings in generic cases
        cpu_step = max(sum(s.values()) for s in segs) * n_scans
    rows = []
    cpu = start_cpu
    byt = start_bytes
    for i in range(n_frames):
        fid = frame0_id + i
        start = start_us + i * interval_us
        bits = int(meta_updates.get("counter_bits", 32))
        rows += frame_rows(epoch, fid, start, interval_us, n_scans,
                           submit_off_us, render_off_us, first_off_us, segs,
                           cpu, byt, 0, 0, 0, cpu_step, bytes_step,
                           counters=counters, bits=bits)
        mask = (1 << bits) - 1
        cpu = (cpu + cpu_step) & mask
        byt = (byt + bytes_step) & mask
    updates = dict(warmup_ms=warmup_frames * interval_us // 1000,
                   cpu_hz=cpu_hz, seq=seq, side=side,
                   time_semantics=time_semantics)
    if run_id is not None:
        updates["run_id"] = run_id
    updates.update(meta_updates)
    return rows, updates


# @@SYNTH@@
