#!/usr/bin/env python3
"""Offline analyzer and strict A/B gate for graphics frame/scan trace CSVs.

Standard library only. Format: graphics_trace_v1 (see README.md).
Host-side offline analysis of measurer-supplied data; no hardware access.
"""
import hashlib
import json
import math
import re
import sys

FORMAT_V1 = "graphics_trace_v1"
ANALYSIS_VERSION = "graphics_trace_analysis_v1"
GATE_VERSION = "graphics_trace_gate_v1"

COLUMNS = [
    "epoch", "frame_id", "scan_index", "scan_done_t_ms",
    "submit_done_t_ms", "render_done_t_ms", "first_scan_done_t_ms",
    "draw_us", "transfer_us", "cache_us", "queue_us", "wait_us", "retire_us",
    "cpu_busy_cycles", "valid_bytes_total",
    "error_count", "fallback_count", "underrun_count",
]
REQUIRED_META = [
    "format", "run_id", "side", "seq", "source",
    "config_id", "quality_id", "log_config_id",
    "content_sha256", "input_sha256", "compile_sha256",
    "build_sha256", "log_sha256",
    "warmup_ms", "time_unit", "counter_bits", "cpu_hz", "data_sha256",
]
OPTIONAL_META = ["time_semantics"]
TIME_SEMANTICS = ("dispatch_then_render", "render_then_submit")
DEFAULT_TIME_SEMANTICS = "dispatch_then_render"
SOURCES = ("board", "host_sim", "synthetic")
SEGMENTS = ["draw", "transfer", "cache", "queue", "wait", "retire"]
SEG_FIELDS = [name + "_us" for name in SEGMENTS]
COUNTER_FIELDS = ["cpu_busy_cycles", "valid_bytes_total",
                  "error_count", "fallback_count", "underrun_count"]
HASH_KEYS = ["content_sha256", "input_sha256", "compile_sha256", "build_sha256", "log_sha256"]
HEX64 = re.compile(r"^[0-9a-f]{64}$")
TOKEN = re.compile(r"^[A-Za-z0-9_.:-]+$")
UINT = re.compile(r"^(0|[1-9][0-9]*)$")
TS_RE = re.compile(r"^(0|[1-9][0-9]*)(\.[0-9]{1,3})?$")
UNKNOWN = "?"

# Strict A/B gate thresholds (documented in README).
MIN_PAIRS = 3
MIN_ROUND_MS = 30000
MIN_WARMUP_MS = 1000
PRIMARY_MIN_IMPROVEMENT_PCT = 10.0
REGRESSION_MAX_PCT = 3.0
FLUCTUATION_PCT = 3.0
KEY_REPEAT_PAIRS = 2


class TraceError(Exception):
    """Malformed input or failed evidence check."""


def parse_uint(text, where):
    if not isinstance(text, str) or not UINT.match(text):
        raise TraceError("%s: expected non-negative decimal integer, got %r" % (where, text))
    return int(text)


def parse_ts_us(text, where):
    """Parse a millisecond timestamp with <=3 decimals into exact integer microseconds."""
    if text == UNKNOWN:
        return None
    if not isinstance(text, str) or not TS_RE.match(text):
        raise TraceError("%s: bad timestamp %r" % (where, text))
    whole, _, frac = text.partition(".")
    return int(whole) * 1000 + int((frac + "000")[:3])


def us_to_ms(value):
    return None if value is None else value / 1000.0


def parse_opt_uint(text, where, limit=None):
    if text == UNKNOWN:
        return None
    v = parse_uint(text, where)
    if limit is not None and v >= limit:
        raise TraceError("%s: %d does not fit in declared counter_bits range" % (where, v))
    return v


def wrap_delta(cur, prev, bits):
    """Cumulative-counter delta across a single modulo wrap; > half-range is ambiguous."""
    mod = 1 << bits
    delta = cur - prev if cur >= prev else (mod - prev) + cur
    if delta >= mod // 2:
        raise TraceError("ambiguous counter wrap/restart (delta %d >= half range of %d-bit)" % (delta, bits))
    return delta


def read_trace(path):
    """Read one trace CSV; returns (meta, data_lines, data_sha256, first_data_line)."""
    with open(path, "r", encoding="utf-8", newline="") as fh:
        raw = fh.read()
    if not raw:
        raise TraceError("empty file")
    if "\r" in raw:
        raise TraceError("CR characters not allowed; use LF line endings")
    if not raw.endswith("\n"):
        raise TraceError("file must end with a single LF after the last CSV row")
    lines = raw.split("\n")
    if lines and lines[-1] == "":
        lines = lines[:-1]
    meta = {}
    i = 0
    while i < len(lines) and lines[i].startswith("#meta "):
        body = lines[i][len("#meta "):]
        if "=" not in body:
            raise TraceError("line %d: malformed #meta" % (i + 1))
        k, v = body.split("=", 1)
        if not k or any(c.isspace() for c in k):
            raise TraceError("line %d: bad metadata key" % (i + 1))
        if k in meta:
            raise TraceError("line %d: duplicate metadata key %s" % (i + 1, k))
        meta[k] = v
        i += 1
    if i >= len(lines) or lines[i] != ",".join(COLUMNS):
        raise TraceError("missing or wrong CSV header")
    csv_lines = lines[i:]
    for n, line in enumerate(csv_lines, start=i + 1):
        if line == "" or line != line.strip():
            raise TraceError("line %d: blank or padded line" % n)
        if line.startswith("#"):
            raise TraceError("line %d: unexpected directive after header" % n)
    if len(csv_lines) < 2:
        raise TraceError("need header plus at least one data row")
    data_sha = hashlib.sha256(("\n".join(csv_lines) + "\n").encode("utf-8")).hexdigest()
    return meta, csv_lines[1:], data_sha, i + 2


