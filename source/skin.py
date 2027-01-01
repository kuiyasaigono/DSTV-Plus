"""Adapt local UNSJ01 rev.0 graphics, glyphs, title audio and sound effects.
This is a data-only conversion. No executable code or raw sequence is copied.
DSTV_CARD can point to a private dump outside the source tree.
"""
import os,struct,pathlib
from pathlib import Path
if not os.environ.get('DSTV_CARD'):
 raise SystemExit('Set DSTV_CARD to the absolute path of your own UNSJ01 revision 0 file')
r=pathlib.Path(os.environ['DSTV_CARD']).read_bytes()
if len(r)!=8388608 or r[12:18]!=b'UNSJ01' or r[30]!=0:
 raise SystemExit('Set DSTV_CARD to the original UNSJ01 revision 0 DS TV file')
a,b,c,d=struct.unpack_from('<4I',r,64)
snd={}
i=a+8
while i<a+b and len(snd)<d//8 and r[i]:
 s=r[i+1:i+1+r[i]].decode('cp932','replace');i+=1+r[i]
 start,end=struct.unpack_from('<II',r,c+len(snd)*8)
 snd[s.split('_LZ')[0].replace('Scene','')]=r[start:end]
def lz(s):
 d=snd[s];n=int.from_bytes(d[1:4],'little');b=bytearray()
 if d[0]!=16:return d
 p=4
 while len(b)<n:
  flag=d[p];p+=1
  for k in range(8):
   if len(b)>=n:break
   if flag&(128>>k):
    h=d[p]*256+d[p+1];p+=2
    for _ in range(3+(h>>12)):b.append(b[-1-(h&4095)])
   else:b.append(d[p]);p+=1
 return bytes(b)

def narc(s):
 z=lz(s); off=z.index(b'GMIF')+8
 n=struct.unpack_from('<H',z,24)[0]
 return [z[off+x:off+y] for x,y in struct.iter_unpack('<II',z[28:28+n*8])]

