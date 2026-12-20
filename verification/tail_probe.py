"""Measure final-impulse retention under the proposed zero-pad policy."""
import argparse, ctypes as c, math, json
from clock_model import Native, Data

def probe(lib,fs,n):
    state=Native(lib)
    decoded=[]
    def feed(frames,impulse):
        c.memset(c.addressof(state.input),0,c.sizeof(state.input))
        if impulse: state.input[2*(frames-1)]=.1
        d=Data(c.addressof(state.input),c.addressof(state.output),frames,8192,
               0,0,0,48000/fs)
        code=state.lib.src_process(state.state,c.byref(d))
        if code or d.used!=frames or not 0<=d.made<=8192: raise RuntimeError((code,d.used,d.made))
        assert not any(state.output[1:d.made*2:2])
        decoded.extend(state.output[:d.made*2:2])
    try:
        feed(n,True)
        start=len(decoded)
        feed(math.ceil(.005*fs),False)
        end=len(decoded)
        feed(math.ceil(.020*fs),False)
        peak=max(abs(x) for x in decoded)
        energy=sum(x*x for x in decoded)
        later=sum(x*x for x in decoded[end:])
        assert peak>.025 and energy>0
        assert later/energy<1e-8
        return dict(hz=fs,frames=n,before=start,after=end,peak=round(peak,7),
                    energy_fraction_after_pad=later/energy)
    finally:
        state.close()

if __name__=='__main__':
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('--native',required=True,help='Trusted libsamplerate path or auto')
    args=p.parse_args()
    if not __debug__: p.error('run without -O to enable the checks')
    print(json.dumps([probe(args.native,fs,n) for fs in (44100,48000,96000)
                      for n in (1,64,512,2048)],indent=2))