def effective_time_semantics(meta):
    """Optional meta time_semantics; absent = legacy dispatch_then_render."""
    value = meta.get("time_semantics", DEFAULT_TIME_SEMANTICS)
    if value not in TIME_SEMANTICS:
        raise TraceError("time_semantics must be one of %s" % ", ".join(TIME_SEMANTICS))
    return value


def validate_meta(meta, data_sha):
    """Validate mandatory metadata; see README for units and evidence rules."""
    missing = [k for k in REQUIRED_META if k not in meta]
    if missing:
        raise TraceError("missing metadata: " + ", ".join(missing))
    unknown = sorted(set(meta) - set(REQUIRED_META) - set(OPTIONAL_META))
    if unknown:
        raise TraceError("unknown metadata: " + ", ".join(unknown))
    if meta["format"] != FORMAT_V1:
        raise TraceError("unsupported format %r" % meta["format"])
    if meta["time_unit"] != "ms":
        raise TraceError("time_unit must be ms")
    if meta["source"] not in SOURCES:
        raise TraceError("source must be one of board, host_sim, synthetic")
    if meta["side"] not in ("A", "B"):
        raise TraceError("side must be A or B")
    effective_time_semantics(meta)
    for k in HASH_KEYS:
        if not HEX64.match(meta[k]):
            raise TraceError("%s must be 64 lowercase hex chars" % k)
    if meta["data_sha256"] != data_sha:
        raise TraceError("data_sha256 mismatch: file content was modified")
    for k in ("seq", "warmup_ms", "counter_bits", "cpu_hz"):
        parse_uint(meta[k], "meta " + k)
    if int(meta["counter_bits"]) not in (16, 32, 64):
        raise TraceError("counter_bits must be 16, 32 or 64")
    if int(meta["cpu_hz"]) <= 0:
        raise TraceError("cpu_hz must be > 0")
    if int(meta["warmup_ms"]) < 1:
        raise TraceError("warmup_ms must be >= 1 (gate additionally requires >= %d)" % MIN_WARMUP_MS)
    if int(meta["seq"]) < 1:
        raise TraceError("seq must be >= 1")
    for k in ("run_id", "config_id", "quality_id", "log_config_id"):
        if not TOKEN.match(meta[k]):
            raise TraceError("%s must match [A-Za-z0-9_.:-]+" % k)


def parse_row(line, lineno, bits):
    parts = line.split(",")
    where = "line %d" % lineno
    if len(parts) != len(COLUMNS):
        raise TraceError("%s: expected %d columns, got %d" % (where, len(COLUMNS), len(parts)))
    limit = 1 << bits
    r = {"line": lineno,
         "epoch": parse_uint(parts[0], where + " epoch"),
         "frame_id": parse_uint(parts[1], where + " frame_id"),
         "scan_index": parse_uint(parts[2], where + " scan_index")}
    for idx, name in enumerate(("scan_done_t_ms", "submit_done_t_ms",
                                "render_done_t_ms", "first_scan_done_t_ms"), start=3):
        r[name] = parse_ts_us(parts[idx], where + " " + name)
    for idx, name in enumerate(SEG_FIELDS, start=7):
        r[name] = parse_opt_uint(parts[idx], where + " " + name)
    for idx, name in enumerate(COUNTER_FIELDS, start=13):
        r[name] = parse_opt_uint(parts[idx], where + " " + name, limit)
    if r["scan_done_t_ms"] is None:
        raise TraceError("%s: scan_done_t_ms is mandatory" % where)
    return r


def build_frames(recs):
    """Order-check, drop exact duplicate scans, group unique scans per frame."""
    frames = []
    duplicates = 0
    prev_epoch = None
    prev_frame = None
    for r in recs:
        if prev_epoch is not None and r["epoch"] < prev_epoch:
            raise TraceError("line %d: epoch went backwards" % r["line"])
        if r["epoch"] != prev_epoch:
            prev_frame = None
        same_frame = bool(frames) and frames[-1]["epoch"] == r["epoch"] and frames[-1]["frame_id"] == r["frame_id"]
        if prev_frame is not None and r["frame_id"] != prev_frame:
            if r["frame_id"] < prev_frame:
                raise TraceError("line %d: frame_id went backwards inside epoch" % r["line"])
            if not same_frame and r["frame_id"] != prev_frame + 1:
                raise TraceError("line %d: frame_id gap inside epoch (%d -> %d); start a new epoch on restart/drop" % (
                    r["line"], prev_frame, r["frame_id"]))
        key = (r["epoch"], r["frame_id"])
        if not same_frame:
            frames.append({"key": key, "epoch": r["epoch"], "frame_id": r["frame_id"],
                           "scans": [], "scan_map": {}})
        fr = frames[-1]
        last_idx = fr["scans"][-1]["scan_index"] if fr["scans"] else None
        if r["scan_index"] in fr["scan_map"]:
            if last_idx is not None and r["scan_index"] != last_idx:
                raise TraceError("line %d: out-of-order scan_index" % r["line"])
            old = {k: v for k, v in fr["scan_map"][r["scan_index"]].items() if k != "line"}
            new = {k: v for k, v in r.items() if k != "line"}
            if old != new:
                raise TraceError("line %d: duplicate scan_index with conflicting data" % r["line"])
            duplicates += 1
            continue
        expected_scan = 1 if last_idx is None else last_idx + 1
        if r["scan_index"] != expected_scan:
            raise TraceError("line %d: scan_index %d breaks contiguous 1-based series (expected %d)" % (
                r["line"], r["scan_index"], expected_scan))
        fr["scans"].append(r)
        fr["scan_map"][r["scan_index"]] = r
        prev_epoch = r["epoch"]
        prev_frame = r["frame_id"]
    return frames, duplicates


