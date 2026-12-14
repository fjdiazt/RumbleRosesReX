"""Fail closed on incomplete equal-size native gameplay evidence."""
import csv
import hashlib
import json
import math
import re
from pathlib import Path
import sys
import struct

FP16 = 'CDFA6C1EC784867182164C7836F324F087B5C9F374D0C9FE46F54999FEABF3ED'
DLSS = 'DLSSFeatureDx12::InitDLSS _CreateFeature result: NVSDK_NGX_Result_Success'


def seconds(h,m,s):
    return 3600*int(h)+60*int(m)+float(s)


def sustained(log, start, duration):
    times = [(seconds(*stamp)-start)%86400 for stamp in re.findall(
        r'\[(\d+):(\d+):([\d.]+)\].*DLSS-NR GPU window: 256 samples.*model mean [\d.]+',log)]
    active = [0]+[t for t in times if 0<t<duration]+[duration]
    return all(0 < b-a <= 15 for a,b in zip(active,active[1:]))


def direct_summary(raw, timing, bounds):
    magic,pid,created,luid,w,h,hz,count = struct.unpack_from('<8Q', raw)
    if (magic!=0x5252585844495231 or not created or not luid or (w,h)!=(2560,1440) or not hz
            or not 2<=count<16384 or len(raw)!=64+16384*96 or len(timing)!=24+16384*16
            or (count,hz,pid)!=struct.unpack_from('<3Q', timing)):
        raise ValueError('direct header')
    start,end=map(int,bounds.split())
    rows=list(struct.iter_unpack('<12Q',raw[64:]))[:count]
    frames=list(struct.iter_unpack('<2Q',timing[24:]))[:count]
    if not rows[0][0]<start<end<rows[-1][0] or any(r[0]!=f[0] for r,f in zip(rows,frames)):
        raise ValueError('direct bounds or tick')
    indices=[i for i in range(1,count) if start<=rows[i-1][0] and rows[i][0]<=end]
    if not indices:
        raise ValueError('empty direct interval')
    before=rows[indices[0]-1]
    last=rows[indices[-1]]
    delta=[b-a for a,b in zip(before[7:],last[7:])]
    return dict(pid=pid,created=created,luid=luid,size=[w,h],hz=hz,count=count,start=start,end=end,
                epoch=last[2],helper=last[3],helperStarted=last[4],provider=last[5],motion=last[6],
                delivered=delta[0],invalid=delta[1],timeouts=delta[2],resets=delta[3],fallbacks=delta[4],
                first=indices[0],last=indices[-1]),rows,frames


