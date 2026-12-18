#!/usr/bin/env python3
"""Self-tests for graphics_trace.py. All traces here are SYNTHETIC (host only).

Run from repo workspace:
  python -X utf8 tools/graphics_trace/tests/test_graphics_trace.py -v
Temp files are created under tests/gt_selftest_* and removed after each test.
"""
import contextlib
import copy
import io
import json
import os
import subprocess
import sys
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
for p in (ROOT, HERE):
    if p not in sys.path:
        sys.path.insert(0, p)
sys.dont_write_bytecode = True

import synth  # noqa: E402
import graphics_trace as gt  # noqa: E402

COL = {name: i for i, name in enumerate(gt.COLUMNS)}


def valid_rows(n_frames=10, **kw):
    return synth.timing_rows(n_frames, **kw)


def write_valid(dirpath, name, n_frames=10, rows_mutator=None, **kw):
    rows, upd = synth.timing_rows(n_frames, **kw)
    if rows_mutator is not None:
        rows = rows_mutator(rows)
    path = os.path.join(dirpath, name)
    synth.write_trace(path, rows, **upd)
    return path


def set_cell(row, column, value):
    row[COL[column]] = str(value)
    return row


class AnalyzerTests(unittest.TestCase):
    def setUp(self):
        self.dir = synth.make_tempdir(self)

    def test_basic_frames_duplicates_warmup_and_totals(self):
        rows, upd = synth.timing_rows(12, warmup_frames=2)
        # exact duplicate of frame 5 scan 1 inserted immediately after it
        idx = next(i for i, r in enumerate(rows)
                   if r[0] == "0" and r[1] == "5" and r[2] == "1")
        rows = rows[:idx + 1] + [list(rows[idx])] + rows[idx + 1:]
        p = os.path.join(self.dir, "basic.csv")
        synth.write_trace(p, rows, **upd)
        a = gt.analyze_trace(p)
        self.assertEqual(a["rows_total"], 25)
        self.assertEqual(a["duplicate_scans_excluded"], 1)
        self.assertEqual(a["warmup_frames_excluded"], 3)
        self.assertEqual(a["frames_measured"], 9)
        self.assertEqual(a["duration_ms_known"], 180.0)
        self.assertAlmostEqual(a["duration_seconds_known"], 0.18)
        self.assertEqual(a["distributions"]["frame_interval_ms"]["p95"], 20.0)
        # segment sums and CPU busy from cycle deltas
        self.assertEqual(a["counter_totals"]["valid_bytes"]["total"], 9000)
        self.assertAlmostEqual(a["cpu_busy_ms_total"], 9 * 11.4, places=6)
        self.assertEqual(a["busy_check"]["frames_compared"], 9)
        self.assertEqual(a["busy_check"]["frames_seg_over_cpu_advisory"], 0)
        self.assertEqual(a["busy_check"]["frames_busy_over_window"], 0)
        self.assertEqual(a["distributions"]["cpu_busy_ms"]["p50"], 11.4)
        # submit, render and independent first scan are distinct intervals;
        # first_scan_done equals the frame's first scan_done (10ms)
        self.assertEqual(a["time_semantics"], "dispatch_then_render")
        self.assertEqual(a["distributions"]["submit_to_render_ms"]["p95"], 2.0)
        self.assertEqual(a["distributions"]["first_scan_latency_ms"]["p95"], 6.0)
        self.assertEqual(a["distributions"]["scan_residual_ms"]["p95"], 10.0)
        self.assertEqual(a["distributions"]["submit_to_first_scan_ms"]["p95"], 8.0)
        self.assertEqual(a["counter_totals"]["error_count"]["total"], 0)
        self.assertEqual(a["source"], "synthetic")
        self.assertIn("not hardware evidence", a["note"])

    def test_duplicate_conflict_and_scan_order_rejected(self):
        rows, upd = synth.timing_rows(6, warmup_frames=1)
        idx = next(i for i, r in enumerate(rows)
                   if r[0] == "0" and r[1] == "3" and r[2] == "1")
        bad = copy.deepcopy(rows)
        dup = set_cell(list(bad[idx]), "draw_us", 12345)
        bad.insert(idx + 1, dup)
        p = os.path.join(self.dir, "dupconflict.csv")
        synth.write_trace(p, bad, **upd)
        with self.assertRaises(gt.TraceError) as cm:
            gt.analyze_trace(p)
        self.assertIn("conflicting", str(cm.exception))
        # swap scan order in frame 3
        a, b = idx, next(i for i, r in enumerate(rows)
                         if r[0] == "0" and r[1] == "3" and r[2] == "2")
        bad3 = copy.deepcopy(rows)
        bad3[a], bad3[b] = bad3[b], bad3[a]
        p3 = os.path.join(self.dir, "scanorder.csv")
        synth.write_trace(p3, bad3, **upd)
        with self.assertRaises(gt.TraceError):
            gt.analyze_trace(p3)

    def test_metadata_required_unknown_and_sha_reject(self):
        rows, upd = synth.timing_rows(5)
        p = os.path.join(self.dir, "nohash.csv")
        synth.write_trace(p, rows, drop_meta=("input_sha256",), **upd)
        with self.assertRaises(gt.TraceError) as cm:
            gt.analyze_trace(p)
        self.assertIn("input_sha256", str(cm.exception))
        p2 = os.path.join(self.dir, "badsha.csv")
        synth.write_trace(p2, rows, **upd)
        with open(p2, encoding="utf-8") as fh:
            txt = fh.read().replace("1002", "1003", 1)
        with open(p2, "w", encoding="utf-8", newline="") as fh:
            fh.write(txt)
        with self.assertRaises(gt.TraceError) as cm:
            gt.analyze_trace(p2)
        self.assertIn("data_sha256 mismatch", str(cm.exception))
        p3 = os.path.join(self.dir, "badfmt.csv")
        synth.write_trace(p3, rows, format="graphics_trace_v2", **upd)
        with self.assertRaises(gt.TraceError):
            gt.analyze_trace(p3)
        p4 = os.path.join(self.dir, "badsource.csv")
        synth.write_trace(p4, rows, source="rumor", **upd)
        with self.assertRaises(gt.TraceError) as cm:
            gt.analyze_trace(p4)
        self.assertIn("source", str(cm.exception))
        p5 = os.path.join(self.dir, "extra.csv")
        synth.write_trace(p5, rows, extra_meta={"app_name": "forbidden"}, **upd)
        with self.assertRaises(gt.TraceError) as cm:
            gt.analyze_trace(p5)
        self.assertIn("unknown metadata", str(cm.exception))

    def test_counter_wrap_restart_and_epoch_boundaries(self):
        # 16-bit counters wrap mid-trace; timestamps stay continuous in one epoch.
        rows, upd = synth.timing_rows(8, warmup_frames=2, counter_bits=16,
                                      cpu_step=11400, bytes_step=20000,
                                      start_cpu=1000, start_bytes=50000)
        p = os.path.join(self.dir, "wrap.csv")
        synth.write_trace(p, rows, **upd)
        a = gt.analyze_trace(p)
        self.assertEqual(a["frames_measured"], 5)
        # values written stay < 65536; wrap handled via modular delta (< half range)
        wrapped = any(int(r[COL["valid_bytes_total"]]) < 20000
                      for r in rows if r[COL["valid_bytes_total"]] != "?")
        self.assertTrue(wrapped, "synthetic trace must actually exercise a 16-bit wrap")
        self.assertEqual(a["counter_totals"]["valid_bytes"]["total"], 5 * 20000)
        self.assertAlmostEqual(a["cpu_busy_ms_total"], 5 * 11.4, places=6)
        # New epoch: no interval, warmup base, or counter delta may cross it.
        rows2, upd2 = synth.timing_rows(5, warmup_frames=1, start_us=2000000,
                                        frame0_id=1, seq=1, counter_bits=16,
                                        cpu_step=11400, bytes_step=20000,
                                        start_cpu=1000, start_bytes=60000)
        for r in rows2:
            r[0] = "1"
        rows3 = rows + rows2
        p2 = os.path.join(self.dir, "restart.csv")
        synth.write_trace(p2, rows3, **upd)
        b = gt.analyze_trace(p2)
        self.assertEqual(len(b["epochs"]), 2)
        # intervals only exist inside measured epochs; duration never crosses restart
        self.assertEqual(b["frames_with_unknown_interval"], 0)
        self.assertEqual(b["frames_measured"], 5 + 2)
        self.assertEqual(b["duration_ms_known"], 140.0)
        self.assertEqual(b["distributions"]["frame_interval_ms"]["min"], 20.0)
        self.assertEqual(b["counter_totals"]["valid_bytes"]["total"], 5 * 20000 + 2 * 20000)
        # restart frame's counter delta starts from its own new baseline, not old epoch
        self.assertEqual(b["counter_totals"]["valid_bytes"]["unknown_frames"], 0)
        # Counter drop larger than a single wrap is ambiguous -> rejected.
        rows4, upd4 = synth.timing_rows(5, warmup_frames=1)
        rows4[-1][COL["valid_bytes_total"]] = "1"
        p4 = os.path.join(self.dir, "ctrrestart.csv")
        synth.write_trace(p4, rows4, **upd4)
        with self.assertRaises(gt.TraceError) as cm:
            gt.analyze_trace(p4)
        self.assertIn("ambiguous counter wrap/restart", str(cm.exception))

    def test_unknown_fields_stay_unknown_and_submit_is_never_first_scan(self):
        rows, upd = synth.timing_rows(8, warmup_frames=2)
        # remove draw_us on one scan row of a measured frame
        for r in rows:
            if r[0] == "0" and r[1] == "5" and r[2] == "1":
                r[COL["draw_us"]] = "?"
        p = os.path.join(self.dir, "unknown.csv")
        synth.write_trace(p, rows, **upd)
        a = gt.analyze_trace(p)
        seg = a["distributions"]["segment_total_us"]
        self.assertEqual(seg["count"], 5)
        self.assertEqual(seg["known"], 4)
        self.assertEqual(seg["unknown"], 1)
        self.assertEqual(seg["p50"], 9500)
        self.assertEqual(a["segment_totals_us"]["draw_us"]["unknown_frames"], 1)
        # first_scan_done == submit_done must be rejected, not treated as first scan
        r2, u2 = valid_rows(6)
        for r in r2:
            if r[0] == "0" and r[1] == "3" and r[2] == "1":
                r[COL["first_scan_done_t_ms"]] = r[COL["submit_done_t_ms"]]
        p2 = os.path.join(self.dir, "submit_as_first.csv")
        synth.write_trace(p2, r2, **u2)
        with self.assertRaises(gt.TraceError) as cm:
            gt.analyze_trace(p2)
        self.assertIn("first_scan_done", str(cm.exception))
        # first_scan_done == render_done also rejected
        r3, u3 = valid_rows(6)
        for r in r3:
            if r[0] == "0" and r[1] == "4" and r[2] == "1":
                r[COL["first_scan_done_t_ms"]] = r[COL["render_done_t_ms"]]
        p3 = os.path.join(self.dir, "render_as_first.csv")
        synth.write_trace(p3, r3, **u3)
        with self.assertRaises(gt.TraceError):
            gt.analyze_trace(p3)
        # submit_done filled only on one scan row is a protocol error
        r4, u4 = valid_rows(6)
        for r in r4:
            if r[0] == "0" and r[1] == "2" and r[2] == "2":
                r[COL["submit_done_t_ms"]] = "1000"
        p4 = os.path.join(self.dir, "conflict_ts.csv")
        synth.write_trace(p4, r4, **u4)
        with self.assertRaises(gt.TraceError) as cm:
            gt.analyze_trace(p4)
        self.assertIn("conflicting", str(cm.exception))

    def test_malformed_rows_columns_and_quantiles(self):
        rows, upd = valid_rows(5)
        p = os.path.join(self.dir, "missing_col.csv")
        bad = [list(r) for r in rows]
        bad[2] = bad[2][:-1]
        synth.write_trace(p, bad, **upd)
        with self.assertRaises(gt.TraceError) as cm:
            gt.analyze_trace(p)
        self.assertIn("expected", str(cm.exception))
        p2 = os.path.join(self.dir, "bad_ts.csv")
        bad2 = [list(r) for r in rows]
        bad2[3][COL["scan_done_t_ms"]] = "12.3456"
        synth.write_trace(p2, bad2, **upd)
        with self.assertRaises(gt.TraceError):
            gt.analyze_trace(p2)
        p3 = os.path.join(self.dir, "neg_seg.csv")
        bad3 = [list(r) for r in rows]
        bad3[2][COL["draw_us"]] = "-5"
        synth.write_trace(p3, bad3, **upd)
        with self.assertRaises(gt.TraceError):
            gt.analyze_trace(p3)
        # nearest-rank quantiles on 4 known values: p50=2, p95=4, p99=4
        d = gt.dist_stats([4, None, 1, 3, 2])
        self.assertEqual((d["count"], d["known"], d["unknown"]), (5, 4, 1))
        self.assertEqual(d["p50"], 2)
        self.assertEqual(d["p95"], 4)
        self.assertEqual(d["p99"], 4)
        # scan_done must advance strictly
        r4, u4 = valid_rows(5)
        for r in r4:
            if r[0] == "0" and r[1] == "3" and r[2] == "2":
                prev = next(x for x in r4 if x[0] == "0" and x[1] == "3" and x[2] == "1")
                r[COL["scan_done_t_ms"]] = prev[COL["scan_done_t_ms"]]
        p4 = os.path.join(self.dir, "ts_equal.csv")
        synth.write_trace(p4, r4, **u4)
        with self.assertRaises(gt.TraceError):
            gt.analyze_trace(p4)
        r5, u5 = valid_rows(5)
        for r in r5:
            if r[0] == "0" and r[1] == "3" and r[2] == "1":
                r[COL["scan_done_t_ms"]] = "1.0"
        p5 = os.path.join(self.dir, "ts_back.csv")
        synth.write_trace(p5, r5, **u5)
        with self.assertRaises(gt.TraceError):
            gt.analyze_trace(p5)