def pick_frame_ts(frame, field):
    val = None
    for s in frame["scans"]:
        cur = s[field]
        if cur is None:
            continue
        if val is not None and cur != val:
            raise TraceError("line %d: conflicting %s within frame" % (s["line"], field))
        val = cur
    return val


def frame_metrics(frame, prev_frame, semantics):
    """Validate one frame and compute raw per-frame metrics (None = unknown).

    semantics: dispatch_then_render => submit_done is work dispatch completion
    and submit_done < render_done < first_scan_done.
    render_then_submit => CPU draws first, then display submit:
    render_done < submit_done < first_scan_done.
    """
    scans = frame["scans"]
    fid = frame["frame_id"]
    for s in scans[:-1]:
        for name in COUNTER_FIELDS:
            if s[name] is not None:
                raise TraceError("line %d: cumulative counters may only be recorded on the last scan row of a frame" % s["line"])
    last_ts = None
    for s in scans:
        done = s["scan_done_t_ms"]
        if last_ts is not None and done <= last_ts:
            raise TraceError("line %d: scan_done_t_ms not strictly increasing" % s["line"])
        last_ts = done
    last_done = last_ts
    first_scan_done_actual = scans[0]["scan_done_t_ms"]
    submit = pick_frame_ts(frame, "submit_done_t_ms")
    render = pick_frame_ts(frame, "render_done_t_ms")
    first_scan = pick_frame_ts(frame, "first_scan_done_t_ms")
    if first_scan is not None and first_scan != first_scan_done_actual:
        raise TraceError(
            "frame %d: first_scan_done_t_ms (%s ms) must equal the frame's first scan scan_done_t_ms (%s ms); "
            "invented first-scan events are rejected" % (
                fid, us_to_ms(first_scan), us_to_ms(first_scan_done_actual)))
    if semantics == "dispatch_then_render":
        # submit_done = work dispatch completion (NOT display submit)
        if submit is not None and render is not None and render <= submit:
            raise TraceError("frame %d: render_done must be strictly after work-dispatch submit_done" % fid)
        if render is not None and render >= first_scan_done_actual:
            raise TraceError("frame %d: render_done must be before the first scan_done" % fid)
    else:
        # render_then_submit: render_done < submit_done < first_scan_done
        if submit is not None and render is not None and submit <= render:
            raise TraceError("frame %d: display-submit submit_done must be strictly after render_done" % fid)
        if submit is not None and submit >= first_scan_done_actual:
            raise TraceError("frame %d: display-submit submit_done must be before the first scan_done" % fid)
        if render is not None and render >= first_scan_done_actual:
            raise TraceError("frame %d: render_done must be before the first scan_done" % fid)
    if render is not None and render > last_done:
        raise TraceError("frame %d: render_done after last scan_done" % fid)
    if submit is not None and submit > last_done:
        raise TraceError("frame %d: submit_done after last scan_done" % fid)
    interval_us = None
    if prev_frame is not None:
        if last_done <= prev_frame["last_done_us"]:
            raise TraceError("frame %d: scan_done_t_ms did not advance" % fid)
        if first_scan_done_actual <= prev_frame["last_done_us"]:
            raise TraceError("frame %d: first scan_done_t_ms did not advance past previous frame" % fid)
        interval_us = last_done - prev_frame["last_done_us"]
    interval = us_to_ms(interval_us)
    seg = {}
    for name in SEG_FIELDS:
        vals = [s[name] for s in scans]
        seg[name] = None if any(v is None for v in vals) else sum(vals)
    seg_total = None if any(v is None for v in seg.values()) else sum(seg.values())
    if semantics == "dispatch_then_render":
        submit_to_render = None if submit is None or render is None else us_to_ms(render - submit)
        render_to_submit = None
    else:
        submit_to_render = None
        render_to_submit = None if submit is None or render is None else us_to_ms(submit - render)
    submit_to_first_scan = None if submit is None or first_scan is None else us_to_ms(first_scan - submit)
    m = {
        "epoch": frame["epoch"], "frame_id": fid, "last_done_us": last_done,
        "scan_count": len(scans),
        "frame_interval_ms": interval,
        "frame_interval_us": interval_us,
        "submit_render_ms": submit_to_render,
        "render_submit_ms": render_to_submit,
        "submit_first_scan_ms": submit_to_first_scan,
        "first_scan_latency_ms": None if render is None or first_scan is None else us_to_ms(first_scan - render),
        "scan_residual_ms": None if first_scan is None else us_to_ms(last_done - first_scan),
        "scan_intervals_ms": [],
        "seg": seg, "seg_total_us": seg_total,
        "cpu_busy_ms": None, "bytes": None,
        "errors": None, "fallbacks": None, "underruns": None,
    }
    prev_done = None
    for s in scans:
        if prev_done is not None:
            m["scan_intervals_ms"].append(us_to_ms(s["scan_done_t_ms"] - prev_done))
        prev_done = s["scan_done_t_ms"]
    return m


