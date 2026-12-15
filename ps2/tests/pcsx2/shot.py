import ctypes as c,struct,zlib,sys
x=c.CDLL('libX11.so.6');P=c.c_void_p
x.XOpenDisplay.restype=P
d=P(x.XOpenDisplay(None));assert d
x.XGetImage.restype=P
img=P(x.XGetImage(d,x.XDefaultRootWindow(d),0,0,640,480,c.c_ulong(-1),2));assert img
b=c.string_at(P.from_address(img.value+16),640*480*4)
def chunk(t,data):
 return struct.pack('>I',len(data))+t+data+struct.pack('>I',zlib.crc32(t+data))
rgb=bytearray(640*480*3)
for k in range(3):rgb[k::3]=b[2-k::4]
raw=b''.join(b'\0'+rgb[i:i+1920] for i in range(0,len(rgb),1920))
open(sys.argv[1],'wb').write(b'\x89PNG\r\n\x1a\n'+chunk(b'IHDR',struct.pack('>IIBBBBB',640,480,8,2,0,0,0))+chunk(b'IDAT',zlib.compress(raw))+chunk(b'IEND',b''))
