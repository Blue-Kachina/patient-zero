"""Canonical revision 1 byte fixtures. Offline snapshots only. Python 3.10+."""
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
    if (magic,major,minor,h,s,cap,c,fmt)!=(b'SBPCM001',1,0,HEADER,STRIDE,CAP,2,1): return 'format'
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
    state=struct.pack('<4sHHBB6x',b'SBST',1,16,1,0)
    spec={'name':'SBIPC 1.0','map_bytes':SIZE,'state_A_enabled_hex':state.hex(),
          'left':[.25,0,-1,.5,-.125],'right':[-.5,.125,1,-.25,0],'tests':tests}
    for name,data in [('wrap.bin',b),('cases.json',(json.dumps(spec,indent=2)+'\n').encode())]:
        path=HERE/name
        if a.write: path.write_bytes(data)
        assert path.read_bytes()==data,name
    print('PASS: 12 snapshot cases, 5 stereo frames, slot 255 -> 0, state A.')
if __name__=='__main__': main()