def apply_counters(frame_m, frame, prev_counter_frame, bits, cpu_hz):
    """Compute per-frame deltas against previous frame's last-row counters."""
    def lastvals(fr):
        s = fr["scans"][-1]
        return {k: s[k] for k in COUNTER_FIELDS}

    cur = lastvals(frame)
    if prev_counter_frame is None:
        return
    prev = lastvals(prev_counter_frame)
    if cur["cpu_busy_cycles"] is not None and prev["cpu_busy_cycles"] is not None:
        cyc = wrap_delta(cur["cpu_busy_cycles"], prev["cpu_busy_cycles"], bits)
        frame_m["cpu_busy_ms"] = cyc / float(cpu_hz) * 1000.0
    if cur["valid_bytes_total"] is not None and prev["valid_bytes_total"] is not None:
        frame_m["bytes"] = wrap_delta(cur["valid_bytes_total"], prev["valid_bytes_total"], bits)
    for src, dst in (("error_count", "errors"), ("fallback_count", "fallbacks"),
                     ("underrun_count", "underruns")):
        if cur[src] is not None and prev[src] is not None:
            frame_m[dst] = wrap_delta(cur[src], prev[src], bits)


def quantile_nearest_rank(sorted_vals, pct):
    if not sorted_vals:
        raise TraceError("quantile of empty sample")
    rank = int(math.ceil(pct / 100.0 * len(sorted_vals)))
    idx = min(max(rank - 1, 0), len(sorted_vals) - 1)
    return sorted_vals[idx]


def dist_stats(values):
    """Nearest-rank P50/P95/P99 over known values; unknowns counted separately."""
    known = sorted(v for v in values if v is not None)
    out = {"count": len(values), "known": len(known), "unknown": len(values) - len(known)}
    if known:
        out.update({
            "min": known[0], "max": known[-1],
            "mean": sum(known) / float(len(known)),
            "p50": quantile_nearest_rank(known, 50),
            "p95": quantile_nearest_rank(known, 95),
            "p99": quantile_nearest_rank(known, 99),
        })
    else:
        out.update({"min": None, "max": None, "mean": None, "p50": None, "p95": None, "p99": None})
    return out


def sequence_digest(frames):
    """Ordered unique (epoch, frame_id) digest over the FULL raw trace incl. warmup."""
    text = "".join("%d:%d\n" % (f["epoch"], f["frame_id"]) for f in frames)
    return hashlib.sha256(text.encode("utf-8")).hexdigest()


def analyze_trace(path):
    """Full offline analysis of one trace. Unknown values stay None."""
    meta, data_lines, data_sha, first_data_line = read_trace(path)
    validate_meta(meta, data_sha)
    semantics = effective_time_semantics(meta)
    bits = int(meta["counter_bits"])
    cpu_hz = int(meta["cpu_hz"])
    warmup_us = int(meta["warmup_ms"]) * 1000
    recs = [parse_row(line, first_data_line + i, bits) for i, line in enumerate(data_lines)]
    if not recs:
        raise TraceError("trace has no data rows")
    frames, duplicates = build_frames(recs)
    all_rows = sum(len(f["scans"]) for f in frames) + duplicates
    seq_digest = sequence_digest(frames)
    out_frames = []
    excluded_warmup = 0
    prev_by_epoch = {}
    prev_counter_by_epoch = {}
    epoch_base_us = {}
    # First frame of each epoch has no prior interval/counter baseline. A frame is
    # measured only once both endpoints of its interval are past warmup_ms.
    for fr in frames:
        epoch = fr["epoch"]
        prev_m = prev_by_epoch.get(epoch)
        m = frame_metrics(fr, prev_m, semantics)
        prev_by_epoch[epoch] = m
        first_us = fr["scans"][0]["scan_done_t_ms"]
        last_us = fr["scans"][-1]["scan_done_t_ms"]
        if epoch not in epoch_base_us:
            epoch_base_us[epoch] = first_us
        base_us = epoch_base_us[epoch]
        warm = (last_us - base_us > warmup_us and
                prev_m is not None and prev_m["last_done_us"] - base_us > warmup_us)
        if m["frame_interval_ms"] is None or not warm:
            excluded_warmup += 1
            prev_counter_by_epoch[epoch] = fr
            continue
        apply_counters(m, fr, prev_counter_by_epoch.get(epoch), bits, cpu_hz)
        prev_counter_by_epoch[epoch] = fr
        out_frames.append(m)
    if not out_frames:
        raise TraceError("no frames remain after warmup exclusion; cannot measure anything")
    return summarize(meta, out_frames, duplicates, excluded_warmup, all_rows,
                     semantics, seq_digest, len(frames))


def _sum_known(values):
    known = [v for v in values if v is not None]
    return sum(known), len(values) - len(known)


