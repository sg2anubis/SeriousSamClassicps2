#!/usr/bin/env python3
"""Build sector-aligned PS2 music from the user's music GRO. Needs libsndfile.so.1."""
import ctypes as C
import sys, struct, tempfile, zipfile
from pathlib import Path

sf = C.CDLL('libsndfile.so.1')
class Info(C.Structure):
    _fields_=[('frames',C.c_longlong)]+[(n,C.c_int) for n in ('rate','channels','format','sections','seekable')]
sf.sf_open.argtypes=[C.c_char_p,C.c_int,C.POINTER(Info)]
sf.sf_open.restype=C.c_void_p
sf.sf_close.argtypes=[C.c_void_p]
for fun in [sf.sf_readf_short,sf.sf_writef_short]:
    fun.argtypes=[C.c_void_p,C.POINTER(C.c_short),C.c_longlong]
    fun.restype=C.c_longlong

def encode(tmp,raw):
    ogg=tmp/'input.ogg'
    ogg.write_bytes(raw)
    cfg=Info()
    src=sf.sf_open(bytes(ogg),16,C.byref(cfg))
    if not src: raise ValueError('invalid source')
    try:
        if cfg.channels!=2 or not 0<cfg.frames<48000*600: raise ValueError('invalid source layout')
        samples=(C.c_short*(2*cfg.frames))()
        frames=sf.sf_readf_short(src,samples,cfg.frames)
    finally: sf.sf_close(src)
    # Half-band low pass before 2:1 decimation. Keep lower-rate tracks unchanged.
    if cfg.rate>24000 and cfg.rate%2==0:
        decimate(samples,C.c_longlong(frames))
        frames//=2
        cfg.rate//=2
    wav=tmp/'output.wav'
    enc=Info(0,cfg.rate,2,0x10012,0,0)
    out=sf.sf_open(bytes(wav),32,C.byref(enc))
    if not out: raise ValueError('IMA encoder unavailable')
    try:
        if sf.sf_writef_short(out,samples,frames)!=frames: raise ValueError('short write')
    finally: sf.sf_close(out)
    w=wav.read_bytes()
    block=struct.unpack_from('<H',w,32)[0]
    off=w.index(b'data')+8
    data=w[off:off+struct.unpack_from('<I',w,off-4)[0]]
    assert block in (256,512,1024,2048) and len(data)%block==0 and frames<=len(data)//block*(block-7)
    return cfg.rate,frames,block,data

def run(source,dest):
    with tempfile.TemporaryDirectory() as temp, zipfile.ZipFile(source) as z, open(dest,'xb') as f:
        import subprocess
        global decimate
        lib=Path(temp)/'fir.so'
        subprocess.run(['cc','-O3','-shared','-fPIC','-x','c','-','-o',str(lib)],input=b"""
        #include <stdlib.h>
        void half(short *p,long long n){
          short *out=malloc(n*sizeof(short));
          if(!out) abort();
          for(long long i=0;i<n/2;++i) for(int c=0;c<2;++c){
            #define T(d) p[2*((2*i+(d)<0)?0:((2*i+(d)>=n)?n-1:2*i+(d)))+c]
            int v=(32*T(0)+19*(T(-1)+T(1))-3*(T(-3)+T(3))+32)>>6;
            out[i*2+c]=v>32767?32767:v< -32768?-32768:v;
          }
          for(long long i=0;i<n/2*2;++i) p[i]=out[i];
          free(out);
        }""",check=True)
        decimate=C.CDLL(str(lib)).half
        paths=[n for n in z.namelist() if n.lower().endswith('.ogg')]
        assert 0<len(paths)<=95
        f.write(struct.pack('<4sI',b'MUS1',len(paths)).ljust(12288,b'\0'))
        for i,path in enumerate(paths):
            raw=path.lower().replace(chr(92),'/').encode('ascii')
            assert len(raw)<96
            rate,frames,block,data=encode(Path(temp),z.read(path))
            if rate!=22050 or block!=2048 or frames<=0:
                raise ValueError(f'{path} has unsupported rate or block size')
            start=f.tell()
            f.write(data+b'\0'*(-len(data)%2048))
            end=f.tell()
            f.seek(8+i*128)
            f.write(struct.pack('<96s5I12x',raw,rate,frames,block,start//2048,(end-start)//2048))
            f.seek(end)
            print(path,rate,frames,block,len(data),flush=True)

if __name__=='__main__': run(*sys.argv[1:])
