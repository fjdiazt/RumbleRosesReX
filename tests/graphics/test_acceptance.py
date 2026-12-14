import hashlib
import json
import tempfile
import unittest
from pathlib import Path
from acceptance import assess, qualify, FP16, DLSS


class Acceptance(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.path = Path(tmp.name)
        self.meta = dict(cold='first', build='test', pid=123, device=0x2684, mode='fp16',
                         model=FP16, provider='DLSS', size=[2560,1440,2560,1440],
                         clean=True, control='s1', hashes={})
        self.write('review.json', json.dumps(dict(motion=True, cuts=True, hud=True, faces=True)))
        self.write('game.log', 'renderer on (plume D3D12) device 0x2684\n'
                   'present: bilinear 2560x1440 -> 2560x1440\nTitle terminated;')
        self.write('status.json', json.dumps(dict(state='DLSS5', pid=123, device=0x2684, width=2560,
                   height=1440, sha256=FP16, delivered=4000, requestedNr=1, timeouts=0)))
        self.write('ReShade.log','RRXX native D3D12 frame eligible')
        self.write('dlss5-feed-host.log','PCI 10DE:2684\nfeature ready: 2560x1440 DLAA\nframe 1 evaluated')
        self.host = DLSS + '\nwarning: fallback available\nDLSS v310.9.16 loaded.\n\\sessions\\123-234\\nr\\host64\n' + FP16 + \
            '\nNR compatibility: CreateFeature(18) result=0x00000001\n'
        self.host += ''.join(f'[00:00:{t:02d}.000] DLSS-NR GPU window: 256 samples, model mean 2.1\n'
                             for t in range(5,60,10))
        self.write('OptiScaler.log',self.host)
        self.frames()

    def write(self, name, value):
        path = self.path/name
        path.write_text(value)
        self.meta['hashes'][name] = hashlib.sha256(path.read_bytes()).hexdigest()

    def frames(self, n=3600, slow=0, count=1, error=''):
        rows = ['frame,timestamp,ms,match,output']
        t = 0
        for i in range(n):
            ms = slow if slow and i<count else 1000/60
            if i!=20 or error!='duplicate':
                t += ms
            if i!=20 or error!='gap':
                rows.append(f'{i+1},{t},{ms},{int(i!=20 or error!="split")},'
                            f'{0 if i==20 and error=="miss" else 2}')
        self.write('intervals.csv','\n'.join(rows))

    def result(self, **changes):
        (self.path/'run.json').write_text(json.dumps(self.meta | dict(start=0) | changes))
        return assess(self.path)

    def test_pacing(self):
        self.assertTrue(self.result()['pass'])
        for args in [(3540,), (3600,1000/55.92,3600),(3600,18.1,185),(3600,50.1),
                     (3600,506.9),(0,)]+[(3600,0,1,k) for k in ('gap','duplicate','split','miss')]:
            self.frames(*args)
            self.assertFalse(self.result()['pass'],args)

    def test_evidence(self):
        for changes in [dict(device=1),dict(size=[800,450]*2),dict(size=[1280,720,2560,1440]),
                        dict(model="incorrect"),dict(clean=False),dict(provider='XeSS')]:
            self.assertFalse(self.result(**changes)['pass'])
        (self.path/'game.log').write_text('swapped')
        self.assertFalse(self.result()['pass'])

    def test_load_only(self):
        self.write('OptiScaler.log',self.host.split('[00:00:15')[0])
        self.assertFalse(self.result()['pass'])
        self.write('OptiScaler.log',self.host.replace('123-','456-'))
        self.assertFalse(self.result()['pass'])
        self.write('OptiScaler.log',DLSS+FP16)
        self.assertFalse(self.result()['pass'])

    def test_review(self):
        (self.path/'review.json').unlink()
        self.assertFalse(self.result()['pass'])

    def test_controls(self):
        nr = self.result()
        second = self.result(cold='second',control='s2')
        for name in ('OptiScaler.log','status.json','dlss5-feed-host.log','ReShade.log'):
            (self.path/name).unlink()
            del self.meta['hashes'][name]
        self.write('intervals.csv',(self.path/'intervals.csv').read_text().replace(',1,2',',1,0'))
        stock = self.result(mode='stock',model='',provider='stock',cold='s1')
        self.assertTrue(stock['pass'])
        self.assertFalse(qualify([stock,stock])['pass'])
        self.assertFalse(qualify([nr,second,stock])['pass'])
        self.assertFalse(qualify([nr,second,stock,dict(stock,cold='s2')])['pass'])
        self.assertTrue(qualify([nr,dict(second,trace='second'),stock,dict(stock,cold='s2',trace='second')])['pass'])

    def test_signatures_and_fallback(self):
        status = json.loads((self.path/'status.json').read_text())
        for changes in [dict(timeouts=1),dict(delivered=1),dict(pid=33),dict(state='DLAA'),dict(delivered=0),dict(sha256='bad'),
                        dict(device=1),dict(width=800),dict(requestedNr=0)]:
            self.write('status.json',json.dumps(status | changes))
            self.assertFalse(self.result()['pass'])

    def test_raw_record(self):
        import struct
        from record import record
        from unittest.mock import patch
        self.write('pid.txt','123')
        self.write('build.txt','test')
        self.write('exit.ok','')
        self.write('game.log','renderer on (plume D3D12) adapter: RTX (vendor 0x10DE, device 0x2684)\n'
                   '[2026-12-13 00:00:00.000] present: bilinear 2560x1440 -> 2560x1440\nTitle terminated;')
        self.write('qpc.txt','2\n3602')
        frames = b''.join(struct.pack('<qq',i,2) for i in range(1,3604))
        (self.path/'timing.bin').write_bytes(struct.pack('<qqq',3603,60,123)+frames)
        with patch('builtins.print'):
            record(self.path,'fp16','s1')
        self.assertTrue(assess(self.path)['pass'])
        self.write('pid.txt','666')
        with self.assertRaises(ValueError):
            record(self.path,'fp16','s1')

    def direct_fixture(self,pid=123,stock=False,control='s1'):
        import struct
        from record import record
        from unittest.mock import patch
        base=100000*pid
        game_hash="A"*64
        exe=r"C:\run\game\rumble_roses_xx.exe"
        helper=rf"C:\run\rrxx-graphics\sessions\{pid}-234\nr\host64\dlss5-feed-host64.exe"
        def process(n,path,sha):
            return dict(pid=n,startedTicks=n*10,path=path,modules=[
                dict(path=path,sha256=sha),dict(path=r"C:\Windows\System32\dxgi.dll",sha256='B'*64)])
        game=process(pid,exe,game_hash)
        game['direct']=True
        child=None if stock else process(pid+1,helper,'C'*64)
        if child:
            child.update(parent=pid,opti='D'*64)
            child['modules'].append(dict(path=helper.replace("dlss5-feed-host64.exe","winmm.dll"),sha256='D'*64))
        for phase,tick in (('start',base),('end',base+3603000)):
            self.write('modules-'+phase+'.json',json.dumps(dict(game=game,helper=child,tick=tick,
                profile='DirectStock' if stock else 'Direct')))
        for name in ('ReShade.log','status.json','OptiScaler.log','dlss5-feed-host.log','status-start.json'):
            (self.path/name).unlink(missing_ok=True)
        if not stock:
            status=dict(state='DLSS5',pid=pid,helper=pid+1,epoch=1,device=0x2684,width=2560,
                        height=1440,sha256=FP16,delivered=4000,requestedNr=1,timeouts=0)
            self.write('status.json',json.dumps(status))
            self.write('status-start.json',json.dumps(status|dict(delivered=400)))
            self.write('OptiScaler.log',self.host.replace('123-234',f'{pid}-234')+helper)
            self.write('dlss5-feed-host.log','PCI 10DE:2684\nfeature ready: 2560x1440 DLAA\nframe 1 evaluated')
        self.write('pid.txt',str(pid))
        self.write('build.txt',game_hash)
        self.write('exit.ok','')
        self.write('game.log','renderer on (plume D3D12) adapter: RTX (vendor 0x10DE, device 0x2684)\n'
                   '[2026-12-13 00:00:00.000] present: bilinear 2560x1440 -> 2560x1440\nTitle terminated;')
        self.write('qpc.txt',f'{base+1000}\n{base+3601000}')
        timing=bytearray(24+16384*16)
        raw=bytearray(64+16384*96)
        struct.pack_into('<3Q',timing,0,3603,60000,pid)
        struct.pack_into('<8Q',raw,0,0x5252585844495231,pid,pid*10,1234,2560,1440,60000,3603)
        for i in range(3603):
            tick=base+i*1000
            struct.pack_into('<2Q',timing,24+16*i,tick,0 if stock else 2)
            struct.pack_into('<12Q',raw,64+96*i,tick,i+1,1,0 if stock else pid+1,
                             0 if stock else (pid+1)*10,0 if stock else 1,0 if stock else 2,
                             0 if stock else 399+i,0,0,0,0)
        (self.path/'timing.bin').write_bytes(timing)
        (self.path/'direct.bin').write_bytes(raw)
        with patch('builtins.print'):
            record(self.path,'stock' if stock else 'fp16','' if stock else control)
        self.meta=json.loads((self.path/'run.json').read_text())
        return assess(self.path)

    def test_direct_evidence(self):
        self.assertFalse(self.result(backend='direct-d3d12',motion='estimated')['pass'])
        r=self.direct_fixture()
        self.assertTrue(r['pass'],r)
        self.assertFalse(self.result(motion='unavailable')['pass'])
        self.assertFalse(self.result(backend='addon')['pass'])
        for name,key in [('modules-end.json','helper'),('status-start.json','helper')]:
            orig=(self.path/name).read_text()
            self.write(name,json.dumps(json.loads(orig)|{key:999}))
            self.assertFalse(self.result()['pass'])
            self.write(name,orig)
        mods=json.loads((self.path/'modules-end.json').read_text())
        mods['game']['modules'][1]['path']=r'C:\local\dxgi.dll'
        self.write('modules-end.json',json.dumps(mods))
        self.assertFalse(self.result()['pass'])

    def test_direct_stale_end(self):
        self.direct_fixture()
        status=json.loads((self.path/'status.json').read_text())
        self.write('status.json',json.dumps(status|dict(delivered=3999)))
        self.assertFalse(self.result()['pass'])

    def test_renamed_dxgi(self):
        self.direct_fixture()
        mods=json.loads((self.path/'modules-end.json').read_text())
        mods['helper']['modules'].append(dict(path=r'C:\run\extra.dll',original='DXGI.dll',sha256='A'*64))
        self.write('modules-end.json',json.dumps(mods))
        self.assertFalse(self.result()['pass'])

    def test_direct_rehashed_rows(self):
        import struct
        self.direct_fixture()
        for file,offset,value in [('direct.bin',64+30*96+16,71),('timing.bin',24+30*16+8,0),
                                  ('direct.bin',64+30*96+56,1)]:
            path=self.path/file
            before=path.read_bytes()
            raw=bytearray(before)
            struct.pack_into('<Q',raw,offset,value)
            path.write_bytes(raw)
            self.meta['hashes'][file]=hashlib.sha256(raw).hexdigest()
            self.assertFalse(self.result()['pass'])
            path.write_bytes(before)
            self.meta['hashes'][file]=hashlib.sha256(before).hexdigest()

    def test_direct_unrelated_evidence(self):
        self.direct_fixture()
        for name,field,value in [('status-start.json','delivered',99999),
                                 ('modules-end.json','tick',1),
                                 ('direct.json','epoch',2)]:
            before=(self.path/name).read_text()
            self.write(name,json.dumps(json.loads(before)|{field:value}))
            self.assertFalse(self.result()['pass'],name)
            self.write(name,before)
        self.write('game.log',(self.path/'game.log').read_text().replace('00:00:00','00:00:20'))
        self.assertFalse(self.result()['pass'])

    def test_lost_helper_keeps_measured_timing(self):
        self.direct_fixture()
        (self.path/'modules-end.json').unlink()
        result=self.result()
        self.assertFalse(result['pass'])
        self.assertAlmostEqual(result['fps'],60)
        self.assertEqual(result['deliveries'],3600)

    def test_direct_stock(self):
        s1=self.direct_fixture(141,True)
        s2=self.direct_fixture(151,True)
        mods=json.loads((self.path/'modules-start.json').read_text())
        self.write('modules-start.json',json.dumps(mods|dict(helper=dict(pid=1))))
        self.assertFalse(self.result()['pass'])
        a=self.direct_fixture(123,False,s1['cold'])
        b=self.direct_fixture(131,False,s2['cold'])
        self.assertTrue(qualify([a,b,s1,s2])['pass'])
        self.assertFalse(qualify([s1,s2])['pass'])
        self.assertFalse(qualify([a,dict(b,control=s1['cold']),s1,s2])['pass'])
        self.assertFalse(qualify([a,b,s1,dict(s2,backend='addon')])['pass'])
        self.assertFalse(qualify([a,b,s1,dict(s2,trace=a['trace'])])['pass'])
