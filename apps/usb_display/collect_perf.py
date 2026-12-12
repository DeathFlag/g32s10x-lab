"""Collect G32 usb_display perf snapshots without resetting the board.

python collect_perf.py --port COM17 --seconds 120 --out logs/mjpeg-q95
python collect_perf.py --input logs/mjpeg-q95.jsonl
Requires pyserial only when connecting to a port.
"""
import argparse
import csv
from datetime import datetime, timezone
import json
from pathlib import Path
import re
import time

ANSI = re.compile(r'\x1b\[[0-?]*[ -/]*[@-~]')
STAGES = ('rx_wait', 'copy', 'assembly', 'decode', 'osd', 'submit', 'present')
OPTIONAL_STAGES = ('media_queue', 'pan_to_submit')


def parse_line(line):
    text = ANSI.sub('', line.decode('utf-8', 'replace'))
    if 'PERF {' not in text:
        return None
    result = json.loads(text.split('PERF ', 1)[1])
    if result.get('schema') != 1:
        raise ValueError('unsupported PERF schema')
    for field in ('session', 'seq', 'at_us', 'window_us', 'age_us', 'counters', 'timing_window_us'):
        if field not in result:
            raise ValueError('missing field: ' + field)
    return result


def flatten(sample):
    row = {k: v for k, v in sample.items() if not isinstance(v, dict)}
    if not sample.get('cpu_valid'):
        row['v1_busy_x10'] = None
    if not sample.get('rates_valid'):
        row['submit_fps_x10'] = row['payload_bytes_s'] = None
    if not sample.get('heap_valid'):
        for name in ('heap_capacity', 'heap_free', 'heap_min_sampled', 'heap_reusable', 'heap_uncommitted'):
            row[name] = None
    for name, value in sample['counters'].items():
        row['total_' + name] = value
    for name in STAGES + OPTIONAL_STAGES:
        count, total, maximum = sample['timing_window_us'].get(name, (0, 0, 0))
        row[name + '_count'] = count
        row[name + '_avg_us'] = total / count if count else None
        row[name + '_max_us'] = maximum if count else None
    return row


def summarize(samples):
    # Never subtract across reboot/restart or across invalid/stopped snapshots.
    groups = []
    for s in samples:
        if not s.get('running') or not s.get('rates_valid'):
            continue
        if groups and s['session'] == groups[-1][-1]['session'] and s['at_us'] > groups[-1][-1]['at_us'] and s['seq'] > groups[-1][-1]['seq']:
            groups[-1].append(s)
        elif groups and s['session'] == groups[-1][-1]['session'] and s['at_us'] == groups[-1][-1]['at_us']:
            continue
        else:
            groups.append([s])
    result = []
    for g in groups:
        first, last = g[0], g[-1]
        elapsed = last['at_us'] - first['at_us']
        if elapsed <= 0:
            continue
        delta = {k: last['counters'][k] - first['counters'][k] for k in first['counters']}
        if any(v < 0 for v in delta.values()):
            raise ValueError('counter decreased within a session')
        # Only windows after the baseline belong to the elapsed interval.
        windows = g[1:]
        cpu = [s for s in windows if s.get('cpu_valid')]
        cpu_us = sum(s['window_us'] for s in cpu)
        coverage_us = sum(s['window_us'] for s in windows)
        result.append({
            'session': first['session'], 'samples': len(g), 'duration_s': elapsed / 1e6,
            'submitted_fps': delta['submitted'] * 1e6 / elapsed,
            'payload_MB_s': delta['payload_bytes'] / elapsed,
            'v1_busy_pct_observed': (sum(s['v1_busy_x10'] * s['window_us'] for s in cpu) / cpu_us / 10) if cpu_us else None,
            'window_coverage_pct': min(100, coverage_us / elapsed * 100),
            'cpu_coverage_pct': min(100, cpu_us / elapsed * 100),
            'missed_sequences': sum(max(0, b['seq'] - a['seq'] - 1) for a, b in zip(g, g[1:])),
            'heap_free_min_observed': min((s['heap_free'] for s in g if s.get('heap_valid')), default=None),
            'max_sample_cost_us': max(s.get('sample_cost_us', 0) for s in g),
            'counter_deltas': delta,
        })
    return result


