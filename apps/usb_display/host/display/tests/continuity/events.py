"""Strict grammar for the dedicated-chart test sender. No host access."""
import re
from collections import deque
if not __debug__:
    raise RuntimeError('run with checks enabled')

def require(ok, why):
    if not ok:
        raise ValueError(why)

def parse(scene, rc, text, submitted=None):
    switch = scene == 'switch'
    silence = scene == 'timeout'
    require(scene in ('panel','switch','timeout','stall'), 'unknown experiment')
    require(rc == (13 if switch else 0), 'wrong helper exit')
    events = deque()
    last = -1
    for line in text.splitlines():
        m = re.fullmatch(r'(\d+\.\d+) (.+)', line)
        require(m and float(m[1]) >= last, 'malformed or out of order event')
        last = float(m[1])
        events.append(m[2])

    def take(pattern):
        require(events, 'missing '+pattern)
        m = re.fullmatch(pattern, events.popleft())
        require(m, 'expected '+pattern)
        return m.groups()
    def numbers(pattern):
        return tuple(map(int,take(pattern)))
    pattern, = numbers(r'pattern=(101|202) admin=0 console=1 supported=1')
    require((pattern==202)==silence, 'unexpected chart')
    take(r'chart=[1-9]\d*')
    displays=[take(r'active=(\\\\\.\\DISPLAY\d+) primary=([01]) VDD=([01]) monitorMTT=([01])') for _ in range(2)]
    require(len({r[0] for r in displays})==2 and {r[1:] for r in displays}=={('1','0','0'),('0','1','1')},'display identity')
    take(r'waiting for user click up to \d+s')
    take('manual open clicked')
    take(fr'picker opened for {pattern}; manual choice only; limit \d+s')
    take(r'known monitor label=[01] same-size foreign window absent=1')
    take('explicit selection and confirmation; covered by chart; capture begins')
    require(float(take(r'usb_ms=(\d+\.\d+)')[0])>0, 'connection timing')
    take('G32S107 exclusive connect=0 mps=512 auto=1 rotation=0 music=0')
    count = size = elapsed = 0
    kinds=(0,0,0)
    still = resumed = None
    while events:
        if events[0].startswith('static_ms='):
            value,at=take(r'static_ms=(\d+\.\d+) updates=(\d+)')
            require(still is None and float(value)>=elapsed and int(at)==count>0,'static phase')
            still=float(value)
        elif events[0].startswith('resumed_ms='):
            value,=take(r'resumed_ms=(\d+\.\d+)')
            require(not silence and still and resumed is None and float(value)>max(still,elapsed),'motion phase')
            resumed=float(value)
        elif events[0].startswith('completed='):
            n,ms,b,j,r,p=take(r'completed=(\d+) ms=(\d+\.\d+) totalBytes=(\d+) jpeg=(\d+) raw=(\d+) patch=(\d+)')
            new=tuple(map(int,(j,r,p)))
            inc=tuple(a-b for a,b in zip(new,kinds))
            require(sorted(inc)==[0,0,1] and (count or new==(1,0,0)), 'codec or initial key frame')
            require(float(ms)>elapsed and int(n)==count+1,'completion sequence')
            require(int(b)-size >= (819905 if inc[1] else 18),'impossible byte increment')
            if still and not resumed:
                require(still<=float(ms)<still+500,'unexpected static update')
            count,elapsed,size,kinds=int(n),float(ms),int(b),new
        else:
            break
    require(count>5 and still and (silence or resumed and elapsed>=resumed),'missing segment')
    if silence:
        take('controlled silence: stop updates and keepalive without cleanup')
    if scene=='stall':
        take('controlled stall begin')
        duration,post=numbers(r'controlled stall return gap_ms=(\d+) new_video=(\d+)')
        require(duration>=2700 and post==0,'stall resumed video')
    clean=int(not silence)
    take(f'retire exposed=1 written={clean} failed=0')
    packets,seq,encode,write=take(r'USB successful packets=(\d+) videoSeq=(\d+) failed=0 encode_ms=(\d+\.\d+) write_ms=(\d+\.\d+)')
    reason=9 if scene=='stall' else 4 if silence else 1
    ms,cap,conv,drops,changes,draw,updates,j,r,p,total=take(
        fr'end={reason} hr=00000000 ms=(\d+\.\d+) capture=(\d+) converted=(\d+) dropped=(\d+) clipped=0 invalid=0 changes=(\d+) drawn=(\d+) updates=(\d+) jpeg=(\d+) rgb=(\d+) patch=(\d+) bytes=(\d+) expectedConfigAndCleanup={12*clean} grant_closed=1')
    require(float(write)>0 and float(encode)>0 and float(ms)>=elapsed,'invalid durations')
    require(int(cap)>=int(conv)>=int(changes)>5 and int(draw)>=int(changes) and int(drops)<=int(cap),'capture/convert counts')
    require(int(updates)==count and tuple(map(int,(j,r,p)))==kinds,'codec totals')
    partial=int(seq)-count
    require(partial==0 or (switch and partial==1),'unaccounted attempt')
    extra=int(total)-size-24*clean
    require(extra>=0 and (extra>0 if partial else extra%2==0),'byte total or incomplete attempt')
    minimum=6+6*clean+3*count+6*kinds[1]+partial
    require(minimum<=int(packets)<=int(total)//2 and int(total)<=131049*int(packets),'USB packet count')
    if switch or submitted is not None:
        require(submitted==count,'submission delta')
    if switch:
        for event in ('old grant closed; opening switch picker; cancel only','awaiting explicit switch click',
                      'switch click','second picker started','switch cancelled; zero new capture, zero new writes'):
            take(event)
    require(not events,'activity or duplicate terminal after close')
    return count