def make_gate_dir(testcase):
    d = synth.make_tempdir(testcase)
    return d


GATE_FRAMES = 400
GATE_SECONDS = 40.0


def gate_frames(interval_ms):
    return int(GATE_SECONDS / (interval_ms / 1000.0)) + 10


def build_round(dirpath, seq, side, interval_ms=100, frames=None,
                render_off_us=None, first_off_us=None, err_total=0,
                time_semantics="dispatch_then_render",
                segs=None, cpu_step=None, **meta_overrides):
    """One >=30 s synthetic round with explicit metadata; returns path."""
    if frames is None:
        frames = GATE_FRAMES
    interval_us = int(round(interval_ms * 1000))
    rows, upd = synth.timing_rows(
        frames, interval_us=interval_us, warmup_frames=5,
        frame0_id=1, seq=seq, side=side, run_id="run-%s-%d" % (side, seq),
        source="synthetic", start_us=1000000 + seq * 1000000,
        time_semantics=time_semantics, segs=segs,
        cpu_step=cpu_step if cpu_step is not None else interval_us)
    upd["warmup_ms"] = 5000
    if render_off_us is not None:
        for r in rows:
            if r[COL["render_done_t_ms"]] != "?":
                base = int(round(float(r[COL["scan_done_t_ms"]]) * 1000)) - (
                    interval_us if r[2] == "2" else interval_us // 2)
                r[COL["render_done_t_ms"]] = synth.fmt_ms(base + render_off_us)
    if first_off_us is not None:
        for r in rows:
            if r[COL["first_scan_done_t_ms"]] != "?":
                base = int(round(float(r[COL["scan_done_t_ms"]]) * 1000)) - (
                    interval_us if r[2] == "2" else interval_us // 2)
                r[COL["first_scan_done_t_ms"]] = synth.fmt_ms(base + first_off_us)
    if err_total:
        # inject a nonzero cumulative error counter on the last row
        for r in reversed(rows):
            if r[COL["error_count"]] != "?":
                r[COL["error_count"]] = str(err_total)
                break
    path = os.path.join(dirpath, "%s_%d.csv" % (side, seq))
    synth.write_trace(path, rows, **upd, **meta_overrides)
    return path


def rewrite_round(src_path, dst_path, mutate):
    """Re-emit an existing synthetic trace with a row mutation and fresh hash."""
    from graphics_trace import COLUMNS
    with open(src_path, encoding="utf-8") as fh:
        lines = fh.read().split("\n")
    meta_lines = [l for l in lines if l.startswith("#meta ")]
    meta = dict(l[6:].split("=", 1) for l in meta_lines)
    body = [l for l in lines if l and not l.startswith("#")]
    header, data = body[0], body[1:]
    rows = [l.split(",") for l in data]
    rows = mutate(rows, meta) or rows
    with open(dst_path, "w", encoding="utf-8", newline="") as fh:
        fh.write("#meta format=graphics_trace_v1\n")
        csv_lines = [header] + [",".join(r) for r in rows]
        import hashlib
        sha = hashlib.sha256(("\n".join(csv_lines) + "\n").encode("utf-8")).hexdigest()
        keep = {k: v for k, v in meta.items() if k not in ("format", "data_sha256")}
        for k, v in keep.items():
            fh.write("#meta %s=%s\n" % (k, v))
        fh.write("#meta data_sha256=%s\n" % sha)
        fh.write("\n".join(csv_lines) + "\n")
    return dst_path


def build_pairs(dirpath, n_pairs=3, a_interval=100.0, b_interval=90.0,
                b_first_off_us=None, b_render_off_us=None, err_total=0,
                overrides=None, sides=None, time_semantics="dispatch_then_render",
                frames=None, segs=None, a_cpu_step=None, b_cpu_step=None,
                a_frames=None, b_frames=None):
    paths = []
    seq = 1
    for i in range(n_pairs):
        extra = dict(overrides or {})
        a_side, b_side = (sides[i] if sides else ("A", "B"))
        # Same fixed task: A and B cover the identical frame sequence. Frames must be
        # enough for the faster side to reach >= 40 s; slower side runs longer.
        shared = (frames if frames is not None
                  else max(gate_frames(a_interval), gate_frames(b_interval)))
        a_fr = a_frames if a_frames is not None else shared
        b_fr = b_frames if b_frames is not None else shared
        paths.append(build_round(
            dirpath, seq, a_side, a_interval, frames=a_fr,
            time_semantics=time_semantics, segs=segs, cpu_step=a_cpu_step,
            **extra))
        seq += 1
        paths.append(build_round(
            dirpath, seq, b_side, b_interval, frames=b_fr,
            render_off_us=b_render_off_us,
            first_off_us=b_first_off_us,
            err_total=err_total, time_semantics=time_semantics,
            segs=segs, cpu_step=b_cpu_step, **extra))
        seq += 1
    return paths


class GateTests(unittest.TestCase):
    def setUp(self):
        self.dir = synth.make_tempdir(self)

    def gate(self, paths, require_board=False):
        return gt.gate_from_paths(paths, require_board=require_board)

    def test_positive_gate_three_pairs_alternating(self):
        paths = build_pairs(self.dir)
        res = self.gate(paths, require_board=False)
        self.assertTrue(res["passed"], res["failures"])
        self.assertEqual(res["pairs"], 3)
        self.assertEqual(res["evidence_sources"], ["synthetic"])
        self.assertEqual(res["thresholds"]["min_pairs"], 3)
        self.assertEqual(res["thresholds"]["min_round_seconds"], 30.0)
        for r in res["rounds"]:
            self.assertGreaterEqual(r["primary_improvement_pct"], 10.0)
        self.assertIn("NOT FINAL ACCEPTANCE", res["acceptance_note"])
        self.assertIn("10-minute mixed stress", res["acceptance_note"])
        # default strict gate must reject synthetic evidence
        res2 = self.gate(paths, require_board=True)
        self.assertFalse(res2["passed"])
        self.assertTrue(any("not board-measured" in f for f in res2["failures"]))

    def test_gate_rejects_insufficient_pairs_and_short_rounds(self):
        paths = build_pairs(self.dir, n_pairs=2)
        res = self.gate(paths)
        self.assertFalse(res["passed"])
        self.assertTrue(any("insufficient pairs" in f for f in res["failures"]))
        d2 = synth.make_tempdir(self)
        short = [build_round(d2, i + 1, "A" if i % 2 == 0 else "B", 100.0,
                             frames=90) for i in range(6)]
        res2 = self.gate(short)
        self.assertFalse(res2["passed"])
        self.assertTrue(any("measured duration" in f for f in res2["failures"]))
        # Too few frames to measure at all after warmup -> rejected as malformed, never scored
        d3 = synth.make_tempdir(self)
        tiny = [build_round(d3, i + 1, "A" if i % 2 == 0 else "B", 100.0,
                            frames=20) for i in range(6)]
        with self.assertRaises(gt.TraceError):
            self.gate(tiny)

    def test_gate_rejects_non_alternating_and_missing_seq(self):
        paths = build_pairs(self.dir)
        # trace contents are passed as chronological pairs, but a run is mislabeled
        # A where B was expected -> must reject
        d2 = synth.make_tempdir(self)
        bad = build_pairs(d2, sides=[("A", "B"), ("A", "A"), ("A", "B")])
        res = self.gate(bad)
        self.assertFalse(res["passed"])
        self.assertTrue(any("one A and one B" in f or "expected side" in f
                            for f in res["failures"]), res["failures"])
        res2 = self.gate(list(paths[:5]) + [paths[0]])
        self.assertFalse(res2["passed"])

    def test_gate_rejects_non_equivalent_config_quality_hashes(self):
        good = build_pairs(self.dir)
        d2 = synth.make_tempdir(self)
        # one B run has different quality
        rows, upd = synth.timing_rows(330, interval_us=90000, warmup_frames=5,
                                      frame0_id=1, seq=2, side="B",
                                      run_id="run-B-2-badq", source="synthetic")
        upd["warmup_ms"] = 5000
        p = os.path.join(d2, "b_badq.csv")
        synth.write_trace(p, rows, quality_id="q-low", **upd)
        mixed = [good[0], p, good[2], good[3], good[4], good[5]]
        res = self.gate(mixed)
        self.assertFalse(res["passed"])
        self.assertTrue(any("quality_id" in f for f in res["failures"]))
        # mismatched content hash only on one A
        rows, upd = synth.timing_rows(330, interval_us=100000, warmup_frames=5,
                                      frame0_id=1, seq=1, side="A",
                                      run_id="run-A-1-badc", source="synthetic")
        upd["warmup_ms"] = 5000
        p2 = os.path.join(d2, "a_badcontent.csv")
        synth.write_trace(p2, rows, content_sha256=synth.h64("other-content"), **upd)
        mixed2 = [p2, good[1], good[2], good[3], good[4], good[5]]
        res2 = self.gate(mixed2)
        self.assertFalse(res2["passed"])
        self.assertTrue(any("content_sha256" in f for f in res2["failures"]))

    def test_gate_rejects_weak_primary_improvement_and_errors(self):
        d2 = synth.make_tempdir(self)
        # B only 5% faster -> below 10% requirement
        paths = build_pairs(d2, a_interval=100.0, b_interval=95.0)
        res = self.gate(paths)
        self.assertFalse(res["passed"])
        self.assertTrue(any("primary improvement" in f for f in res["failures"]))
        # Mixed with regressing key metric (submit->render slower in B)
        d3 = synth.make_tempdir(self)
        paths2 = build_pairs(d3, b_render_off_us=9000)
        res2 = self.gate(paths2)
        self.assertFalse(res2["passed"])
        self.assertTrue(any("repeatable regression" in f and "submit_to_render_ms" in f
                            for f in res2["failures"]), res2["failures"])
        # Single-pair regression only (>3% once in 3) must warn, not fail
        d3b = synth.make_tempdir(self)
        paths2b = build_pairs(d3b)
        p_b2 = paths2b[3]
        a = gt.analyze_trace(paths2b[2])
        b = gt.analyze_trace(p_b2)
        b["distributions"]["submit_to_render_ms"]["p95"] = (
            a["distributions"]["submit_to_render_ms"]["p95"] * 1.08)
        pairs = [(gt.analyze_trace(paths2b[0]), gt.analyze_trace(paths2b[1])),
                 (a, b),
                 (gt.analyze_trace(paths2b[4]), gt.analyze_trace(paths2b[5]))]
        res2b = gt.evaluate_gate(pairs, require_board=False)
        self.assertTrue(res2b["passed"], res2b["failures"])
        self.assertTrue(any("single-pair regression" in w and "submit_to_render_ms" in w
                            for w in res2b["warnings"]), res2b["warnings"])
        # Error counter nonzero -> reject
        d4 = synth.make_tempdir(self)
        paths3 = build_pairs(d4, err_total=2)
        res3 = self.gate(paths3)
        self.assertFalse(res3["passed"])
        self.assertTrue(any("error_count" in f for f in res3["failures"]), res3["failures"])
        # Equal rounds -> primary improvement 0% rejects
        d5 = synth.make_tempdir(self)
        paths4 = build_pairs(d5, a_interval=100.0, b_interval=100.0)
        res4 = self.gate(paths4)
        self.assertFalse(res4["passed"])
        self.assertTrue(any("primary improvement" in f for f in res4["failures"]))
        # Repeatable segment regression (draw_us +5% in B over 2 pairs) rejects
        pairs_seg = []
        for i in range(3):
            a = gt.analyze_trace(paths[i * 2])
            b = gt.analyze_trace(paths[i * 2 + 1])
            if i < 2:
                old = b["distributions"]["segment_draw_us"]["p95"]
                b["distributions"]["segment_draw_us"]["p95"] = old * 1.05
            pairs_seg.append((a, b))
        res5 = gt.evaluate_gate(pairs_seg, require_board=False)
        self.assertFalse(res5["passed"])
        self.assertTrue(any("repeatable regression" in f and "segment_draw_us" in f
                            for f in res5["failures"]), res5["failures"])
        # Round-to-round primary fluctuation > primary improvement rejects
        pairs_noise = []
        for i in range(3):
            a = gt.analyze_trace(paths[i * 2])
            b = gt.analyze_trace(paths[i * 2 + 1])
            if i > 0:
                # widen A-side primary P95 spread to 15% of minimum
                a["distributions"]["frame_interval_ms"]["p95"] = 115.0 + i
            pairs_noise.append((a, b))
        res6 = gt.evaluate_gate(pairs_noise, require_board=False)
        self.assertFalse(res6["passed"])
        self.assertTrue(any("fluctuation" in f or "primary improvement" in f
                            for f in res6["failures"]), res6["failures"])

    def test_gate_rejects_smuggled_checksum_and_missing_evidence(self):
        paths = build_pairs(self.dir)
        # tamper with one trace after hashing -> analyze fails checksum
        p = paths[2]
        with open(p, encoding="utf-8") as fh:
            txt = fh.read()
        with open(p, "w", encoding="utf-8", newline="") as fh:
            fh.write(txt.replace("2000", "2001", 1))
        with self.assertRaises(gt.TraceError) as cm:
            self.gate(paths)
        self.assertIn("data_sha256 mismatch", str(cm.exception))
        # unknown key metric on one measured frame -> missing evidence fails gate
        d2 = synth.make_tempdir(self)
        good = build_pairs(synth.make_tempdir(self))
        base_b = build_round(d2, 2, "B", 90.0)

        def drop_draw(rows, meta):
            for r in rows:
                if r[1] == "200" and r[2] == "1":
                    r[COL["draw_us"]] = "?"
        p2 = rewrite_round(base_b, os.path.join(d2, "b_missing_seg.csv"), drop_draw)
        mixed = [good[0], p2, good[2], good[3], good[4], good[5]]
        res = self.gate(mixed)
        self.assertFalse(res["passed"])
        self.assertTrue(any("segment_total_us" in f and "missing evidence" in f
                            for f in res["failures"]), res["failures"])
        # missing warmup frames evidence (warmup longer than trace)
        d3 = synth.make_tempdir(self)
        rows3, upd3 = synth.timing_rows(80, interval_us=90000, warmup_frames=5,
                                        frame0_id=1, seq=2, side="B",
                                        run_id="run-B-2-nowarm", source="synthetic")
        upd3["warmup_ms"] = 5000
        p3 = os.path.join(d3, "b_nowarm.csv")
        synth.write_trace(p3, rows3, **upd3)
        mixed2 = [good[0], p3, good[2], good[3], good[4], good[5]]
        res2 = self.gate(mixed2)
        self.assertFalse(res2["passed"])
        self.assertTrue(any("warmup" in f or "duration" in f for f in res2["failures"]))
        # valid_bytes unknown on one frame -> missing evidence
        d4 = synth.make_tempdir(self)
        base_b4 = build_round(d4, 2, "B", 90.0)

        def drop_bytes(rows, meta):
            for r in rows:
                if r[1] == "200" and r[2] == "2":
                    r[COL["valid_bytes_total"]] = "?"
        p4 = rewrite_round(base_b4, os.path.join(d4, "b_nobytes.csv"), drop_bytes)
        mixed3 = [good[0], p4, good[2], good[3], good[4], good[5]]
        res3 = self.gate(mixed3)
        self.assertFalse(res3["passed"])
        self.assertTrue(any("valid_bytes" in f for f in res3["failures"]), res3["failures"])
        # warmup_ms below 1000 must fail the gate even if trace parses
        d5 = synth.make_tempdir(self)
        base_b5 = build_round(d5, 2, "B", 90.0)

        def shrink_warmup(rows, meta):
            meta["warmup_ms"] = "500"
        p5 = rewrite_round(base_b5, os.path.join(d5, "b_badwarm.csv"), shrink_warmup)
        mixed4 = [good[0], p5, good[2], good[3], good[4], good[5]]
        res4 = self.gate(mixed4)
        self.assertFalse(res4["passed"])
        self.assertTrue(any("warmup_ms" in f for f in res4["failures"]), res4["failures"])

    def test_crlf_unterminated_blank_and_header_rejected(self):
        rows, upd = valid_rows(6)
        p = os.path.join(self.dir, "good.csv")
        synth.write_trace(p, rows, **upd)
        with open(p, encoding="utf-8") as fh:
            text = fh.read()
        p2 = os.path.join(self.dir, "crlf.csv")
        with open(p2, "w", encoding="utf-8", newline="") as fh:
            fh.write(text.replace("\n", "\r\n"))
        with self.assertRaises(gt.TraceError) as cm:
            gt.analyze_trace(p2)
        self.assertIn("CR", str(cm.exception))
        p3 = os.path.join(self.dir, "notrail.csv")
        with open(p3, "w", encoding="utf-8", newline="") as fh:
            fh.write(text[:-1])
        with self.assertRaises(gt.TraceError):
            gt.analyze_trace(p3)
        p4 = os.path.join(self.dir, "blank.csv")
        with open(p4, "w", encoding="utf-8", newline="") as fh:
            fh.write(text + "\n")
        with self.assertRaises(gt.TraceError):
            gt.analyze_trace(p4)
        p5 = os.path.join(self.dir, "csvfile.csv")
        with open(p5, "w", encoding="utf-8", newline="") as fh:
            fh.write("epoch,frame_id\n0,1\n")
        with self.assertRaises(gt.TraceError):
            gt.analyze_trace(p5)
        p6 = os.path.join(self.dir, "empty.csv")
        with open(p6, "w", encoding="utf-8", newline="") as fh:
            fh.write("")
        with self.assertRaises(gt.TraceError):
            gt.analyze_trace(p6)

    def test_cli_analyze_and_gate_exit_codes(self):
        paths = build_pairs(self.dir)
        script = os.path.join(ROOT, "graphics_trace.py")
        r = subprocess.run([sys.executable, "-X", "utf8", script, "analyze", paths[0]],
                           capture_output=True, text=True, encoding="utf-8")
        self.assertEqual(r.returncode, 0, r.stderr)
        arr = json.loads(r.stdout)
        self.assertEqual(len(arr), 1)
        # 5 s warmup at 100 ms/frame: frames completed <= 5 s and the first frame
        # whose interval starts at/before 5 s are excluded (51 here)
        self.assertEqual(arr[0]["warmup_frames_excluded"], 51)
        expected_frames = max(gate_frames(100.0), gate_frames(90.0))
        self.assertEqual(arr[0]["frames_measured"], expected_frames - 51)
        self.assertEqual(arr[0]["warmup_frames_excluded"], 51)
        self.assertEqual(arr[0]["source"], "synthetic")
        self.assertEqual(arr[0]["duplicate_scans_excluded"], 0)
        self.assertEqual(arr[0]["time_semantics"], "dispatch_then_render")
        self.assertAlmostEqual(arr[0]["duration_seconds_known"],
                               (expected_frames - 51) * 0.1, places=6)
        # gate with synthetic evidence must fail without --allow-non-board
        r2 = subprocess.run([sys.executable, "-X", "utf8", script, "gate"] + paths,
                            capture_output=True, text=True, encoding="utf-8")
        self.assertEqual(r2.returncode, 1)
        res2 = json.loads(r2.stdout)
        self.assertFalse(res2["passed"])
        # with --allow-non-board the same synthetic evidence passes
        r3 = subprocess.run([sys.executable, "-X", "utf8", script, "gate",
                             "--allow-non-board"] + paths,
                            capture_output=True, text=True, encoding="utf-8")
        self.assertEqual(r3.returncode, 0, r3.stderr)
        self.assertTrue(json.loads(r3.stdout)["passed"])
        # malformed trace exits 1 with JSON error on stderr
        bad = os.path.join(self.dir, "bad.csv")
        with open(bad, "w", encoding="utf-8", newline="") as fh:
            fh.write("#meta format=nope\n")
        r4 = subprocess.run([sys.executable, "-X", "utf8", script, "analyze", bad],
                            capture_output=True, text=True, encoding="utf-8")
        self.assertEqual(r4.returncode, 1)
        self.assertIn("error", json.loads(r4.stderr))

    def test_time_semantics_both_modes_and_gate_semantics_mix(self):
        # render_then_submit: render_done (CPU draw) < submit_done (display submit) < first scan
        rows, upd = synth.timing_rows(
            8, warmup_frames=2, interval_us=20000,
            render_off_us=2000, submit_off_us=4000,
            time_semantics="render_then_submit")
        p = os.path.join(self.dir, "rts.csv")
        synth.write_trace(p, rows, **upd)
        a = gt.analyze_trace(p)
        self.assertEqual(a["time_semantics"], "render_then_submit")
        self.assertEqual(a["distributions"]["render_to_submit_ms"]["p95"], 2.0)
        self.assertIsNone(a["distributions"]["submit_to_render_ms"]["p95"])
        # render at 2ms, first scan at 10ms -> independent first-scan latency 8ms
        self.assertEqual(a["distributions"]["first_scan_latency_ms"]["p95"], 8.0)
        self.assertEqual(a["distributions"]["scan_residual_ms"]["p95"], 10.0)
        # same rendered order but declared dispatch_then_render -> rejected
        p2 = os.path.join(self.dir, "wrong_sem.csv")
        upd2 = dict(upd)
        upd2["time_semantics"] = "dispatch_then_render"
        rows_bad = [list(r) for r in rows]
        for r in rows_bad:
            if r[COL["submit_done_t_ms"]] != "?":
                ren = int(round(float(r[COL["render_done_t_ms"]]) * 1000))
                r[COL["submit_done_t_ms"]] = synth.fmt_ms(ren + 1000)
        synth.write_trace(p2, rows_bad, **upd2)
        with self.assertRaises(gt.TraceError):
            gt.analyze_trace(p2)
        # dispatch_then_render rows under render_then_submit semantic -> rejected
        rows3, upd3 = synth.timing_rows(6, warmup_frames=1)
        upd3["time_semantics"] = "render_then_submit"
        p3 = os.path.join(self.dir, "dtr_as_rts.csv")
        synth.write_trace(p3, rows3, **upd3)
        with self.assertRaises(gt.TraceError):
            gt.analyze_trace(p3)
        # gate rejects mixing semantics across runs
        d_rts = synth.make_tempdir(self)
        rts_paths = build_pairs(d_rts, time_semantics="render_then_submit")
        good_rts = self.gate(rts_paths)
        self.assertTrue(good_rts["passed"], good_rts["failures"])
        self.assertEqual(good_rts["time_semantics"], "render_then_submit")
        self.assertIn("render_to_submit_ms", good_rts["thresholds"]["key_metrics"])
        self.assertNotIn("submit_to_render_ms", good_rts["thresholds"]["key_metrics"])
        d_mix = synth.make_tempdir(self)
        mix = build_pairs(d_mix, time_semantics="dispatch_then_render")
        mixed = [mix[0], rts_paths[1], mix[2], rts_paths[3], mix[4], rts_paths[5]]
        res_mix = self.gate(mixed)
        self.assertFalse(res_mix["passed"])
        self.assertTrue(any("time_semantics" in f or "sequence_sha256" in f
                            for f in res_mix["failures"]), res_mix["failures"])

    def test_first_scan_must_equal_first_scan_completion(self):
        # scans complete at 10ms/20ms but first_scan_done claims 10.5ms -> reject
        base = os.path.join(self.dir, "base.csv")
        build_round(self.dir, 1, "A", 100.0)
        rows, upd = synth.timing_rows(380, interval_us=100000, warmup_frames=5,
                                      frame0_id=1, seq=1, side="A",
                                      run_id="run-A-1", source="synthetic")
        upd["warmup_ms"] = 5000
        bad = [list(r) for r in rows]
        for r in bad:
            if r[COL["first_scan_done_t_ms"]] != "?":
                r[COL["first_scan_done_t_ms"]] = synth.fmt_ms(
                    int(round(float(r[COL["first_scan_done_t_ms"]]) * 1000)) + 500)
        p = os.path.join(self.dir, "invented_first_scan.csv")
        synth.write_trace(p, bad, **upd)
        with self.assertRaises(gt.TraceError) as cm:
            gt.analyze_trace(p)
        self.assertIn("must equal the frame's first scan", str(cm.exception))

    def test_busy_over_window_limit_and_segment_advisory(self):
        # total segments 8000us/frame incl 4000us wait, actual CPU busy 7000us:
        # segments are wall-clock and wait may sleep, so accept with advisory warning
        segs = [
            {"draw_us": 800, "transfer_us": 300, "cache_us": 200,
             "queue_us": 300, "wait_us": 2000, "retire_us": 400},
            {"draw_us": 800, "transfer_us": 300, "cache_us": 200,
             "queue_us": 300, "wait_us": 2000, "retire_us": 400},
        ]
        # 25ms vs 20ms frames; 8ms segments incl 4ms wait, 7ms busy -> advisory only
        d_ok = synth.make_tempdir(self)
        ok_paths = build_pairs(d_ok, a_interval=25.0, b_interval=20.0,
                               time_semantics="dispatch_then_render",
                               segs=segs, a_cpu_step=7000, b_cpu_step=7000)
        res_ok = self.gate(ok_paths)
        self.assertTrue(res_ok["passed"], res_ok["failures"])
        self.assertTrue(any("advisory" in w or "wall-clock" in w for w in res_ok["warnings"]),
                        res_ok["warnings"])
        # physical limit is busy <= window (not segments <= busy)
        a_ok = gt.analyze_trace(ok_paths[0])
        self.assertEqual(a_ok["busy_check"]["frames_seg_over_cpu_advisory"],
                         a_ok["frames_measured"])
        self.assertEqual(a_ok["busy_check"]["frames_busy_over_window"], 0)
        # 30ms busy inside 25ms window -> physical violation, reject
        d_bad = synth.make_tempdir(self)
        bad_paths = build_pairs(d_bad, a_interval=25.0, b_interval=20.0,
                                segs=segs, a_cpu_step=30000, b_cpu_step=30000)
        res_bad = self.gate(bad_paths)
        self.assertFalse(res_bad["passed"])
        self.assertTrue(any("CPU busy exceeds same-frame window" in f
                            for f in res_bad["failures"]), res_bad["failures"])
        # exactly window + 1us tolerated, window + 2us rejected (1us quantization allowance)
        for extra_us, expected in ((1, True), (2, False)):
            d_q = synth.make_tempdir(self)
            # A window 25ms=25000us, B window 20ms=20000us; 1MHz so cycles==us
            qp = build_pairs(d_q, a_interval=25.0, b_interval=20.0, segs=segs,
                             a_cpu_step=25000 + extra_us, b_cpu_step=20000 + extra_us)
            rq = self.gate(qp)
            self.assertEqual(rq["passed"], expected, rq["failures"])

    def test_regression_formula_and_two_pairs_10000_to_10305_rejected(self):
        # (B-A)/A: 10000 -> 10305 is +3.05% > 3%, NOT 2.96% (which would use /B)
        self.assertEqual(gt._regression_pct(10000.0, 10305.0), 3.05)
        self.assertEqual(gt._improvement_pct(10000.0, 10305.0), -3.05)
        # A=0,B>0 must be a finite huge regression (no inf/NaN in JSON)
        self.assertEqual(gt._regression_pct(0.0, 5.0), 1000000.0)
        self.assertEqual(gt._improvement_pct(0.0, 5.0), -1000000.0)
        self.assertEqual(gt._regression_pct(0.0, 0.0), 0.0)
        import math
        for v in (gt._regression_pct(0.0, 5.0), gt._improvement_pct(0.0, 5.0)):
            self.assertTrue(math.isfinite(v))
        d = synth.make_tempdir(self)
        paths = build_pairs(d)
        traces = [gt.analyze_trace(p) for p in paths]
        pairs = [(traces[i], traces[i + 1]) for i in range(0, 6, 2)]
        # No regression -> passes
        base = gt.evaluate_gate(pairs, require_board=False)
        self.assertTrue(base["passed"], base["failures"])
        json.dumps(base, allow_nan=False)
        # Two pairs regress a key metric 10000 -> 10305; one pair unchanged
        for i in (0, 1):
            a, b = pairs[i]
            a["distributions"]["segment_total_us"]["p95"] = 10000.0
            b["distributions"]["segment_total_us"]["p95"] = 10305.0
        res = gt.evaluate_gate(pairs, require_board=False)
        self.assertFalse(res["passed"])
        self.assertTrue(any("repeatable regression" in f and "segment_total_us" in f
                            for f in res["failures"]), res["failures"])
        json.dumps(res, allow_nan=False)

    def test_sequence_coverage_equal_and_missing_frames_rejected(self):
        d = synth.make_tempdir(self)
        paths = build_pairs(d)
        res = self.gate(paths)
        self.assertTrue(res["passed"], res["failures"])
        seqs = {gt.analyze_trace(p)["sequence_sha256"] for p in paths}
        self.assertEqual(len(seqs), 1)
        # B with 2 fewer frames (shorter task coverage) must be rejected
        d2 = synth.make_tempdir(self)
        fewer = build_pairs(d2, a_frames=410, b_frames=408)
        res2 = self.gate(fewer)
        self.assertFalse(res2["passed"])
        self.assertTrue(any("sequence_sha256" in f or "frames_total_unique" in f
                            for f in res2["failures"]), res2["failures"])
        # B with 2 extra frames must be rejected too
        d3 = synth.make_tempdir(self)
        extra = build_pairs(d3, a_frames=410, b_frames=412)
        res3 = self.gate(extra)
        self.assertFalse(res3["passed"])
        self.assertTrue(any("sequence_sha256" in f or "frames_total_unique" in f
                            for f in res3["failures"]), res3["failures"])
        # different warmup count changes full raw sequence -> rejected (documented)
        d4 = synth.make_tempdir(self)
        base_paths = build_pairs(d4)
        warm_src = build_round(synth.make_tempdir(self), 2, "B", 90.0, frames=454)
        # rebuild B with only 4 warmup frames (shorter sequence) by rewriting one trace
        p_b = base_paths[1]
        with open(p_b, encoding="utf-8") as fh:
            lines = fh.read().splitlines()
        data = [l for l in lines if l and not l.startswith("#")]
        keep = data[:1] + data[1:1 + 2 * (454 - 4)]
        # keep header + rows; update data_sha256 via synth helper route
        meta = {}
        for l in lines:
            if l.startswith("#meta "):
                k, v = l[6:].split("=", 1)
                meta[k] = v
        rows = [l.split(",") for l in keep[1:]]
        meta.pop("data_sha256", None)
        synth.write_trace(p_b, rows, **meta)
        res4 = self.gate(base_paths)
        self.assertFalse(res4["passed"])
        self.assertTrue(any("sequence_sha256" in f or "frames_total_unique" in f
                            for f in res4["failures"]), res4["failures"])

    def test_primary_improvement_must_strictly_exceed_measured_fluctuation(self):
        d = synth.make_tempdir(self)
        paths = build_pairs(d)
        traces = [gt.analyze_trace(p) for p in paths]
        pairs = [(traces[i], traces[i + 1]) for i in range(0, 6, 2)]
        # A primary P95: 100, 110, 100 -> measured fluctuation 10% (110 vs 100)
        # pair 1: A=100, B=90 -> improvement exactly 10% == fluctuation -> reject
        pairs[0][0]["distributions"]["frame_interval_ms"]["p95"] = 100.0
        pairs[0][1]["distributions"]["frame_interval_ms"]["p95"] = 90.0
        pairs[1][0]["distributions"]["frame_interval_ms"]["p95"] = 110.0
        pairs[1][1]["distributions"]["frame_interval_ms"]["p95"] = 88.0
        pairs[2][0]["distributions"]["frame_interval_ms"]["p95"] = 100.0
        pairs[2][1]["distributions"]["frame_interval_ms"]["p95"] = 85.0
        res = gt.evaluate_gate(pairs, require_board=False)
        self.assertFalse(res["passed"])
        self.assertTrue(any("strictly" in f or "exceed required" in f or "primary improvement" in f
                            for f in res["failures"]), res["failures"])
        self.assertAlmostEqual(res["thresholds"]["observed_primary_fluctuation_pct"], 10.0)
        json.dumps(res, allow_nan=False)
        # 10.1% improvement strictly above 10% fluctuation passes that pair check
        pairs[0][1]["distributions"]["frame_interval_ms"]["p95"] = 89.9
        res2 = gt.evaluate_gate(pairs, require_board=False)
        self.assertTrue(res2["passed"], res2["failures"])

    def test_busy_10000_to_10305_cycles_two_pairs_rejected(self):
        # Direct fixture: A busy 10000 cycles, B busy 10305 cycles at 1MHz
        # => +3.05% using (B-A)/A, not 2.96% (which would divide by B).
        d = synth.make_tempdir(self)
        shared = max(gate_frames(25.0), gate_frames(20.0))
        specs = [(25.0, 10000), (20.0, 10305),
                 (25.0, 10000), (20.0, 10305),
                 (25.0, 10000), (20.0, 10000)]
        paths = []
        for i, (iv, cyc) in enumerate(specs, start=1):
            side = "A" if i % 2 == 1 else "B"
            paths.append(build_round(d, i, side, iv, frames=shared,
                                     time_semantics="dispatch_then_render",
                                     cpu_step=cyc))
        res = self.gate(paths)
        self.assertFalse(res["passed"])
        self.assertTrue(any("cpu_busy_ms" in f and "repeatable regression" in f
                            for f in res["failures"]), res["failures"])
        regs = [r["key_regressions"]["cpu_busy_ms"] for r in res["rounds"]]
        self.assertAlmostEqual(regs[0], 3.05, places=3)
        self.assertAlmostEqual(regs[1], 3.05, places=3)
        self.assertAlmostEqual(regs[2], 0.0, places=3)
        # Primary improvement (25ms -> 20ms = 20%) itself is fine per round
        for r in res["rounds"]:
            self.assertAlmostEqual(r["primary_improvement_pct"], 20.0, places=3)

    # @@TESTS@@
