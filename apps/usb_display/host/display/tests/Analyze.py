"""Continuous evidence gate. Only consumes saved artifacts, never opens a device."""
from collections import defaultdict
from pathlib import Path, PureWindowsPath
import json
import re
import sys

AUDIO = 'usb_B xruns read_errors fifo_overflow dropped gaps'.split()
VIDEO = 'usb_bytes present_requests submitted'.split()
BOARD = 'configured suspended generation active stream'.split() + AUDIO
PERF = 'schema running session seq at_us window_us age_us'.split()
TRACE = 'Offset End Seen BeginTick EndTick Ignored'.split()
NAMES = ('HubDisplay', 'HubMusic')


def number(n):
    return type(n) is int and n >= 0


def trace_lines(block):
    if block and not block.endswith(b'\n'):
        raise ValueError('partial trace consumed')
    for line in block.split(b'\n')[:-1]:
        parts = line.rstrip(b'\r').split(b',')
        if len(parts) < 2 or not parts[0].isdigit():
            raise ValueError('malformed trace')
        yield int(parts[0]), parts


def evaluate(meta, initial, rows, data):
    source = meta.get('source')
    expected = meta['expected']
    if source not in ('SIMULATED', 'HubDisplay') or set(expected) != set(NAMES):
        raise ValueError('dedicated source/identity missing')
    if not re.fullmatch('[a-f0-9]{32}', meta['run']) or meta['firmware'] not in ('2.25.0-hslo', '2.25.0-fs'):
        raise ValueError('run/firmware missing')
    for name, p in expected.items():
        path = PureWindowsPath(p['Path'])
        if not (path.is_absolute() and path.name.lower() == name.lower()+'.exe'
                and re.fullmatch('[0-9a-fA-F]{64}', p['Hash'])
                and all(number(p[k]) and p[k] for k in ('Id', 'Start'))):
            raise ValueError(name+' invalid preflight')
    if expected[NAMES[0]]['Id'] == expected[NAMES[1]]['Id']:
        raise ValueError('duplicate PID')
    static = [tuple(map(int, s.split('-'))) for s in meta['static']]
    if any(not 0 <= a < b for a, b in static):
        raise ValueError('invalid static marker')
    samples, windows, totals = [], defaultdict(list), defaultdict(lambda: defaultdict(int))
    peaks = defaultdict(int)
    steady = [r['tick'] for r in rows if r['kind'] == 'steady']
    start, end = (steady[0], steady[-1]) if steady else (0, 0)
    span = end - start
    pid = expected['HubDisplay']['Id']
    base = offset = initial['Offset']
    last_read = last_beat = initial['BeginTick']
    last_trace = last_read
    last_sender = None
    previous = None
    first = None
    bucket = 0
    dynamic = 0
    resumed = False
    frozen_since = {}

    def check(condition, reason, left=None):
        if condition:
            return
        record['reasons'].append(reason)
        a = prev_tick if left is None else left
        periods = windows[reason]
        if periods and periods[-1][1] == a:
            periods[-1][1] = tick
        else:
            periods.append([a, tick])

    def peak(name, ms):
        peaks[name] = max(ms, peaks[name])

    def require_fields(obj, fields, label):
        valid = True
        for key in fields:
            ok = number(obj.get(key))
            check(ok, 'invalid '+label+'.'+key)
            valid &= ok
        return valid

    for i, r in enumerate([None] + rows, -1):
        trace = initial if r is None else r.get('trace') or {}
        phase = 'preflight' if r is None else r['kind']
        tick = initial['EndTick'] if r is None else r['tick']
        prev_tick = samples[-1]['tick'] if samples else initial['BeginTick']
        dt = tick - prev_tick
        record = dict(index=i, tick=tick, phase=phase, reasons=[], beats=[], pid=pid)
        samples.append(record)
        if r is None:
            check(initial.get('Active') is True, 'preflight heartbeat')
            check([q['kind'] for q in rows] == ['no-tone','before-tone','warm'] +
                  ['steady']*len(steady) + ['stop','drain','tail'], 'phase order')
            check(span >= 1_800_000, 'short steady')
        else:
            check(number(tick) and number(r.get('endTick')) and tick <= r['endTick'], 'host clock')
            check(r.get('run') == meta['run'] and r.get('index') == i, 'run splice')
            check(r.get('reasons') == [], 'recorder rejection')
            if i:
                peak('sample_ms', dt)
                check(0 < dt <= 7500 and rows[i-1]['endTick'] <= tick, 'sampling interrupted')
            for name, known in expected.items():
                found = [p for p in r.get('stats', []) if p.get('ProcessName') == name]
                check(len(found) == 1, name+' count')
                if len(found) == 1:
                    for k in ('Id','Start','Path','Hash'):
                        check(found[0].get(k) == known[k], name+' '+k)
            check(len(r.get('stats', [])) == 2, 'process count')
            for key in ('boardPnP','hidResult','pathResult'):
                check(number(r.get(key)) and r[key] == 0, key)
            check(r.get('hid') == 'MI_04 feature=4,1', 'HID feature')
            paths = r.get('paths', [])
            check(isinstance(paths, list) and
                  re.findall(r'\bhubPaths=(\d+)\b', '\n'.join(paths)) == ['1'], 'display path')
        if require_fields(trace, TRACE, 'trace'):
            a, z = trace['Offset'], trace['End']
            now = trace['EndTick']
            skip = trace['Ignored']
            record.update(offset=[a, z], read=[trace['BeginTick'], now], file=trace.get('Identity'))
            check(trace.get('Identity') and trace['Identity'] == initial['Identity'], 'trace replaced')
            check(offset == a and base <= a <= z <= base+len(data) and
                  z <= trace['Seen'] and skip <= z-a, 'trace offset')
            check(trace['BeginTick'] == last_read and now >= last_read, 'trace interval')
            if r is not None:
                check(tick <= now <= r['endTick'] and not skip, 'trace read clock')
            try:
                for t, fields in trace_lines(data[a-base+skip:z-base]):
                    check(last_trace <= t <= now, 'old or future trace')
                    last_trace = t
                    if fields[1] == b'heartbeat':
                        check(len(fields) == 3 and fields[2] == str(pid).encode(), 'heartbeat PID')
                        gap = t-last_beat
                        record['beats'].append([t, fields[2].decode('ascii'), gap])
                        check(0 < gap <= 3000, 'heartbeat gap', last_beat)
                        peak('heartbeat_ms', gap)
                        last_beat = t
                    elif fields[1] == b'sample':
                        # Production CSV fields: completed video bytes, page, desktop sequence.
                        if len(fields) != 23:
                            raise ValueError('sender columns')
                        last_sender = (t, int(fields[6]), int(fields[13]), int(fields[18]))
            except (IndexError, ValueError) as exc:
                check(False, 'trace format '+str(exc))
            peak('heartbeat_ms', now-last_beat)
            check(0 <= now-last_beat <= 3000, 'heartbeat stale', last_beat)
            if r is None or now-last_read > 3000:
                check(bool(record['beats']), 'heartbeat absent')
            last_read, offset = now, z
        if r is None:
            continue
        b, p = r.get('board') or {}, r.get('perf') or {}
        c = p.get('counters') or {}
        check(b.get('theme_version') == meta['firmware'], 'firmware identity')
        valid = require_fields(b, BOARD, 'board')
        valid &= require_fields(p, PERF, 'perf')
        valid &= require_fields(c, VIDEO, 'counters')
        if not valid:
            previous = None
            continue
        check(b['configured'] == 1 and not b['suspended'] and b['active'] in (0,1)
              and b['stream'] in (0,1), 'board unavailable')
        check(p['schema'] == 1 and p['running'] == 1 and p['session'] > 0 and
              p['seq'] > 0 and p['at_us'] > 0, 'PERF unavailable')
        check(750000 <= p['window_us'] <= 1250000 and p['age_us'] <= 1500000, 'PERF age/window')
        if first is None:
            first = (b['generation'], p['session'], tick, p['at_us'], p['seq'])
        check(first[0] == b['generation'], 'generation reset')
        check(first[1] == p['session'], 'session reset')
        check(abs((p['at_us']-first[3])/1000-(tick-first[2])) <= 2500, 'board time drift')
        check(abs((p['seq']-first[4])*1000-(tick-first[2])) <= 2500, 'bucket drift')
        scene = 'music' if b['active'] else 'static' if phase == 'steady' and any(
            a <= tick-start < z for a,z in static) else 'dynamic'
        check(scene == r.get('scene'), 'scene marker')
        record.update(scene=scene, sender=last_sender)
        if phase == 'steady':
            check(b['stream'] == 1, 'audio stream')
            check(last_sender and 0 <= tick-last_sender[0]+(r['endTick']-tick) <= 3000, 'sender sample stale')
            if last_sender:
                check(last_sender[2] in (0,1), 'sender page')
        if phase in ('no-tone','before-tone','tail'):
            check(b['stream'] == 0, 'quiet stream')
        if not previous:
            bucket = tick
        else:
            old, op, oc, prior, prior_scene, sender = previous
            d = {k:b[k]-old[k] for k in AUDIO}
            d.update({k:c[k]-oc[k] for k in VIDEO})
            d.update({k:p[k]-op[k] for k in ('seq','at_us')})
            record['delta'] = d
            segment = 'warm-up' if phase == 'steady' and prior == 'warm' else phase
            for k,n in d.items():
                totals[segment][k] += n
                check(n >= 0, k+' rollback')
                if n:
                    frozen_since[k] = tick
                else:
                    peak(k+'_flat_ms', tick-frozen_since.setdefault(k,prev_tick))
            # A short reread is legitimate only for exactly the same PERF bucket.
            if not d['seq'] or not d['at_us']:
                check(not d['seq'] and not d['at_us'] and c == oc and tick-bucket <= 1250, 'stale PERF')
                if tick-bucket > 1250 or d['seq'] or d['at_us']:
                    check(d['seq'] > 0, 'seq frozen')
                    check(d['at_us'] > 0, 'at_us frozen')
            else:
                bucket = tick
            check(abs(d['at_us']/1000-dt) <= 2500 and abs(d['seq']*1000-dt) <= 2500, 'PERF pace')
            if phase in ('before-tone','tail'):
                check(d['usb_B'] == 0, 'quiet bytes')
            if phase == 'steady':
                check(d['usb_B'] > 0, 'audio frozen')
                if prior == 'steady':
                    for k in AUDIO[1:]:
                        check(d[k] == 0, 'steady '+k)
                    if scene == 'dynamic' and prior_scene == 'dynamic' and (d['seq'] > 0 or tick-bucket > 1250):
                        dynamic += 1
                        for k in VIDEO:
                            check(d[k] > 0, k+' frozen')
                        check(sender and last_sender and last_sender[3] > sender[3], 'desktop frozen')
                        check(sender and last_sender and last_sender[1] > sender[1], 'USB writes frozen')
                        if resumed:
                            check(d['submitted'] > 0, 'no dynamic recovery')
                        resumed = False
                    if scene != 'dynamic':
                        resumed = True
                    if scene == prior_scene == 'music' and last_sender:
                        check(last_sender[2] == 1, 'music page unconfirmed')
        previous = b,p,c,phase,scene,last_sender
    check(dynamic > 0, 'no dynamic interval')
    check(not resumed, 'recovery unverified')
    check(offset == base+len(data), 'unconsumed trace')
    def layer(*keys):
        if any(key in windows for key in keys):
            return 'FAIL'
        return 'INCOMPLETE' if windows else 'PASS'
    layers = dict(path=layer('display path','pathResult'),
                  desktop=layer('desktop frozen','sender sample stale'),
                  usbWrites=layer('USB writes frozen','sender sample stale'),
                  boardSubmit=layer('submitted frozen','submitted rollback','no dynamic recovery'),
                  optical='UNTESTED')
    return dict(source=source, layers=layers, verdict='FAIL' if windows else 'PASS', steadyPoints=len(steady),
                duration_ms=span, windows=dict(windows), longest=dict(peaks), totals=dict(totals),
                dynamicIntervals=dynamic, optical='UNTESTED', samples=samples)