def check_direct(run,m,output,check,evidence,result):
    def read(name):
        return evidence(name,binary=True)
    summary,rows,frames=direct_summary(read('direct.bin'),read('timing.bin'),read('qpc.txt'))
    result.update(luid=summary['luid'],deliveries=summary['delivered'],invalid=summary['invalid'],
                  timeouts=summary['timeouts'],resets=summary['resets'],fallbacks=summary['fallbacks'])
    check(summary==json.loads(evidence('direct.json')),'changed direct summary')
    pid=m['pid']
    first=re.search(r'\[\d+-\d+-\d+ (\d+):(\d+):([\d.]+)\].*present: bilinear',evidence('game.log'))
    check(first and abs(m['start']-(seconds(*first.groups())+
          (summary['start']-rows[0][0])/summary['hz'])%86400)<0.1,'start timestamp')
    check(pid==summary['pid']==int(evidence('pid.txt')) and
          m['cold']==f'{pid}-{rows[0][0]}' and m['build']==evidence('build.txt').strip(),'direct identity')
    check(m['motion']==('estimated' if output else 'none'),'motion')
    check(summary['epoch'] and not any(summary[k] for k in ('invalid','timeouts','resets','fallbacks')),'guide or session failures')
    intervals=list(csv.DictReader(evidence('intervals.csv').splitlines()))
    check(len(intervals)==len(rows)-1,'raw length')
    for i,entry in enumerate(intervals,1):
        tick,actual=frames[i]
        interval=summary['first']<=i<=summary['last']
        check(int(entry['frame'])==i+1 and int(entry['match'])==int(interval) and int(entry['output'])==actual
              and abs(float(entry['timestamp'])-tick*1000/summary['hz'])<.001
              and abs(float(entry['ms'])-(tick-frames[i-1][0])*1000/summary['hz'])<.001,'raw timing mismatch')
        if not interval:
            continue
        now,prev=rows[i],rows[i-1]
        check(now[1]==prev[1]+1 and now[2]==prev[2]==summary['epoch'] and
              now[3:5]==(summary['helper'],summary['helperStarted']) and
              now[5:7]==((1,2) if output else (0,0)) and now[7]==prev[7]+bool(output)
              and now[8:]==prev[8:] and actual==output,'direct row mismatch')
    check(not (run/'ReShade.log').exists(),'unexpected ReShade evidence')
    if not output:
        check(not m['model'] and not m['control'] and not summary['helper'] and not summary['helperStarted']
              and not any(r[7] or r[3] for r in rows) and not any((run/n).exists() for n in
              ('status.json','status-start.json','OptiScaler.log','dlss5-feed-host.log')),'stock helper')
    else:
        previous=0
        for name,index in (('status-start.json',summary['first']-1),('status.json',-1)):
            s=json.loads(evidence(name))
            check(s['epoch']==summary['epoch'] and s['helper']==summary['helper'] and s['pid']==pid and
                  s['state']==('DLAA' if output==1 else 'DLSS5') and s['device']==m['device'] and
                  s['sha256']==m['model'] and s['requestedNr']==output-1 and previous<s['delivered']<=rows[index][7] and
                  (s['width'],s['height'])==(2560,1440),'stale direct status')
            previous=s['delivered']
        check(previous>=rows[summary['last']][7],'end status predates interval')
        check(bool(m['control']) and (output!=1 or not m['model']),'direct model or control')
    identities=[]
    for phase in ('start','end'):
        snap=json.loads(evidence(f'modules-{phase}.json'))
        check(snap['profile']==('Direct' if output else 'DirectStock') and
              (snap['tick']<=summary['start'] if phase=='start' else snap['tick']>=summary['end']),'snapshot bounds')
        game,child=snap['game'],snap['helper']
        check(game['pid']==pid and game['startedTicks']==summary['created'] and game['direct'] is True
              and game['path'].lower().endswith(r'\game\rumble_roses_xx.exe'),'wrong game')
        check(bool(child)==bool(output),'wrong helper')
        signature=[]
        for proc in ([game,child] if output else [game]):
            path=proc['path'].lower()
            files={}
            for item in proc['modules']:
                p=item['path'].lower()
                name=p.split('\\')[-1]
                digest=item['sha256'].upper()
                check(re.fullmatch('[A-F0-9]{64}',digest) and
                      digest!='0CEE63F9C9F13F3AC909C5B4903F4DBB4B719A7AB3B4F13B0DEAF83C814B94F7'
                      and not (item.get('original') or '').lower().startswith('reshade')
                      and not name.startswith('reshade') and name!='rrxx_graphics.addon64'
                      and ('dxgi.dll' not in (name,(item.get('original') or '').lower())
                           or p==r'c:\windows\system32\dxgi.dll'),'proxy or bad module')
                files[p]=digest
            check(path in files and r'c:\windows\system32\dxgi.dll' in files,'missing modules')
            signature.append((path,files[path],files[r'c:\windows\system32\dxgi.dll']))
            if proc is game:
                check(files[path]==m['build'].upper(),'game hash')
            else:
                kind='nr' if output==2 else 'aa'
                folder=path.rsplit('\\',1)[0]
                prefix=game['path'].lower().rsplit('\\',2)[0]+rf'\rrxx-graphics\sessions\{pid}-'
                check(proc['pid']==summary['helper'] and proc['startedTicks']==summary['helperStarted']>=summary['created']
                      and proc['parent']==pid and path.startswith(prefix)
                      and re.fullmatch(rf'\d+\\{kind}(-\d+)?\\host64\\dlss5-feed-host64\.exe',path[len(prefix):])
                      and folder in evidence('OptiScaler.log').lower() and
                      files[folder+r'\winmm.dll']==proc['opti'].upper(),'wrong helper session')
                signature.append(proc['opti'])
        identities.append(signature)
    check(identities[0]==identities[1],'module change')