def collect(args):
    import serial
    prefix = Path(args.out)
    prefix.parent.mkdir(parents=True, exist_ok=True)
    samples = []
    malformed = 0
    duplicate = 0
    # Set control lines before opening. Some adapters may still glitch at open;
    # no bootloader, erase, restart or USB display control commands are sent.
    port = serial.Serial(port=None, baudrate=args.baud, timeout=0.1, write_timeout=1)
    port.dtr = False
    port.rts = False
    port.port = args.port
    start = time.monotonic()
    next_query = start
    pending = b''
    with open(str(prefix) + '.serial.log', 'xb') as raw, \
         open(str(prefix) + '.jsonl', 'x', encoding='utf-8') as log, \
         open(str(prefix) + '.csv', 'x', newline='', encoding='utf-8-sig') as table:
        writer = None
        port.open()
        try:
            while time.monotonic() - start < args.seconds:
                now = time.monotonic()
                if now >= next_query:
                    port.write(b'usb_display perf\r\n')
                    next_query = now + args.interval
                data = port.read(4096)
                if not data:
                    continue
                raw.write(data)
                pending += data
                while b'\n' in pending:
                    line, pending = pending.split(b'\n', 1)
                    try:
                        sample = parse_line(line)
                    except (ValueError, KeyError, TypeError):
                        malformed += 1
                        continue
                    if sample is None:
                        continue
                    if samples and (sample['session'], sample['seq'], sample['at_us']) == (samples[-1]['session'], samples[-1]['seq'], samples[-1]['at_us']):
                        duplicate += 1
                        continue
                    sample['host_utc'] = datetime.now(timezone.utc).isoformat()
                    sample['host_elapsed_s'] = time.monotonic() - start
                    sample['label'] = args.label
                    row = flatten(sample)
                    if writer is None:
                        writer = csv.DictWriter(table, fieldnames=list(row))
                        writer.writeheader()
                    writer.writerow(row)
                    log.write(json.dumps(sample, ensure_ascii=False) + '\n')
                    log.flush()
                    table.flush()
                    samples.append(sample)
                    print(f"seq={sample['seq']} submit={sample.get('submit_fps_x10', 0) / 10:.1f}/s age={sample['age_us'] / 1000:.0f}ms")
                if len(pending) > 65536:
                    malformed += 1
                    pending = b''
        except KeyboardInterrupt:
            pass
        finally:
            port.close()
    report = {'samples': len(samples), 'malformed_perf_lines': malformed,
              'duplicate_snapshots_skipped': duplicate, 'segments': summarize(samples)}
    Path(str(prefix) + '.summary.json').write_text(json.dumps(report, ensure_ascii=False, indent=2), encoding='utf-8')
    print(json.dumps(report, ensure_ascii=False, indent=2))
    if not samples:
        raise SystemExit('No PERF snapshots received. Check firmware/port; raw serial log was preserved.')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--port')
    parser.add_argument('--baud', type=int, default=115200)
    parser.add_argument('--seconds', type=float, default=120)
    parser.add_argument('--interval', type=float, default=1.0)
    parser.add_argument('--out', default='logs/perf-' + datetime.now().strftime('%Y%m%d-%H%M%S'))
    parser.add_argument('--label', default='unspecified')
    parser.add_argument('--input', type=Path, help='Analyze an existing JSONL; no serial access')
    args = parser.parse_args()
    if args.input:
        samples = [json.loads(line) for line in args.input.read_text(encoding='utf-8').splitlines() if line.strip()]
        print(json.dumps(summarize(samples), ensure_ascii=False, indent=2))
    elif not args.port or args.interval < 0.5 or args.seconds <= 0:
        parser.error('--port is required; --interval >= 0.5; --seconds > 0')
    else:
        collect(args)


if __name__ == '__main__':
    main()