def summarize(meta, frames, duplicates, excluded_warmup, all_rows,
              semantics, seq_digest, frames_total):
    interval_us_total, interval_unknown = _sum_known([m["frame_interval_us"] for m in frames])
    duration_ms = interval_us_total / 1000.0
    epochs = sorted(set(m["epoch"] for m in frames))
    counters = {}
    for name, key in (("error_count", "errors"), ("fallback_count", "fallbacks"),
                      ("underrun_count", "underruns"), ("valid_bytes", "bytes")):
        total, unknown = _sum_known([m[key] for m in frames])
        counters[name] = {"total": total, "unknown_frames": unknown}
    busy_total, busy_unknown = _sum_known([m["cpu_busy_ms"] for m in frames])
    seg_totals = {}
    for name in SEG_FIELDS:
        total, unknown = _sum_known([m["seg"][name] for m in frames])
        seg_totals[name] = {"total": total, "unknown_frames": unknown}
    seg_grand, _ = _sum_known([m["seg_total_us"] for m in frames])
    # Physical check: six wall-clock segments can exceed CPU busy because wait
    # may sleep, so this is advisory. Hard limit is busy_us <= window (see gate).
    seg_over_busy = 0
    busy_compared = 0
    busy_over_window = 0
    window_compared = 0
    busy_total_us_equiv = 0.0
    for m in frames:
        if m["cpu_busy_ms"] is not None and m["seg_total_us"] is not None:
            busy_compared += 1
            if m["seg_total_us"] > m["cpu_busy_ms"] * 1000.0 + 1.0:
                seg_over_busy += 1
        if m["cpu_busy_ms"] is not None and m["frame_interval_us"] is not None:
            window_compared += 1
            busy_us = m["cpu_busy_ms"] * 1000.0
            if busy_us > m["frame_interval_us"] + 1.0:
                busy_over_window += 1
    scan_gaps_ms = [g for m in frames for g in m["scan_intervals_ms"]]
    scans_total = sum(m["scan_count"] for m in frames)
    per_metric = {
        "frame_interval_ms": [m["frame_interval_ms"] for m in frames],
        "submit_to_render_ms": [m["submit_render_ms"] for m in frames],
        "render_to_submit_ms": [m["render_submit_ms"] for m in frames],
        "submit_to_first_scan_ms": [m["submit_first_scan_ms"] for m in frames],
        "first_scan_latency_ms": [m["first_scan_latency_ms"] for m in frames],
        "scan_residual_ms": [m["scan_residual_ms"] for m in frames],
        "scan_interval_ms": scan_gaps_ms,
        "segment_total_us": [m["seg_total_us"] for m in frames],
        "cpu_busy_ms": [m["cpu_busy_ms"] for m in frames],
        **{("segment_" + name): [m["seg"][name] for m in frames] for name in SEG_FIELDS},
        "valid_bytes": [m["bytes"] for m in frames],
        "error_count": [m["errors"] for m in frames],
        "fallback_count": [m["fallbacks"] for m in frames],
        "underrun_count": [m["underruns"] for m in frames],
    }
    dists = {k: dist_stats(v) for k, v in per_metric.items()}
    epochs_info = []
    for ep in epochs:
        ep_frames = [m for m in frames if m["epoch"] == ep]
        ep_us, ep_unknown = _sum_known([m["frame_interval_us"] for m in ep_frames])
        epochs_info.append({
            "epoch": ep, "frames": len(ep_frames),
            "first_frame_id": ep_frames[0]["frame_id"],
            "last_frame_id": ep_frames[-1]["frame_id"],
            "measured_ms": ep_us / 1000.0, "interval_unknown_frames": ep_unknown,
        })
    return {
        "analysis_version": ANALYSIS_VERSION,
        "format": meta["format"],
        "source": meta["source"],
        "side": meta["side"],
        "seq": int(meta["seq"]),
        "run_id": meta["run_id"],
        "config_id": meta["config_id"],
        "quality_id": meta["quality_id"],
        "log_config_id": meta["log_config_id"],
        "time_semantics": semantics,
        "time_semantics_declared": "time_semantics" in meta,
        "time_semantics_note": (
            "dispatch_then_render: submit_done_t_ms is work-dispatch completion, not display submit; "
            "submit_done < render_done < first_scan_done. "
            "render_then_submit: CPU renders first, then display submit; "
            "render_done < submit_done < first_scan_done."
        ),
        "evidence_hashes": {k: meta[k] for k in HASH_KEYS},
        "hash_identity": {k: meta[k] for k in HASH_KEYS},
        "content_verification_basis": "sha256 of CSV content/metadata asset; host-side offline check only",
        "data_sha256": meta["data_sha256"],
        "counter_bits": int(meta["counter_bits"]),
        "cpu_hz": int(meta["cpu_hz"]),
        "warmup_ms": int(meta["warmup_ms"]),
        "rows_total": all_rows,
        "duplicate_scans_excluded": duplicates,
        "warmup_frames_excluded": excluded_warmup,
        "frames_total_unique": frames_total,
        "sequence_sha256": seq_digest,
        "frames_measured": len(frames),
        "scans_total": scans_total,
        "frames_with_unknown_interval": interval_unknown,
        "duration_ms_known": duration_ms,
        "duration_us_known": interval_us_total,
        "duration_seconds_known": interval_us_total / 1000000.0,
        "epochs": epochs_info,
        "counter_totals": counters,
        "cpu_busy_ms_total": busy_total,
        "cpu_busy_ms_unknown_frames": busy_unknown,
        "segment_totals_us": seg_totals,
        "segment_total_us_sum": seg_grand,
        "busy_check": {
            "note": "segments are wall-clock and may include sleeping wait; segment_total > cpu_busy is advisory only",
            "frames_compared": busy_compared,
            "frames_seg_over_cpu_advisory": seg_over_busy,
            "window_compared": window_compared,
            "frames_busy_over_window": busy_over_window,
        },
        "distributions": dists,
        "note": "host-side offline analysis of supplied trace; source=%s; not hardware evidence by itself" % meta["source"],
    }


COMMON_KEY_METRICS = [
    "first_scan_latency_ms", "scan_residual_ms",
    "submit_to_first_scan_ms", "cpu_busy_ms", "segment_total_us",
] + ["segment_" + name + "_us" for name in SEGMENTS]
SEMANTICS_KEY_METRIC = {
    "dispatch_then_render": "submit_to_render_ms",
    "render_then_submit": "render_to_submit_ms",
}
KEY_METRICS = COMMON_KEY_METRICS + ["submit_to_render_ms", "render_to_submit_ms"]
ZERO_ERROR_COUNTERS = ["error_count"]
NON_INCREASING_COUNTERS = ["fallback_count", "underrun_count"]
EVIDENCE_COUNTERS = ["error_count", "fallback_count", "underrun_count", "valid_bytes"]
EQUIVALENCE_KEYS = [
    "format", "config_id", "quality_id", "log_config_id",
    "content_sha256", "input_sha256", "compile_sha256", "build_sha256", "log_sha256",
    "time_semantics", "sequence_sha256", "frames_total_unique",
    "counter_bits", "cpu_hz", "warmup_ms",
]
ZERO_BASE_REGRESSION_PCT = 1000000.0