def assess(run: Path) -> dict:
    errors = []
    result = dict(path=str(run),reasons=errors)

    def check(ok, why):
        if not ok and why not in errors:
            errors.append(why)

    def evidence(name,binary=False):
        raw = (run/name).read_bytes()
        check(hashlib.sha256(raw).hexdigest()==m['hashes'][name], 'hash mismatch '+name)
        return raw if binary else raw.decode(errors='replace')

    try:
        m = json.loads((run/'run.json').read_text())
        mode = m['mode']
        output = {'stock':0,'dlaa':1,'fp16':2,'signed':2}[mode]
        backend=m.get('backend','addon')
        direct=backend=='direct-d3d12'
        check(backend in ('addon','direct-d3d12'),'backend')
        result.update(backend=backend,motion=m.get('motion','legacy'),luid=None)
        if not direct:
            check(not any((run/n).exists() or n in m['hashes'] for n in
                      ('direct.bin','direct.json','modules-start.json','modules-end.json')),'untagged direct evidence')
        for key in ('cold','build','device','model','provider','control','mode'):
            result[key] = m[key]
        check(m['cold'] and m['build'] and m['clean'] is True,'identity or exit')
        check(m['provider']==('DLSS' if output else 'stock'),'provider')
        game = evidence('game.log')
        check('renderer on (plume D3D12)' in game and 'Title terminated;' in game and
              f"device 0x{m['device']:04x}" in game.lower(),'game or device')
        check(m['size']==[2560,1440]*2 and 'present: bilinear 2560x1440 -> 2560x1440' in game,'size')
        if 'timing.bin' in m['hashes']:
            evidence('timing.bin')
        intervals = []
        last = None
        ended = False
        for row in csv.DictReader(evidence('intervals.csv').splitlines()):
            n,t,ms = int(row['frame']),float(row['timestamp']),float(row['ms'])
            check(math.isfinite(ms) and ms>0 and math.isfinite(t) and
                  (last is None or (last[0]+1==n and abs(t-last[1]-ms)<0.001)),'gap or bad timestamp')
            last = n,t
            if row['match']=='1':
                check(not ended,'stitched windows')
                check(int(row['output'])==output,'missed output or fallback')
                intervals.append(ms)
            else:
                check(row['match']=='0','match flag')
                ended |= bool(intervals)
        duration = math.fsum(intervals)
        result['trace'] = m['hashes']['intervals.csv']
        if not duration or not math.isfinite(duration):
            raise ValueError('empty timing')
        fps = 1000*len(intervals)/duration
        p95 = sorted(intervals)[math.ceil(len(intervals)*.95)-1]
        peak = max(intervals)
        result.update(seconds=duration/1000,fps=fps,p95=p95,maximum=peak)
        check(duration>=60000,'short match')
        check(fps>=59.5,'fps')
        check(p95<=18,'p95')
        check(peak<=50,'stall')
        if direct:
            check_direct(run,m,output,check,evidence,result)
        if output:
            status = json.loads(evidence('status.json'))
            prior = json.loads(evidence('status-start.json')) if 'status-start.json' in m['hashes'] else {}
            check(prior.get('pid',m['pid'])==m['pid'] and
                  status['timeouts']==prior.get('timeouts',0),'timeouts')
            log = evidence('OptiScaler.log')
            check(status['state']==('DLAA' if output==1 else 'DLSS5') and status['pid']==m['pid']
                  and status['device']==m['device'] and status['width']==2560 and status['height']==1440
                  and status['delivered']>=len(intervals) and status['requestedNr']==output-1,'session mismatch')
            host = evidence('dlss5-feed-host.log')
            if not direct:
                check('RRXX native D3D12 frame eligible' in evidence('ReShade.log'),'client')
            check(f"PCI 10DE:{m['device']:04X}" in host and 'feature ready: 2560x1440 DLAA' in host
                  and 'frame 1 evaluated' in host,'host')
            check(DLSS in log and 'DLSS v310.9.16 loaded.' in log and
                  f"\\sessions\\{m['pid']}-" in log,'DLSS unverified')
            if output==2:
                check(status['sha256']==m['model'] and sustained(log,m['start'],duration/1000),'model timings')
                if mode=='fp16':
                    check(m['device']==0x2684 and m['model']==FP16 and FP16 in log and
                          'NR compatibility: CreateFeature(18) result=0x00000001' in log,'FP16')
                else:
                    check(m['device']==0x2b85 and len(m['model'])==64 and m['model']!=FP16 and m['model'] in log
                          and 'NR compatibility:' not in log and
                          'NR diagnostic CreateFeature(18): result=0x00000001' in log,'signed NR')
        review = json.loads(evidence('review.json'))
        check(all(review[k] is True for k in ('motion','cuts','hud','faces')),'visual review')
    except (OSError, KeyError, TypeError, ValueError, csv.Error, OverflowError, IndexError, struct.error, AttributeError) as e:
        errors.append(str(e))
    result['pass'] = not errors
    return result


def qualify(runs: list[dict]) -> dict:
    seen, groups = set(), {}
    ok = any(r.get('mode') and r['mode']!='stock' for r in runs)
    used=set()
    direct_traces=set()
    for r in runs:
        if not r['pass'] or r['cold'] in seen:
            ok = False
            continue
        seen.add(r['cold'])
        if r['backend']=='direct-d3d12':
            ok &= r['trace'] not in direct_traces
            direct_traces.add(r['trace'])
        key = (r['build'],r['device'],r['mode'],r['model'],r['provider'],r['backend'],r['luid'],r['motion'])
        groups.setdefault(key,[]).append(r)
    for key, group in groups.items():
        ok &= len(group)>=2 and len({r['trace'] for r in group})==len(group)
        if key[2]!='stock':
            stock_motion='none' if key[5]=='direct-d3d12' else 'legacy'
            controls = {r['cold'] for r in groups.get((*key[:2],'stock','','stock',key[5],key[6],stock_motion),[])}
            ids = {r['control'] for r in group}
            ok &= len(ids)==len(group) and ids<=controls and ids.isdisjoint(used)
            used.update(ids)
    ok &= used=={r['cold'] for r in runs if r.get('mode')=='stock'}
    return dict(runs=runs, **{'pass':ok})


if __name__=='__main__':
    result = qualify([assess(p) for p in sorted(Path(sys.argv[1]).iterdir()) if p.is_dir()])
    print(json.dumps(result,indent=2))
    sys.exit(int(not result['pass']))
