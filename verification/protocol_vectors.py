"""Canonical revision 1 byte fixtures (SBIPC 1.0 cases 0-11, 1.1 transport cases appended). Offline snapshots only. Python 3.10+."""
from pathlib import Path
import argparse, struct, hashlib, json

HERE=Path(__file__).resolve().parent/'vectors'
HEADER,CAP,STRIDE=4096,256,4160
SIZE=HEADER+CAP*STRIDE
FIXED=struct.Struct('<8sHHIIIIHHII16sQ')
RECORD=struct.Struct('<QQQQII24x')
U64=struct.Struct('<Q')
assert FIXED.size==64 and RECORD.size==64 and SIZE==1069056

def pos(seq): return HEADER+(seq%CAP)*STRIDE
def u64(b,off): return U64.unpack_from(b,off)[0]
def put(b,off,val): U64.pack_into(b,off,val)
def sample(b,seq,first,frames,payload):
    off=pos(seq)
    RECORD.pack_into(b,off,seq,7,first,123456000+first*10000000//48000,frames,0)
    struct.pack_into('<'+'f'*len(payload),b,off+64,*payload)

def fixture():
    b=bytearray(SIZE)
    FIXED.pack_into(b,0,b'SBPCM001',1,0,HEADER,STRIDE,CAP,48000,2,1,1,1234,bytes(range(16)),10000000)
    for off,v in [(64,1),(72,123459999),(80,7),(128,257),(192,255)]: put(b,off,v)
    sample(b,255,0,3,[.25,-.5,0,.125,-1,1])
    sample(b,256,3,2,[.5,-.25,-.125,0])
    return b

def inspect(b):
    if len(b)!=SIZE: return 'extent'
    magic,major,minor,h,s,cap,hz,c,fmt,bus,pid,gen,freq=FIXED.unpack_from(b)
    if (magic,major,h,s,cap,c,fmt)!=(b'SBPCM001',1,HEADER,STRIDE,CAP,2,1) or minor not in (0,1): return 'format'
    if hz not in (44100,48000,96000) or bus!=1 or not pid or not any(gen) or freq!=10000000: return 'metadata'
    if u64(b,64)!=1 or not u64(b,80): return 'state'
    w,r=u64(b,128),u64(b,192)
    if r>w or w-r>CAP: return 'distance'
    expected=None
    for seq in range(r,w):
        a,e,f,q,n,flags=RECORD.unpack_from(b,pos(seq))
        if a!=seq or e!=u64(b,80) or flags: return 'record'
        if not 1<=n<=512: return 'length'
        if expected is not None and f!=expected: return 'gap'
        expected=f+n
    return 'ok'

def transport(b):
    # 1.1 transport word at 88 (docs/12): bit 0 known, bit 1 playing, bits 2-7 zero, count above.
    # A 1.0 header (minor 0) ignores its reserved bytes: unknown.
    if struct.unpack_from('<H',b,10)[0]<1: return 'unknown'
    flags=u64(b,88)&0xFF
    if flags&~3 or (flags&2 and not flags&1): return 'malformed'
    if not flags&1: return 'unknown'
    return 'playing' if flags&2 else 'stopped'

def patched(b,patches):
    t=bytearray(b)
    for off,width,value in patches: t[off:off+width]=value.to_bytes(width,'little')
    return t

def main():
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('--write',action='store_true',help='regenerate fixtures in vectors/')
    a=p.parse_args()
    if not __debug__: p.error('run without -O to enable the checks')
    b=fixture()
    cases=[('ok',None,0),('extent',-1,0),('format',8,2),('metadata',32,9),
           ('state',64,2),('distance',128,512),('distance',192,258),
           ('record',pos(255),256),('record',pos(256)+8,6),
           ('length',pos(256)+32,0),('length',pos(255)+32,513),
           ('gap',pos(256)+16,4)]
    tests=[]
    for i,(expected,offset,value) in enumerate(cases):
        t=bytearray(b)
        if offset==-1: t.pop()
        elif offset is not None:
            if offset in (8,32,pos(255)+32,pos(256)+32):
                struct.pack_into('<H' if offset==8 else '<I',t,offset,value)
            else: put(t,offset,value)
        width=0 if offset in (None,-1) else (2 if offset==8 else 4 if offset in (32,pos(255)+32,pos(256)+32) else 8)
        assert inspect(t)==expected,(i,inspect(t))
        tests.append(dict(id=i,offset=offset,width=width,value=value,expect=expected,
                          sha256=hashlib.sha256(t).hexdigest()))
    hb=123459999
    v11=[('ok','playing',[(10,2,1),(88,8,(3<<8)|3),(96,8,hb)]),
         ('ok','stopped',[(10,2,1),(88,8,(4<<8)|1),(96,8,hb)]),
         ('ok','unknown',[(10,2,1)]),
         ('ok','malformed',[(10,2,1),(88,8,2),(96,8,hb)]),
         ('ok','malformed',[(10,2,1),(88,8,(1<<8)|5),(96,8,hb)]),
         ('ok','unknown',[(10,2,0),(88,8,(3<<8)|3),(96,8,hb)]),
         ('format',None,[(10,2,2)])]
    for expected,tr,patches in v11:
        t=patched(b,patches)
        i=len(tests)
        assert inspect(t)==expected,(i,inspect(t))
        assert (transport(t) if expected=='ok' else None)==tr,(i,transport(t))
        tests.append(dict(id=i,offset=None,width=0,value=0,expect=expected,
                          sha256=hashlib.sha256(t).hexdigest(),
                          patches=[dict(offset=o,width=w,value=v) for o,w,v in patches],transport=tr))
    assert transport(b)=='unknown'
    state=struct.pack('<4sHHBB6x',b'SBST',1,16,1,0)
    spec={'name':'SBIPC 1.1','map_bytes':SIZE,'state_A_enabled_hex':state.hex(),
          'left':[.25,0,-1,.5,-.125],'right':[-.5,.125,1,-.25,0],'tests':tests}
    for name,data in [('wrap.bin',b),('cases.json',(json.dumps(spec,indent=2)+'\n').encode())]:
        path=HERE/name
        if a.write: path.write_bytes(data)
        assert path.read_bytes()==data,name
    print(f'PASS: {len(tests)} snapshot cases (12 at 1.0, {len(tests)-12} at 1.1), 5 stereo frames, slot 255 -> 0, state A.')
if __name__=='__main__': main()
