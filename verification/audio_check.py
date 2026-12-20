"""Generate 12 one-second stereo markers or check a decoded 48 kHz PCM16 WAV."""
import argparse, array, math, sys, wave, json
from pathlib import Path
FS=48000
F=(997,1499)
def generate(p):
    if p.exists(): raise FileExistsError(p)
    buf=array.array('h')
    for i in range(FS):
        # 250 ms lead, 500 ms tone, 250 ms rest. 5 ms linear fades.
        a=3276.7 * max(0,min(1,(i-12000)/240,(36000-i)/240))
        for freq in F: buf.append(round(a*math.sin(math.tau*freq*i/FS)))
    if sys.byteorder!='little': buf.byteswap()
    with wave.open(str(p),'wb') as f:
        f.setparams((2,2,FS,0,'NONE','not compressed'))
        for i in range(12): f.writeframesraw(buf.tobytes())

def check(p):
    with wave.open(str(p),'rb') as f:
        if (f.getnchannels(),f.getsampwidth(),f.getframerate())!=(2,2,FS):
            raise ValueError('decode to stereo PCM16 48000 Hz first')
        if f.getnframes() > FS*60: raise ValueError('check a segment up to 60s')
        x=array.array('h',f.readframes(f.getnframes()))
    if sys.byteorder!='little': x.byteswap()
    # The first threshold crossing locates each burst to about 1 ms.
    starts=[]; previous=-10000
    for i in range(0,len(x)-95,96):
        if max(map(abs,x[i:i+96]))>1000:
            if i//96-previous>100: starts.append(i//96)
            previous=i//96
    if len(starts)!=12: raise ValueError(f'expected 12 bursts, detected {len(starts)}')
    n=FS//5
    win=[.5-.5*math.cos(math.tau*i/n) for i in range(n)]
    kernels=[[w*complex(math.cos(math.tau*i*f/FS),math.sin(math.tau*i*f/FS))
              for i,w in enumerate(win)] for f in F]
    levels=[]; leakage=[]
    for t in starts:
        base=(t*48+4800)*2
        for ch in (0,1):
            buf=x[base+ch:base+ch+2*n:2]
            if len(buf)!=n: raise ValueError('truncated')
            db=[20*math.log10(max(1e-9,4*abs(sum(a*b for a,b in zip(buf,k)))/(n*32768))) for k in kernels]
            levels.append(db[ch]);leakage.append(db[1-ch]-db[ch])
    err=max(abs(t-starts[0]-i*1000) for i,t in enumerate(starts))
    good=err<=3 and max(abs(v+20) for v in levels)<=1 and max(leakage)<=-40
    print(json.dumps(dict(passed=good,starts_ms=starts,max_relative_error_ms=err,
                          level_range_dbfs=[round(min(levels),3),round(max(levels),3)],
                          worst_other_tone_dbc=round(max(leakage),2)),indent=2))
    if not good: raise SystemExit(1)

if __name__=='__main__':
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('verb',choices=['generate','check'])
    p.add_argument('file',type=Path)
    a=p.parse_args()
    (check if a.verb=='check' else generate)(a.file)
