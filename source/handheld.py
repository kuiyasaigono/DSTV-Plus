from skin import narc,cells,struct,word,half,pal,r
import skin
from PIL import Image,ImageDraw
from pathlib import Path
games=['Fire','Flagman','Lion','Judge','Octopus','Parachute']
def game(id):
 scene='Game'+id
 z=narc(scene)
 a=0 if id=='Fire' else 1
 b=5 if half(z[5],28)==4 else 6
 v=z[b][48:]; data=z[7][36:]
 palette=[tuple((c>>s&31)*255//31 for s in (0,5,10)) for c in struct.unpack_from('<256H',z[a],40)]
 im=Image.new('RGB',(256,192))
 for i in range(768):
  t=data[i] if len(data)==1024 else half(data,2*i)&1023
  for j in range(64):
   im.putpixel((8*(i%32)+(j%8),8*(i//32)+j//8),palette[v[t*64+j]])
 return im, list(cells(scene))
import unicodedata
def regiondata():
 z=r[0x4000:]
 def unpack(fmt,offset):
  *a,v=struct.unpack_from(fmt,z,offset)
  return a,unicodedata.normalize('NFKC',v.split(b'\x00')[0].decode('cp932'))
 def row(i):return unpack('<HBB24s',0x15e52c+28*i)
 def city(i):return unpack('<12H16s',0x15d924+40*i)
 def pref(i):return unpack('<8H10s',0x15d45c+26*i)
 return row,city,pref
row,city,pref=regiondata()

def regions():
 import json
 q=lambda t:json.dumps(t,ensure_ascii=False)
 rows=['/* Personal receiver presets, extracted locally at build time. */',
 'typedef struct {const char *pref,*name;unsigned char ch[13];const char *labels[13];} LocalArea;',
 '#define SKYTREE 13u','#define NUM_AREAS 77u','static const LocalArea localities[NUM_AREAS]={']
 areas=[]
 for i in range(47):
  ids,name=pref(i)
  ids=[j for j in ids if j!=65535]
  ids+= {0:[1,2,3,4,5,6],1:[74],13:[69],35:[56]}.get(i,[])
  for a in ids:
   ids2,place=city(a)
   if a==13:place='東京スカイツリー'
   areas.append(a)
   channels=[0]*13;labels=['']*13
   for j in ids2:
    if j in [65535,7]:continue
    (_,ch,k),label=row(j)
    if j==114:ch=16
    label={0:'NHK総合',1:'Eテレ',2:'日テレ',4:'フジTV',5:'テレ朝',6:'テレ東',114:'TOKYO MX'}.get(j,label.split('・')[0].replace('NHK教育','Eテレ'))
    assert 13<=ch<=62 and 1<=k<=12 and not channels[k] and ch not in channels
    channels[k]=ch;labels[k]=label
   assert any(channels)
   if a==13:assert channels==[0,27,26,0,25,24,22,23,21,16,0,0,0]
   rows.append('[%d]={%s,%s,{%s},{%s}},'%(a,q(name),q(place),','.join(map(str,channels)),','.join(map(q,labels))))
 assert sorted(areas)==list(range(77))
 rows.extend(['};','static const unsigned char geographical[NUM_AREAS]={'+','.join(map(str,areas))+'};'])
 Path('region.h').write_text('\n'.join(rows)+'\n',encoding='utf-8')
def anim(s):
 a=narc(s)[-1];n,k,b,c,d=struct.unpack_from('<HHIII',a,24)
 for i in range(n):
  count,loop,ty,mode,off=struct.unpack_from('<HHIII',a,24+b+i*16)
  ticks=[]
  for j in range(count):
   ofs,dur=struct.unpack_from("<IH",a,24+c+off+j*8)
   idx=half(a,24+d+ofs)
   ticks.append((idx,dur))
  yield ty,mode,loop,ticks
def offsets(s):
 n=narc(s)[-2];count,m=struct.unpack_from('<HH',n,24)
 for i in range(count):
  a=48+(16 if m else 8)*count
  size,_,off=struct.unpack_from('<HHI',n,48+(16 if m else 8)*i)
  xy=[((v+256)%512-256,(u+128)%256-128) for u,v,w in struct.iter_unpack('<3H',n[a+off:a+off+6*size])]
  yield (min(x for x,y in xy),min(y for x,y in xy)) if xy else (0,0)
def sequences(out,defs,table):
 # Frame IDs, durations, and all sprite registration points come from
 # the source NARCs. Keep the noise texture indexed (4 bits per pixel).
 for s,inds in (('Title',range(9)),('Channel',[33,41,42,43,44,45,46]),('GWMenu',[10,11,12,13,14,15,17,19])):
  data=list(anim(s))
  for i in inds:
   seq=data[i][3];values=[str(a) for a,b in seq for _ in range(b)]
   assert 0<len(values)<=256
   table.append('static const unsigned char %s_%02d[]={%s};'%(s,i,','.join(values)))
 ims=list(cells('Title'))
 colors=sorted(set(c for im in ims[:3] for c in im.getdata()))
 assert len(colors)<=16
 lut={c:i for i,c in enumerate(colors)}
 if len(out)%4:out.extend(bytes(2))
 defs.append('#define SNOW %d'%(len(out)//2))
 for a,b,c,d in colors+[(0,0,0,0)]*(16-len(colors)):
  out.extend(struct.pack('<H',0x8000 if d==0 else 0x8000|(a>>3)|((b>>3)<<5)|((c>>3)<<10)))
 for im in ims[:3]:
  vals=[lut[c] for c in im.crop((16,0,272,112)).getdata()]
  out.extend(bytes(a|(b<<4) for a,b in zip(vals[::2],vals[1::2])))

def generate(out,defs):
 regions()
 start=len(out)
 table=['typedef struct {unsigned offset;unsigned short width,height;short x,y;} LCDCell;',
 'static const LCDCell art[9][72]={']
 for i,name in enumerate(games+['GWMenu','Title','Channel']):
  if i<6:
   bg,parts=game(name)
   # Native 8-bit background index and DS palette, only visible rows.
   im=bg.crop((0,0,256,160))
   if len(out)%4:out.extend(bytes(2))
   defs.append('#define LCD_%s %d'%(name.upper(),len(out)//2))
   begin=len(out)
   colors=sorted(set(im.getdata()))
   assert len(colors)<=256
   lookup={c:j for j,c in enumerate(colors)}
   for a,b,c in colors+[(0,0,0)]*(256-len(colors)):
    out.extend(struct.pack('<H',0x8000|(a>>3)|((b>>3)<<5)|((c>>3)<<10)))
   out.extend(bytes(lookup[c] for c in im.getdata()))
   from panels import encode
   bg=bytes(out[begin:])
   assert len(bg)==41472
   packed=encode(bg)
   defs.append('#define LCD_%s_WORDS %d'%(name.upper(),len(packed)//2))
   out[begin:]=packed
  else:parts=list(cells(name))
  origin=list(offsets(('Game'+name) if i<6 else name))
  table.append('{')
  for j,m in enumerate(parts):
   if i==6 or i==8:continue
   if i==7 and j<3:continue
   if i==8 and j not in (6,8,10,12,14,16,42,43,51,52):continue
   if not m.getbbox():continue
   ax,ay=origin[j];ax+=m.getbbox()[0];ay+=m.getbbox()[1]
   m=m.crop(m.getbbox())
   if (m.width>150 or m.height>140) and m.height>12:
    if i!=7:continue
   table.append('[%d]={%d,%d,%d,%d,%d},'%(j,len(out)//2,m.width,m.height,ax,ay))
   # One word for a blank run, two for a solid run, ordinary pixels
   # have their high bit set. Split runs to keep decoding bounded.
   import itertools
   data=[0 if d<80 else 0x8000|(a>>3)|((b>>3)<<5)|((c>>3)<<10) for a,b,c,d in struct.iter_unpack('4B',m.tobytes())]
   for v,group in itertools.groupby(data):
    count=len(list(group))
    while count:
     n=min(count,16383);count-=n
     out.extend(struct.pack('<H',n) if not v else struct.pack('<HH',0x4000|n,v) if n>2 else struct.pack('<H',v)*n)
  table.append('},')
 table.append('};')
 sequences(out,defs,table)
 # Use the card's end-button flash sequence for each LCD.
 returns=[]
 for name,i in zip(games,(18,20,30,22,33,19)):
  timing=list(anim("Game"+name))[i][3]
  seq=[k for k,t in timing for _ in range(t)]
  assert len(seq)==10
  returns.append('{'+','.join(map(str,seq))+'}')
 table.append("static const unsigned char endBlink[6][10]={"+','.join(returns)+"};")
 Path('gameart.h').write_text('\n'.join(table)+'\n',encoding='ascii')
 print('LCD and title bytes',len(out)-start)
