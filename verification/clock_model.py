"""Executable timing specification, Python 3.10+. No audio devices or IPC."""
import argparse, ctypes as c, ctypes.util, json, math, random, statistics
from pathlib import Path

class Data(c.Structure):
    _fields_ = [('input', c.c_void_p), ('output', c.c_void_p),
                ('n_in', c.c_long), ('cap', c.c_long),
                ('used', c.c_long), ('made', c.c_long),
                ('end', c.c_int), ('ratio', c.c_double)]

class Native:
    def __init__(self, filename):
        path = (ctypes.util.find_library('samplerate') if filename=='auto'
                else str(Path(filename).resolve(strict=True)))
        if not path: raise RuntimeError('libsamplerate unavailable')
        lib = self.lib = c.CDLL(path)
        lib.src_get_version.restype = c.c_char_p
        self.version = lib.src_get_version().decode()
        lib.src_new.argtypes = [c.c_int, c.c_int, c.POINTER(c.c_int)]
        lib.src_new.restype = c.c_void_p
        lib.src_delete.argtypes = [c.c_void_p]
        lib.src_delete.restype = c.c_void_p
        lib.src_process.argtypes = [c.c_void_p, c.POINTER(Data)]
        error = c.c_int()
        self.state = lib.src_new(1, 2, c.byref(error))  # SRC_SINC_MEDIUM_QUALITY
        if not self.state: raise RuntimeError(error.value)
        self.input = (c.c_float * (4096*2))()
        self.output = (c.c_float * (8192*2))()
        for n in range(4096):
            self.input[n*2] = math.sin(2*math.pi*n/64) * 0.1
    def convert(self, frames, ratio):
        assert 0 < frames <= 4096
        d = Data(c.addressof(self.input), c.addressof(self.output), frames, 8192,
                 0, 0, 0, ratio)
        code = self.lib.src_process(self.state, c.byref(d))
        if code or d.used != frames or not (0 <= d.made <= 8192):
            raise RuntimeError((code,d.used,d.made))
        return d.made
    def close(self): self.lib.src_delete(self.state)

def clamp(x, lo, hi): return max(lo, min(x, hi))

def run(fs, block, ppm, seconds, native=None, feedback=True):
    # Tick observations include bounded wake jitter and publication delay.
    rng = random.Random(731)
    depth = sent = 0
    frac = u = err = 0.0
    low, high, faults = 999999, 0, 0
    active = False
    history = []
    for tick in range(1, seconds*100+1):
        visible = tick/100 + rng.uniform(-.0025,.0015)
        total = math.floor(visible * fs * (1+ppm/1e6) / block)*block
        n = total-sent
        sent = total
        ratio = 48000/fs * (1-u/1e6)
        if n:
            if native:
                depth += native.convert(n,ratio)
            else:
                frac += n * ratio
                depth += math.floor(frac)
                frac -= math.floor(frac)
        if not active:
            if depth < 1920: continue
            active = True
        low, high = min(depth,low), max(depth,high)
        if depth < 480 or depth > 4800:
            faults += 1
            break
        err += .005 * ((depth-1920)-err)
        goal = clamp(2*err,-500,500) if feedback else 0
        u += clamp(goal-u,-2,2)
        if tick > seconds*100-3000: history.append(u)
        depth -= 480
    result = dict(hz=fs, block=block, ppm=ppm, sec=seconds, min_pre=low,
                  max_pre=high, faults=faults,
                  mean_last_30s_ppm=round(statistics.mean(history),2) if history and not faults else None)
    if feedback:
        assert active and not faults, result
        if seconds>=120: assert abs(result['mean_last_30s_ppm']-ppm) < 20, result
    return result

def main():
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('--native',metavar='PATH',help='Path to a trusted libsamplerate DLL, or auto for OS lookup')
    p.add_argument('--seconds',type=int,default=180)
    p.add_argument('--full',action='store_true')
    a=p.parse_args()
    if not __debug__: p.error('run without -O to enable the checks')
    if a.native is not None and not a.native.strip(): p.error('supply a library path or auto')
    if a.seconds < 120 or a.seconds > 3600: p.error('use 120..3600 seconds')
    cases = ([(fs,b,d) for fs in (44100,48000,96000) for b in (64,128,256,512)
              for d in (-250,-100,0,100,250)] if a.full else
             [(44100,512,-250),(48000,64,100),(48000,128,0),(96000,256,250)])
    rows=[]
    version='ideal fractional output model'
    for fs,b,d in cases:
        native=Native(a.native) if a.native else None
        try:
            if native: version=native.version
            rows.append(run(fs,b,d,a.seconds,native))
        finally:
            if native: native.close()
    control=run(48000,128,-250,360,feedback=False)
    assert control['faults']==1
    print(json.dumps(dict(engine=version,cases=rows,negative_control=control),indent=2))

if __name__=='__main__': main()
