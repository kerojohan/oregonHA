#!/usr/bin/env python3
import csv
import json
import subprocess
from datetime import datetime
from pathlib import Path

ROOT = Path(__file__).resolve().parent
REPO = ROOT.parents[1]
OUT = ROOT / 'monitor_runs' / datetime.now().strftime('%Y%m%d_%H%M%S')
OUT.mkdir(parents=True, exist_ok=True)
CSV = OUT / 'summary.csv'
DEVICE = '/dev/video0'
FREQ = '433920000'
RATE = '250000'
GAIN = '19.2'
WINDOW = 60
ITERATIONS = 12
FIELDS = ['idx','start_iso','end_iso','photo','iq','decodes','temps','ids','channels','amp_p50','amp_p95','amp_p99','amp_p995','amp_p999','amp_max','groups','duration_ms','pulse_count','hs','ls','hl','ll','rg']

MEASURE_CODE = r'''
import json, numpy as np, sys
FS=250000; path=sys.argv[1]
raw=np.fromfile(path,dtype=np.uint8); raw=raw[:raw.size//2*2]
out={}
if raw.size:
 iq=raw.reshape(-1,2).astype(np.float32)-127.5
 amp0=np.hypot(iq[:,0],iq[:,1])
 amp=np.convolve(amp0,np.ones(5)/5,'same')
 for name,val in zip(['amp_p50','amp_p95','amp_p99','amp_p995','amp_p999','amp_max'],np.percentile(amp0,[50,95,99,99.5,99.9,100])): out[name]=float(val)
 best=None
 for th in [40,50,60,70,80,90,100,110,120,130,140]:
  on=amp>th
  edges=np.flatnonzero(np.diff(np.r_[False,on,False].astype(np.int8)))
  runs=[(int(s),int(e)) for s,e in zip(edges[0::2],edges[1::2]) if e-s>=20]
  merged=[]
  for s,e in runs:
   if merged and s-merged[-1][1]<=20: merged[-1]=(merged[-1][0],e)
   else: merged.append((s,e))
  groups=[]; cur=[]; last=None
  for s,e in merged:
   if last is None or s-last<=5000: cur.append((s,e))
   else:
    if len(cur)>=80: groups.append(cur)
    cur=[(s,e)]
   last=e
  if len(cur)>=80: groups.append(cur)
  sel=[g for g in groups if 280 < (g[-1][1]-g[0][0])*1000/FS < 360]
  if not sel: continue
  pulses=[]; gaps=[]; rr=[]; cnt=[]; dur=[]
  for g in sel:
   cnt.append(len(g)); dur.append((g[-1][1]-g[0][0])*1000/FS)
   pulses += [(e-s)*1e6/FS for s,e in g]
   gs=[(g[i+1][0]-g[i][1])*1e6/FS for i in range(len(g)-1)]
   gaps += gs; rr += [x for x in gs if x>5000]
  p=np.array(pulses); ga=np.array(gaps); r=np.array(rr)
  cand={'groups':len(sel),'duration_ms':float(np.median(dur)),'pulse_count':float(np.median(cnt)),'hs':float(np.median(p[p<750])) if np.any(p<750) else None,'hl':float(np.median(p[(p>=750)&(p<1500)])) if np.any((p>=750)&(p<1500)) else None,'ls':float(np.median(ga[ga<750])) if np.any(ga<750) else None,'ll':float(np.median(ga[(ga>=750)&(ga<1500)])) if np.any((ga>=750)&(ga<1500)) else None,'rg':float(np.median(r)) if len(r) else None}
  if best is None or cand['groups'] > best['groups']: best=cand
 if best: out.update(best)
print(json.dumps(out))
'''

def grab_photo(idx):
    photo = OUT / f'{idx:03d}.jpg'
    subprocess.run(['ffmpeg','-hide_banner','-loglevel','error','-y','-f','video4linux2','-i',DEVICE,'-frames:v','1',str(photo)], capture_output=True, timeout=10)
    return photo if photo.exists() and photo.stat().st_size else ''

def capture_iq(idx):
    iq = OUT / f'{idx:03d}.cu8'
    try:
        subprocess.run(['rtl_sdr','-f',FREQ,'-s',RATE,'-g',GAIN,str(iq)], capture_output=True, text=True, timeout=WINDOW + 10)
    except subprocess.TimeoutExpired:
        pass
    return iq if iq.exists() and iq.stat().st_size else ''

def decode_iq(iq):
    if not iq:
        return 0, '', '', ''
    r = subprocess.run(['rtl_433','-R','12','-r',str(iq),'-s',RATE,'-M','time:iso','-F','json'], cwd=REPO, text=True, capture_output=True, timeout=30)
    temps=[]; ids=[]; channels=[]; decodes=0
    for line in r.stdout.splitlines():
        try:
            d=json.loads(line)
        except Exception:
            continue
        if d.get('model') == 'Oregon-THN132N':
            decodes += 1; temps.append(str(d.get('temperature_C',''))); ids.append(str(d.get('id',''))); channels.append(str(d.get('channel','')))
    return decodes, '|'.join(temps), '|'.join(sorted(set(ids))), '|'.join(sorted(set(channels)))

def measure_iq(iq):
    vals={k:'' for k in FIELDS[9:]}
    if not iq:
        return vals
    r=subprocess.run(['python3','-c',MEASURE_CODE,str(iq)], text=True, capture_output=True, timeout=60)
    try:
        data=json.loads(r.stdout.strip() or '{}')
    except Exception:
        data={}
    for k,v in data.items(): vals[k] = '' if v is None else round(v,3)
    return vals

with CSV.open('w', newline='') as f:
    w=csv.DictWriter(f, fieldnames=FIELDS); w.writeheader()
    for idx in range(1, ITERATIONS+1):
        start=datetime.now().isoformat(timespec='seconds')
        photo=grab_photo(idx)
        iq=capture_iq(idx)
        decodes,temps,ids,channels=decode_iq(iq)
        meas=measure_iq(iq)
        row={'idx':idx,'start_iso':start,'end_iso':datetime.now().isoformat(timespec='seconds'),'photo':str(photo),'iq':str(iq),'decodes':decodes,'temps':temps,'ids':ids,'channels':channels,**meas}
        w.writerow(row); f.flush(); print(json.dumps(row, ensure_ascii=False), flush=True)
print(CSV)
