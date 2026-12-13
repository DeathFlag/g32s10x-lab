"""Controlled-source archive replay only. No PnP, live player, USB or serial imports."""
from pathlib import Path
import json
import sys
import re
import csv
from Analyze import trace_lines, AUDIO, VIDEO


def read_complete(stream, offset):
    """New controlled collectors must record the end from this same read."""
    stream.seek(offset)
    data = stream.read()
    cut = data.rfind(b'\n') + 1
    return offset+cut, data[:cut]


def heartbeat_chunk(stream, offset, pid):
    end, block = read_complete(stream, offset)
    times = []
    for t, cols in trace_lines(block):
        if cols[1] == b'heartbeat':
            if cols[2:] != [str(pid).encode()]:
                raise ValueError('heartbeat PID')
            times.append(t)
    return end, times


def replay(folder):
    if not __debug__:
        raise RuntimeError('assertions required')
    all_rows = [json.loads(l) for l in (folder/'load.jsonl').read_text().splitlines()]
    steady = [r for r in all_rows if r['kind'] == 'steady']
    assert len(steady) == 362 and len(all_rows) == 370
    raw = (folder/'display.csv').read_bytes()
    start, end = steady[0]['tick'], steady[-1]['tick']
    assert end-start == 1805000
    pairs = list(zip(steady,steady[1:]))
    assert all(0 < b['tick']-a['tick'] <= 7500 and a['board']['usb_B'] < b['board']['usb_B']
               and a['perf']['seq'] < b['perf']['seq'] and a['perf']['at_us'] < b['perf']['at_us']
               for a,b in pairs)
    races, identity = [], None
    for i, r in enumerate(steady):
        assert r['index'] == i and r['hid'] == [4,1] and r['board']['theme_version'] == '2.25.0-hslo'
        assert r['board']['configured'] == r['board']['stream'] == 1
        ids = {p['name']:(p['pid'],p['created'],p['path'],p['sha256']) for p in r['processes']}
        assert len(r['processes']) == 2 and set(ids) == {'HubPattern7.exe','HubMusic.exe'}
        if identity is None:
            identity = ids
        assert identity == ids
        pid = ids['HubPattern7.exe'][0]
        line = f"{r['lastBeat']},heartbeat,{pid}\r\n".encode()
        pos = raw.index(line)
        assert pos >= (steady[i-1]['offset'] if i else 0)
        assert 0 <= r['end']-r['lastBeat'] <= 3000
        if pos+len(line) > r['offset']:
            assert pos == r['offset']
            races.append(i)
            # Replay the actual split and the concurrent-append case. Old offset is
            # the beginning of the record. Do not change the archived measurement.
            from io import BytesIO
            stream = BytesIO(raw[:pos+len(line)-1])
            assert heartbeat_chunk(stream,pos,pid) == (pos,[])
            stream.seek(0,2)
            stream.write(line[-1:])
            cursor, beats = heartbeat_chunk(stream,pos,pid)
            assert cursor == pos+len(line) and beats == [r['lastBeat']]
            assert heartbeat_chunk(stream,cursor,pid) == (cursor,[])
            print('boundary',i,'archived',pos,'complete',cursor,'pid',pid,'tick',beats[0])
    assert len(races) == 6
    lines = list(csv.reader(raw.decode().splitlines()))
    pages = [(int(l[0]),int(l[2])) for l in lines if l[1]=='page' and start<=int(l[0])<=end]
    assert [n for _,n in pages] == [1,0]*6
    samples = [l for l in lines if l[1] == 'sample']
    for (on,_),(off,_) in zip(pages[::2],pages[1::2]):
        part = [l for l in samples if on<=int(l[0])<off]
        assert len(part)>10 and len({(l[2],l[6]) for l in part}) == 1
        assert int(part[-1][18]) > int(part[0][18])
        resumed = next(int(l[0]) for l in samples if int(l[0])>=off and int(l[2])>int(part[-1][2]))
        print('page',on,off,'resume within ms',resumed-off)
    audio = {k:steady[-1]['board'][k]-steady[0]['board'][k] for k in AUDIO}
    video = {k:steady[-1]['perf']['counters'][k]-steady[0]['perf']['counters'][k] for k in VIDEO}
    assert audio['usb_B'] == 346550976 and not any(audio[k] for k in AUDIO[1:])
    print('ARCHIVE HubPattern7 + HubMusic',identity,'steady',len(steady),'ms',end-start,audio,video)
    print('Stop/drain/tail',[(r['kind'],r['board']['dropped'],r['board']['gaps']) for r in all_rows[-5:]])
    print('Missing: dedicated HubDisplay, IddCx desktop frames, PnP/path observations, optical evidence, file IDs and atomic per-read offsets. Dedicated verdict UNTESTED.')


if __name__ == '__main__':
    replay(Path(sys.argv[1]))
