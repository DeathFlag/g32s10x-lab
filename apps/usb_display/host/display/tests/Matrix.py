"""Virtual monotonic recorder. All cases execute Analyze.evaluate, including raw CSV slicing."""
from pathlib import Path
import json
import tempfile
import subprocess
import sys
from Analyze import evaluate, AUDIO, VIDEO

if not __debug__:
    raise RuntimeError('assertions required')


def fixture(case):
    expected = {name:dict(ProcessName=name,Id=j,Start=100+j,Path='C:\\fixture\\'+name+'.exe',Hash=str(j)*64)
                for j,name in enumerate(['HubDisplay','HubMusic'],1)}
    scenes = case in ('pages','no-resume','music-stale')
    meta = dict(source='SIMULATED',run='a'*32,expected=expected,firmware='2.25.0-hslo',
                static=['80000-95000'] if scenes else [])
    data = bytearray()
    rows = []
    count = 361 if case in ('minimum','short','exact-gap') else 362
    kinds = ['no-tone','before-tone','warm'] + ['steady']*count + ['stop','drain','tail']
    tick = 96000
    beat = tick
    prev = tick
    seq, at, audio, submitted, desktop, sent = 100,100000000,0,1000,6000,3000
    for i,phase in enumerate(['preflight']+kinds,-1):
        j = i-3
        step = 5000 if phase=='steady' or phase=='before-tone' else 2000
        if case == 'short' and j==9:
            step -= 1
        if case in ('gap','exact-gap') and j == 9:
            step = 7501 if case=='gap' else 7500
        if case=='exact-gap' and j==10:
            step=2500
        if case=='zero-time' and j==9:
            step=0
        repeat = phase=='drain' and case in ('repeat','over-repeat')
        if repeat:
            step=1250 if case=='repeat' else 1251
        tick += step
        scene = 'music' if scenes and 10<=j<=12 else 'static' if scenes and 16<=j<=18 else 'dynamic'
        freeze = case=='freeze-all' and phase=='steady'
        if not repeat and not freeze:
            seq += round(step/1000)
            at += step*1000
        live = phase in ('warm','steady')
        if (live and case!='zero-audio' and not freeze and
                not (case=='audio-pause' and 90<=j<=93) and not (case=='music-stale' and j==11)):
            audio += step*192
        if scene=='dynamic' and not repeat and not freeze:
            if case!='video' and not (case=='no-resume' and 13<=j<=14):
                submitted+=100
            if case!='desktop' or j!=9:
                desktop+=20
            if case!='sender' or j!=9:
                sent+=123456
        offset=len(data)
        while beat+1000<=tick:
            beat+=1000
            if (case=='silent-log' and 10<=j<=12) or freeze:
                continue
            if case in ('beat-max','beat-over') and j==9 and beat<tick-2000:
                continue
            time=beat
            if j==9 and beat==tick-2000 and case=='beat-over':
                time+=1
            if case=='old-beat' and j==9:
                time-=10000
            pid=88 if case=='wrong-pid' and j==9 else 1
            data.extend(f'{time},heartbeat,{pid}\r\n'.encode())
        if not (case=='silent-log' and 10<=j<=12):
            vals=[0]*23
            vals[0],vals[1],vals[6],vals[13],vals[18]=tick,'sample',sent,int(scene=='music'),desktop
            data.extend((','.join(map(str,vals))+'\r\n').encode())
        trace=dict(Offset=offset,End=len(data),Seen=len(data),Identity='private',BeginTick=prev,EndTick=tick,Ignored=0)
        prev=tick
        if i==-1:
            initial=dict(trace,Active=True)
            continue
        b=dict(configured=1,suspended=0,theme_version='2.25.0-hslo',generation=3,active=int(scene=='music'),
               stream=int(live),usb_B=audio,**dict.fromkeys(AUDIO[1:],0))
        if phase in ('drain','tail'):
            b.update(dropped=16,gaps=1)
        c=dict(usb_bytes=submitted*36500,present_requests=submitted+50,submitted=submitted)
        p=dict(schema=1,running=1,session=2,seq=seq,at_us=at,window_us=1000000,
               age_us=1250000 if repeat else 0,counters=c)
        row=dict(kind=phase,index=i,run=meta['run'],tick=tick,endTick=tick,trace=trace,board=b,perf=p,scene=scene,
                 boardPnP=0,hidResult=0,hid='MI_04 feature=4,1',pathResult=0,paths=[f'tick={tick} hubPaths=1 '],
                 reasons=[],stats=[dict(x) for x in expected.values()])
        rows.append(row)
    mid=rows[60]
    if case in ('seq','at_us'):
        for r in rows[4:3+count]:
            r['perf'][case]=rows[3]['perf'][case]
    if case in VIDEO:
        for r in rows[4:3+count]:
            r['perf']['counters'][case]=rows[3]['perf']['counters'][case]
    if case in AUDIO[1:]:
        for r in rows[60:]:
            r['board'][case]+=1
    if case=='thin' or case=='legacy':
        for r in rows:
            r['board']=dict(configured=1,theme_version='2.25.0-hslo')
            r['perf']=dict(counters=dict(submitted=10))
            if case=='legacy':
                r['board'].update(usb_B=1024,stream=0)
                r['perf'].update(seq=12,at_us=123456)
                r.pop('trace')
    if case=='missing':
        del mid['board']['read_errors']
    if case=='type':
        mid['perf']['seq']='fake'
    if case=='reset':
        mid['board']['generation']+=1
    if case=='restart':
        mid['perf']['session']+=1
    if case=='stale-window':
        mid['perf']['age_us']=1500001
    if case=='rollback':
        mid['board']['usb_B']=1
    if case=='video-rollback':
        mid['perf']['counters']['submitted']=1
    if case=='clock-back':
        mid['perf']['at_us']=500
    if case=='quiet':
        rows[1]['board']['usb_B']=1000
    if case=='firmware':
        mid['board']['theme_version']='2.25.0-fs'
    if case=='splice':
        mid['run']='b'*32
    if case=='replaced':
        mid['trace']['Identity']='other'
    if case=='truncated':
        mid['trace']['End']=0
    if case=='no-preflight':
        initial['Active']=False
    if case=='no-tail':
        rows.pop()
    if case=='no-path':
        mid['paths']=['hubPaths=0 ']
    if case=='no-pnp':
        mid['boardPnP']=1
    if case=='no-hid':
        del mid['hid']
    if case=='wrong-file':
        mid['stats'][0]['Path']='other'
    if case=='other-start':
        mid['stats'][0]['Start']+=1
    if case=='hash':
        mid['stats'][1]['Hash']='0'*64
    if case=='duplicate':
        mid['stats'].append(dict(mid['stats'][1]))
    if case=='pattern':
        meta['source']='HubPattern7'
    if case=='missing-audio':
        mid['board']['stream']=0
    return meta,initial,rows,bytes(data)