def key_metrics_for_semantics(semantics):
    return COMMON_KEY_METRICS + [SEMANTICS_KEY_METRIC[semantics]]


def _equiv_value(trace, key):
    if key in HASH_KEYS:
        return trace.get("hash_identity", trace.get("evidence_hashes", {})).get(key)
    if key == "format":
        return trace.get("format")
    return trace.get(key)


def _p95(analysis, metric):
    d = analysis["distributions"].get(metric) or {}
    return d.get("p95")


def _improvement_pct(a_val, b_val):
    """Positive = B lower/better; (A-B)/A*100. A==0<B is a finite huge regression."""
    if a_val is None or b_val is None:
        return None
    if a_val == 0:
        if b_val == 0:
            return 0.0
        return -ZERO_BASE_REGRESSION_PCT
    return (a_val - b_val) / float(a_val) * 100.0


def _regression_pct(a_val, b_val):
    """Regression >0 = B worse than A; (B-A)/A*100. A==0<B is finite huge regression."""
    if a_val is None or b_val is None:
        return None
    if a_val == 0:
        return 0.0 if b_val == 0 else ZERO_BASE_REGRESSION_PCT
    return (b_val - a_val) / float(a_val) * 100.0


def evaluate_gate(pairs, require_board=True):
    """Strict A/B gate over pre-analyzed traces.

    pairs: list of (analysis_A, analysis_B), one per round in round order.
    require_board: True requires every trace source == "board".
    """
    failures = []
    warnings = []
    traces = []
    for idx, (a, b) in enumerate(pairs, start=1):
        for side, t in (("A", a), ("B", b)):
            if t.get("side") != side:
                failures.append("pair %d: expected side %s, got %r" % (idx, side, t.get("side")))
            traces.append((idx, side, t))
    if len(pairs) < MIN_PAIRS:
        failures.append("insufficient pairs: %d < %d" % (len(pairs), MIN_PAIRS))
    if len(traces) != 2 * len(pairs):
        failures.append("trace count %d does not match %d pairs" % (len(traces), len(pairs)))
    seqs = [t["seq"] for _, _, t in traces]
    if len(set(seqs)) != len(seqs):
        failures.append("duplicate seq values across traces")
    if sorted(seqs) != list(range(1, len(traces) + 1)):
        failures.append("seq values must be contiguous 1..%d (missing/extra run evidence); got %s" % (
            len(traces), ",".join(map(str, sorted(seqs)))))
    run_ids = [t["run_id"] for _, _, t in traces]
    if len(set(run_ids)) != len(run_ids):
        failures.append("duplicate run_id across traces")
    data_shas = [t["data_sha256"] for _, _, t in traces]
    if len(set(data_shas)) != len(data_shas):
        failures.append("duplicate trace content sha256 across runs")
    ordered = sorted(traces, key=lambda x: x[2]["seq"])
    sides_ordered = [s for _, s, _ in ordered]
    expected_pattern = ["A", "B"] * len(pairs)
    if sides_ordered != expected_pattern:
        failures.append("A/B runs must strictly alternate A,B,A,B by seq; got %s" % ",".join(sides_ordered))
    # Pair i must occupy seq positions (2i, 2i+1) in chronological order.
    for i, (a, b) in enumerate(pairs):
        expected = {a["seq"], b["seq"]}
        slot = {ordered[2 * i][2]["seq"], ordered[2 * i + 1][2]["seq"]} if 2 * i + 1 < len(ordered) else None
        if expected != slot:
            failures.append("pair %d is not the %d-th chronological A/B pair" % (i + 1, i + 1))
    # Equivalence across every trace, not just within pairs.
    for key in EQUIVALENCE_KEYS:
        vals = {_equiv_value(t, key) for _, _, t in traces}
        if len(vals) != 1 or None in vals:
            failures.append("non-equivalent %s across runs: %s" % (key, sorted(map(str, vals))))
    sources = sorted({t["source"] for _, _, t in traces})
    if require_board:
        if sources != ["board"]:
            failures.append("evidence is not board-measured (sources: %s); host_sim/synthetic cannot pass gate" % ", ".join(sources))
    elif len(sources) != 1:
        failures.append("mixed evidence sources across runs: %s" % ", ".join(sources))
    semantics_set = sorted({t["time_semantics"] for _, _, t in traces})
    if len(semantics_set) != 1:
        failures.append("mixed time_semantics across runs: %s (gate requires one semantics)" % ", ".join(semantics_set))
    gate_semantics = semantics_set[0] if len(semantics_set) == 1 else None
    gate_key_metrics = (key_metrics_for_semantics(gate_semantics)
                        if gate_semantics is not None else COMMON_KEY_METRICS)
    # Per-trace evidence completeness and duration.
    for idx, side, t in traces:
        tag = "pair %d %s (run_id=%s)" % (idx, side, t["run_id"])
        if t["frames_measured"] < 1:
            failures.append(tag + ": no post-warmup measured frames")
        if t["warmup_frames_excluded"] < 1:
            failures.append(tag + ": no warmup frames excluded; warmup not evidenced")
        if t["warmup_ms"] < MIN_WARMUP_MS:
            failures.append(tag + ": warmup_ms %d < required %d" % (t["warmup_ms"], MIN_WARMUP_MS))
        if t["duration_us_known"] < MIN_ROUND_MS * 1000:
            failures.append(tag + ": measured duration %.3f s < %.1f s" % (
                t["duration_us_known"] / 1000000.0, MIN_ROUND_MS / 1000.0))
        bcheck = t["busy_check"]
        if bcheck.get("frames_busy_over_window", 0) > 0:
            failures.append(tag + ": CPU busy exceeds same-frame window in %d frames (>1us tolerance)"
                            % bcheck["frames_busy_over_window"])
        if bcheck.get("frames_seg_over_cpu_advisory", 0) > 0:
            warnings.append(tag + ": wall-clock segment total exceeds CPU busy in %d frames (advisory; wait may sleep)"
                            % bcheck["frames_seg_over_cpu_advisory"])
        if _p95(t, "frame_interval_ms") is None:
            failures.append(tag + ": primary metric P95 unknown")
        trace_km = key_metrics_for_semantics(t["time_semantics"])
        for m in trace_km:
            if _p95(t, m) is None:
                failures.append(tag + ": key metric %s P95 unknown (missing evidence)" % m)
        for c in EVIDENCE_COUNTERS:
            if t["counter_totals"][c]["unknown_frames"] != 0:
                failures.append(tag + ": %s unknown in %d measured frames (missing evidence)" % (
                    c, t["counter_totals"][c]["unknown_frames"]))
        for m in trace_km:
            d = t["distributions"].get(m) or {}
            if d.get("known", 0) != t["frames_measured"]:
                failures.append(tag + ": key metric %s has %d/%d known post-warmup frames (missing evidence)" % (
                    m, d.get("known", 0), t["frames_measured"]))
    if len(pairs) >= 2:
        for side, pick in (("A", 0), ("B", 1)):
            side_pairs = [pairs[i][pick] for i in range(len(pairs))]
            for j, t in enumerate(side_pairs[1:], start=2):
                ref = side_pairs[j - 2]["duration_us_known"]
                cur = t["duration_us_known"]
                if abs(cur - ref) > max(0.10 * ref, 1000000):
                    failures.append("pair %d %s duration %.3f s deviates >10%% from prior pair %.3f s (fluctuation/coverage mismatch)" % (
                        j, side, cur / 1000000.0, ref / 1000000.0))
    # Measured primary-metric fluctuation envelope across rounds (per side).
    noise_pct = 0.0
    noise_detail = {}
    for side, pick in (("A", 0), ("B", 1)):
        vals = [_p95(pairs[i][pick], "frame_interval_ms") for i in range(len(pairs))]
        known = [v for v in vals if v is not None]
        if known and min(known) > 0:
            spread = (max(known) - min(known)) / min(known) * 100.0
            noise_detail[side] = round(spread, 3)
            noise_pct = max(noise_pct, spread)
        else:
            noise_detail[side] = None
    required_improvement = max(PRIMARY_MIN_IMPROVEMENT_PCT, noise_pct, FLUCTUATION_PCT)
    # Per-round primary improvement and key metric regressions.
    round_results = []
    regressed_pairs = {m: 0 for m in gate_key_metrics}
    for i, (a, b) in enumerate(pairs, start=1):
        tag = "pair %d" % i
        p95a = _p95(a, "frame_interval_ms")
        p95b = _p95(b, "frame_interval_ms")
        imp = _improvement_pct(p95a, p95b)
        round_res = {"pair": i, "primary_p95_a_ms": p95a, "primary_p95_b_ms": p95b,
                     "primary_improvement_pct": None if imp is None else round(imp, 3),
                     "key_regressions": {}}
        if imp is None:
            failures.append(tag + ": primary metric unavailable")
        else:
            if not (imp >= PRIMARY_MIN_IMPROVEMENT_PCT and imp > FLUCTUATION_PCT
                    and imp > noise_pct):
                failures.append(tag + ": primary improvement %.3f%% must exceed required %.3f%% "
                                "(min %.1f%%, measured fluctuation %.3f%%)" % (
                                    imp, required_improvement, PRIMARY_MIN_IMPROVEMENT_PCT, noise_pct))
            round_res["primary_required_pct"] = round(required_improvement, 3)
        for m in gate_key_metrics:
            av, bv = _p95(a, m), _p95(b, m)
            reg = _regression_pct(av, bv)
            if reg is None:
                round_res["key_regressions"][m] = None
                continue
            round_res["key_regressions"][m] = round(reg, 3)
            if reg > REGRESSION_MAX_PCT:
                regressed_pairs[m] += 1
                round_res.setdefault("regressed", []).append(m)
        for c in ZERO_ERROR_COUNTERS:
            ta = a["counter_totals"][c]["total"]
            tb = b["counter_totals"][c]["total"]
            round_res[c + "_a_total"] = ta
            round_res[c + "_b_total"] = tb
            if ta != 0 or tb != 0:
                failures.append(tag + ": %s must be zero in both A and B, got A=%d B=%d" % (c, ta, tb))
        for c in NON_INCREASING_COUNTERS:
            ta = a["counter_totals"][c]["total"]
            tb = b["counter_totals"][c]["total"]
            round_res[c + "_a_total"] = ta
            round_res[c + "_b_total"] = tb
            if tb > ta:
                failures.append(tag + ": %s increased A=%d -> B=%d" % (c, ta, tb))
        va = a["counter_totals"]["valid_bytes"]["total"]
        vb = b["counter_totals"]["valid_bytes"]["total"]
        round_res["valid_bytes_a_total"] = va
        round_res["valid_bytes_b_total"] = vb
        round_res["valid_bytes_change_pct"] = None if va == 0 else round((vb - va) / float(va) * 100.0, 3)
        if va > 0 and abs(vb - va) / float(va) > 0.05:
            warnings.append(tag + ": valid_bytes changed %.1f%% vs A (check content/coverage equivalence)" % (
                (vb - va) / float(va) * 100.0))
        round_results.append(round_res)
    for m, n in regressed_pairs.items():
        if n >= KEY_REPEAT_PAIRS:
            failures.append("repeatable regression > %.1f%% in %s: %d/%d pairs" % (
                REGRESSION_MAX_PCT, m, n, len(pairs)))
        elif n == 1:
            warnings.append("single-pair regression > %.1f%% in %s (not repeated; recorded)" % (
                REGRESSION_MAX_PCT, m))
    evidence_sources = sources
    result = {
        "gate_version": GATE_VERSION,
        "passed": not failures,
        "failures": failures,
        "warnings": warnings,
        "pairs": len(pairs),
        "thresholds": {
            "min_pairs": MIN_PAIRS,
            "min_round_seconds": MIN_ROUND_MS / 1000.0,
            "min_warmup_ms": MIN_WARMUP_MS,
            "primary_metric": "frame_interval_ms.p95",
            "primary_min_improvement_pct": PRIMARY_MIN_IMPROVEMENT_PCT,
            "fluctuation_floor_pct": FLUCTUATION_PCT,
            "observed_primary_fluctuation_pct": round(noise_pct, 3),
            "observed_primary_fluctuation_by_side": noise_detail,
            "required_primary_improvement_pct": round(required_improvement, 3),
            "improvement_must_strictly_exceed_fluctuation": True,
            "regression_formula": "(B-A)/A*100; A=0<B is a finite huge regression",
            "regression_max_pct": REGRESSION_MAX_PCT,
            "key_regression_repeat_pairs": KEY_REPEAT_PAIRS,
            "key_metrics": gate_key_metrics,
            "zero_error_counters": ZERO_ERROR_COUNTERS,
            "non_increasing_counters": NON_INCREASING_COUNTERS,
            "busy_physical_limit_us": "frame cpu_busy <= same-frame window + 1us (gate reject)",
            "segment_vs_busy": "advisory/warning only; six segments are wall-clock and wait may sleep",
            "sequence_identity": "ordered unique (epoch,frame_id) across full trace incl. warmup; warmup count must match",
            "duration_consistency_max_deviation_frac": 0.10,
            "require_board": bool(require_board),
        },
        "time_semantics": gate_semantics,
        "evidence_sources": evidence_sources,
        "equivalence": {k: _equiv_value(traces[0][2], k) if traces else None
                        for k in EQUIVALENCE_KEYS},
        "rounds": round_results,
        "acceptance_note": "NOT FINAL ACCEPTANCE: this A/B gate is one evidence layer; "
                           "a separate 10-minute mixed stress test is still required.",
    }
    return result