from PIL import Image, ImageDraw
from functools import lru_cache
def pal(z):
 return [tuple((c>>n&31)*255//31 for n in (0,5,10))+(255 if i%16 else 0,) for i,c in enumerate(struct.unpack_from('<256H',z,40))]
def tile(img,d,ofs,pl,idx,x,y,fh=0,fv=0,alpha=True):
 if ofs+32>len(d):return
 for k in range(64):
  a=pl[16*idx+(d[ofs+k//2]>>((k&1)*4)&15)]
  if not alpha or a[3]:img.putpixel((x+((k%8)^fh),y+((k//8)^fv)),a if alpha else a[:3]+(255,))
@lru_cache(None)
def bg(scene,index=4):
 z=narc(scene)
 p=pal(z[1]);data=z[3][48:]
 img=Image.new('RGBA',(256,192))
 for i,v in enumerate(struct.unpack_from('<768H',z[index],36)):
  tile(img,data,(v&1023)*32,p,v>>12,i%32*8,i//32*8,7 if v&1024 else 0,7 if v&2048 else 0,False)
 return img
def cells(scene):
 z=narc(scene)
 if scene=='Title':z=z[:1]+z
 if scene.startswith('Game'):
  z=[z[1 if scene=='GameFire' else 0],z[0],z[6 if half(z[5],28)==4 else 5],z[-2],z[-1]]
 p=pal(z[0]);data=z[2][48:];n=z[-2]
 count,m,_,stride=struct.unpack_from('<HHII',n,24)
 a=48+(16 if m else 8)*count
 for i in range(count):
  size,_,off=struct.unpack_from('<HHI',n,48+(16 if m else 8)*i)
  items=[]
  for j in range(size):
   u,v,w=struct.unpack_from('<3H',n,a+off+6*j)
   x=(v+256)%512-256;y=(u+128)%256-128
   l=v>>14
   wi,hi=[[(8,8),(16,16),(32,32),(64,64)],[(16,8),(32,8),(32,16),(64,32)],[(8,16),(8,32),(16,32),(32,64)]][u>>14][l]
   items.append((x,y,wi,hi,w,v))
  if not items:yield Image.new('RGBA',(1,1));continue
  x0=min(k[0] for k in items);y0=min(k[1] for k in items)
  img=Image.new('RGBA',(max(k[0]+k[2] for k in items)-x0,max(k[1]+k[3] for k in items)-y0))
  for x,y,wi,hi,w,v in reversed(items):
   for j in range(hi//8):
    for k in range(wi//8):
     fh=bool(v&4096);fv=bool(v&8192)
     tile(img,data,32*(((w&1023)<<stride)+j*wi//8+k),p,w>>12,x-x0+(wi-8-8*k if fh else 8*k),y-y0+(hi-8-8*j if fv else 8*j),7*fh,7*fv)
  yield img

sd=snd['sound_data.sdat']
def word(d,n):return struct.unpack_from('<I',d,n)[0]
def half(d,n):return struct.unpack_from('<H',d,n)[0]
def chunk(d,n):
 k=word(d,n);return d[k:k+word(d,n+4)]
fat=chunk(sd,32)

fx=[chunk(sd,word(sd,32)+12+i*16) for i in range(word(fat,8))]

def rle(data):
 import itertools
 a=bytearray()
 for (v,),run in itertools.groupby(struct.iter_unpack('<H',data)):
  n=len(list(run))
  if n>2 or v==0:
   a.extend(struct.pack('<3H',0,n,v))
  else:a.extend(struct.pack('<H',v)*n)
 return a
def generate(out,defs,font):
 def put(label,im):
  if len(out)&3:out.extend(b'\0\0')
  defs.append(f'#define {label} {len(out)//2}')
  defs.append(f'#define {label}_W {im.width}')
  defs.append(f'#define {label}_H {im.height}')
  start=len(out)
  for a,b,c,d in struct.iter_unpack('4B',im.convert('RGBA').tobytes()):
   out.extend(struct.pack('<H',0 if d<80 else 0x8000|(a>>3)|((b>>3)<<5)|((c>>3)<<10)))
  if im.size==(256,192):out[start:]=rle(out[start:])
 def cut(m):return m.crop(m.getbbox())
 def paste(im,m,x,y):
  m=cut(m);im.paste(m,(x,y),m)
 tv=list(cells('TVProgram'));tt=list(cells('Title'))
 im=Image.new('RGBA',(32,16*13))
 for i,cell in enumerate(tv[17:30]):
  cell=cut(cell)
  im.paste(cell,((32-cell.width)//2,i*16+(16-cell.height)//2),cell)
 put('GENRE',im)
 m=Image.new('RGBA',(256,192),'#000000')
 paste(m,tt[22],14,42)
 paste(m,tt[3],158,30)
 paste(m,tt[27],113,76)
 paste(m,tt[8],160,102)
 put('HELLO',m)
 import handheld
 handheld.generate(out,defs)
 import panels
 panels.generate(out,defs)
 # Japanese labels in C use the same JIS indices as captions.
 import yanlines
 yanlines.generate(r)
 import tones
 tones.generate(out,defs)
 z=narc('FontLD12x')[0]
 offset=16;mp={}
 for _ in range(half(z,14)):
  if z[offset:offset+4]==b'PAMC':
   a,b,method=struct.unpack_from('<3H',z,offset+8)
   q=offset+20
   if method==2:
    for j in range(half(z,q)):
     k,v=struct.unpack_from('<HH',z,q+2+4*j);mp[k]=v
   else:
    for k in range(a,b+1):
     v=half(z,q)+(k-a) if method==0 else half(z,q+2*(k-a))
     if v!=65535:mp[k]=v
  offset+=word(z,offset+4)
 if len(out)%4:out.extend(b'\0\0')
 defs.append(f'#define FACE {len(out)//2}')
 codes={}
 for n in range(96+94*94):
  try:
   t=chr(n+32) if n<96 else bytes([(n-96)//94+161,(n-96)%94+161]).decode('euc_jp')
   k=int.from_bytes(t.encode('cp932'),'big')
   idx=mp[k]
   codes[t]=n
  except (UnicodeError,KeyError):idx=mp.get(0x81a0,31)
  assert 0<=idx<7111
  x=int.from_bytes(z[60+17*idx:77+17*idx],'big')>>4
  for j in range(11):out.extend(struct.pack('<H',(x>>((10-j)*12))&4095))
 src=Path(__file__).parent
 sources=[Path('region.h'),Path('yanlines.h')]
 if (src/'ui.py').is_file():sources+=[*src.glob('*.c'),*src.glob('*.inc'),src/'ui.py']
 labels=''.join(p.read_text('utf-8') for p in sources)
 keys=sorted(set(c for c in labels if ord(c)>127))
 if '字' in keys:print('UI missing:', ''.join(c for c in keys if c not in codes))
 Path('letter.h').write_text('static const struct {unsigned short ch,idx;} map[]={'+','.join('{%s,%d}'%(hex(ord(c)),codes.get(c,31)) for c in sorted(c for c in codes if ord(c)>127))+'};\n',encoding='ascii')