def run(folder):
    def load(name):
        return (folder/name).read_text(encoding='utf-8-sig')
    try:
        meta = json.loads(load('run.json'))
        initial = json.loads(load('trace-check.json'))
        rows = [json.loads(line) for line in load('samples.jsonl').splitlines()]
        result = evaluate(meta, initial, rows, (folder/'display.csv').read_bytes())
        if meta['source'] == 'HubDisplay':
            before = (folder/'before.log').read_bytes()
            if not before or before != (folder/'after.log').read_bytes():
                raise ValueError('audio endpoint mismatch')
            tone = load('tone.log')
            if not re.search(r'start=\d+ G32 waveOut=\d+ seconds=\d+',tone) or 'done=1' not in tone:
                raise ValueError('directed tone incomplete')
            if not (folder/'uart.log').stat().st_size:
                raise ValueError('raw UART missing')
    except (ValueError, OSError, IndexError, TypeError, KeyError, AttributeError) as exc:
        if 'result' not in locals():
            result = dict(source='INCOMPLETE', optical='UNTESTED')
        result.update(verdict='FAIL', failure=str(exc))
    with (folder/'verdict.json').open('w', encoding='utf8') as out:
        json.dump(result, out, ensure_ascii=False, indent=2)
    print(json.dumps({k:v for k,v in result.items() if k != 'samples'},ensure_ascii=False))
    return int(result['verdict'] != 'PASS')


if __name__ == '__main__':
    sys.exit(run(Path(sys.argv[1])))