def load_analyses(paths):
    out = []
    for p in paths:
        try:
            out.append(analyze_trace(p))
        except TraceError as exc:
            raise TraceError("%s: %s" % (p, exc))
    return out


def gate_from_paths(paths, require_board=True):
    traces = load_analyses(paths)
    ordered = sorted(traces, key=lambda t: t["seq"])
    if len(ordered) < 2:
        raise TraceError("gate needs at least 2 trace files (one A/B pair)")
    pairs = []
    for i in range(0, len(ordered), 2):
        chunk = ordered[i:i + 2]
        if len(chunk) != 2:
            # Odd trace count: surface it as a gate failure, not a silent drop.
            chunk = [chunk[0], chunk[0]]
        pairs.append((chunk[0], chunk[1]))
    return evaluate_gate(pairs, require_board=require_board)


USAGE = """usage:
  graphics_trace.py analyze FILE...
  graphics_trace.py gate [--allow-non-board] FILE...

analyze prints JSON per input file (list, order preserved).
gate prints one JSON result; default requires source=board on every trace.
Exit code 0 = ok (analyze) or gate passed; 1 = rejected/error; 2 = usage."""


def main(argv):
    if len(argv) < 2 or argv[1] in ("-h", "--help"):
        print(USAGE)
        return 2 if len(argv) < 2 else 0
    cmd = argv[1]
    try:
        if cmd == "analyze":
            if len(argv) < 3:
                print(USAGE)
                return 2
            results = load_analyses(argv[2:])
            print(json.dumps(results, ensure_ascii=False, indent=2, sort_keys=True))
            return 0
        if cmd == "gate":
            args = argv[2:]
            require_board = True
            if "--allow-non-board" in args:
                require_board = False
                args = [a for a in args if a != "--allow-non-board"]
            if len(args) < 2:
                print(USAGE)
                return 2
            res = gate_from_paths(args, require_board=require_board)
            print(json.dumps(res, ensure_ascii=False, indent=2, sort_keys=True))
            return 0 if res["passed"] else 1
        print("unknown command %r\n%s" % (cmd, USAGE), file=sys.stderr)
        return 2
    except TraceError as exc:
        print(json.dumps({"error": str(exc)}, ensure_ascii=False), file=sys.stderr)
        return 1
    except (OSError, UnicodeDecodeError) as exc:
        print(json.dumps({"error": "I/O or encoding error: %s" % exc}, ensure_ascii=False), file=sys.stderr)
        return 1


if __name__ == "__main__":
    sys.exit(main(sys.argv))