def main():
    tests = dict.fromkeys(['full','pages','repeat','minimum','exact-gap','beat-max'],None)
    tests.update({'freeze-all':'stale PERF','legacy':'invalid trace.Offset','thin':'invalid perf.session',
                  'seq':'seq frozen','at_us':'at_us frozen','zero-audio':'audio frozen',
                  'audio-pause':'audio frozen','music-stale':'audio frozen','video':'submitted frozen',
                  'no-resume':'no dynamic recovery','desktop':'desktop frozen','sender':'USB writes frozen',
                  'gap':'sampling interrupted','zero-time':'sampling interrupted','short':'short steady',
                  'over-repeat':'stale PERF','beat-over':'heartbeat gap','silent-log':'heartbeat absent',
                  'old-beat':'old or future trace','wrong-pid':'heartbeat PID','type':'invalid perf.seq',
                  'missing':'invalid board.read_errors','reset':'generation reset','restart':'session reset',
                  'rollback':'usb_B rollback','video-rollback':'submitted rollback','stale-window':'PERF age/window',
                  'clock-back':'at_us rollback','quiet':'quiet bytes','firmware':'firmware identity',
                  'splice':'run splice','replaced':'trace replaced','truncated':'trace offset',
                  'no-preflight':'preflight heartbeat','no-tail':'phase order','no-path':'display path',
                  'no-pnp':'boardPnP','no-hid':'HID feature','wrong-file':'HubDisplay Path',
                  'other-start':'HubDisplay Start','hash':'HubMusic Hash','duplicate':'HubMusic count',
                  'missing-audio':'audio stream'})
    tests.update({k:k+' frozen' for k in VIDEO})
    tests.update({k:'steady '+k for k in AUDIO[1:]})
    for case, reason in tests.items():
        args=fixture(case)
        result=evaluate(*args)
        errors=result['windows']
        assert (not errors if not reason else reason in errors), (case,reason,list(errors),result['samples'][0])
        if case=='full':
            assert result['steadyPoints']==362 and result['duration_ms']==1805000
            assert result['totals']['drain']['dropped']==16 and result['totals']['drain']['gaps']==1
        if case=='legacy':
            assert 'invalid board.generation' in errors and 'invalid perf.session' in errors
        if case=='freeze-all':
            assert all(k in errors for k in ['seq frozen','at_us frozen','audio frozen','submitted frozen','heartbeat gap'])
        print('PASS matrix='+case, result['verdict'],result['steadyPoints'],result['duration_ms'],reason,
              errors.get(reason,[])[:2], 'peakBeat',result['longest']['heartbeat_ms'],flush=True)
        if case in ('full','pages','audio-pause','legacy','silent-log','no-resume'):
            with tempfile.TemporaryDirectory() as tmp:
                folder=Path(tmp)
                meta,initial,rows,data=args
                (folder/'run.json').write_text(json.dumps(meta))
                (folder/'trace-check.json').write_text(json.dumps(initial))
                (folder/'samples.jsonl').write_text('\n'.join(map(json.dumps,rows)))
                (folder/'display.csv').write_bytes(data)
                if case == 'full':
                    # Pass the successful fixture through the native PowerShell
                    # predicate and exact JSON encoding before re-reading it.
                    subprocess.run(['powershell.exe','-NoProfile','-NonInteractive','-File',
                                    Path(__file__).with_name('Roundtrip.ps1'),tmp],check=True)
                    (folder/'roundtrip.jsonl').replace(folder/'samples.jsonl')
                rc=subprocess.run([sys.executable,'-B',Path(__file__).with_name('Analyze.py'),tmp],
                                  stdout=subprocess.PIPE).returncode
                saved=json.loads((folder/'verdict.json').read_text(encoding='utf8'))
                assert rc==int(bool(reason)) and saved['windows']==errors and len(saved['samples'])==len(rows)+1
                print('entry',case,'exit',rc,'segments',saved['totals'].get('steady'), 'drain',saved['totals'].get('drain'))
                if reason:
                    print('first anomaly',next(r for r in saved['samples'] if reason in r['reasons']))
                else:
                    print('sample',saved['samples'][20])
    try:
        evaluate(*fixture('pattern'))
        raise AssertionError('pattern attributed to dedicated display')
    except ValueError as exc:
        assert 'dedicated source' in str(exc)
    print('PASS matrix=pattern rejected')
    print('SIMULATED matrix cases',len(tests)+1)


if __name__=='__main__':
    main()
