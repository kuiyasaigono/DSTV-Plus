"""Assemble full-resolution UNSJ01 menu layers and cell animations.
The in-memory atlas is shared across all four designs. Identical tiles
and identical maps are stored once. All offsets are in 16-bit words.
"""
import struct, itertools
from array import array
from pathlib import Path
from functools import lru_cache
from PIL import Image,ImageDraw
import skin
from skin import narc,pal,tile,cells
from handheld import anim,offsets as cell_offsets
def raw(s,pp=0):
 z=narc(s)
 p=[x for x in z if x[:4]==b'RLCN']
 g=[x for x in z if x[:4]==b'RGCN']
 c=[x for x in z if x[:4]==b'RECN']
 n=[x for x in z if x[:4]==b'RNAN']
 b=[x for x in z if x[:4]==b'RCSN']
 pal=p[pp]
 if s=='TVYan':g=g[::-1]
 if s=="AreaMain":g=[g[0],g[1]]
 return [pal,p[1 if len(p)>1 else 0],g[0],g[1],*b,c[0],n[0]]
def rawcells(s,pp=0):
 skin.narc=lambda q:raw(q,pp)
 try:return list(cells(s))
 finally:skin.narc=narc
def fullbg(s,pp=1,overlay=True):
 z=raw(s)
 p=pal(narc(s)[pp]);data=z[3][48:];im=Image.new('RGBA',(256,192))
 for index in ([4,5] if overlay else [4]):
  for i,v in enumerate(struct.unpack_from('<768H',z[index],36)):
   tile(im,data,(v&1023)*32,p,v>>12,i%32*8,i//32*8,7 if v&1024 else 0,7 if v&2048 else 0,index==5)
 return im

def encode(raw):
 # Aligned word copies and backward references, with literal blocks.
 v=memoryview(raw).cast('H')
 n=len(v);index={};i=0;result=array('H')
 def literals(a,b):
  while a<b:
   count=min(b-a,32767)
   result.append(count)
   result.frombytes(raw[a*2:(a+count)*2])
   a+=count
 a=0
 while i+3<=n:
  key=v[i]|(v[i+1]<<16)|(v[i+2]<<32)
  j=index.get(key,-65536);index[key]=i
  if i-j>65535:
   i+=1;continue
  length=3
  while length<32767 and i+length<n and v[j+length]==v[i+length]:length+=1
  literals(a,i)
  result.append(length|32768);result.append(i-j)
  i+=length;a=i
 literals(a,n)
 return result.tobytes()

def generate(out,defs):
 refs=[{} for _ in range(4)];sprites=[];tiles={};reuse={}
 def img(m):
  w,h=m.size
  data=m.convert("RGBA").tobytes()
  k=(w,h,data)
  if k in reuse:return reuse[k]
  if not m.getbbox():return 0
  a=array("H",[w,h])
  for y in range(0,h,8):
   for x in range(0,w,8):
    block=m.crop((x,y,x+8,y+8)).tobytes()
    if block not in tiles:tiles[block]=len(tiles)
    a.append(tiles[block])
  result=len(sprites)+1
  sprites.append(a.tobytes());reuse[k]=result
  return result
 def clip(m):return m.crop(m.getbbox()) if m.getbbox() else Image.new('RGBA',(1,1))
 variants=['','2','3','4']
 loops=[];extras=[]
 for t,suffix in enumerate(variants):
  entries=refs[t]
  def group(label,items):
   entries[label]=[img(x) for x in items]
  def single(label,m):group(label,[m])
  name="Channel"+suffix
  ch=rawcells(name)
  seq=list(anim(name))
  def get(i):return ch[seq[i][3][0][0]]
  def selected(s,ids):
   return [clip(s[j]) if j in ids else Image.new('RGBA',(1,1)) for j in range(len(s))]
  m=fullbg(name)
  single("SK_DIAL",m)
  if t==3:single("SK_DUSK",fullbg(name,2))
  else:single("SK_DUSK",m)
  group("SK_CTRL",[clip(get(i)) for i in range(35,41)])
  group("SK_PRESS",[clip(ch[seq[i][3][0][0]]) for i in range(41,47)])
  group("SK_ANT",[clip(get(i)) for i in range(5,12)])
  single("SK_LIT",clip(get(47)))
  group("SK_NUM",[clip(get(i)) for i in range(20,32)])
  group("SK_CLOCK",[clip(ch[i]) for i,_ in seq[32][3]][:10])
  group("SK_WEEK",[clip(ch[i]) for i,_ in seq[34][3]][:7])
  group("SK_COLON",[clip(ch[i]) for i,_ in seq[33][3]][:3])
  timing=seq[4][3]
  frames=sorted(set(i for i,_ in timing))
  group("SK_POINTER",[clip(ch[i]) for i in frames])
  loops.append([frames.index(i) for i,dur in timing for _ in range(dur)])
  opt=rawcells('Option'+suffix)
  tools=rawcells('Tools'+suffix)
  design=rawcells('DesignMenu'+suffix)
  sound=rawcells('SoundOption'+suffix)
  video=rawcells('ImageOption'+suffix)
  guide=rawcells('TVProgram'+suffix)
  gw=rawcells('GWMenu'+suffix)
  for title,source in [('SET','Option'),('TOOL','Tools'),('THEME','DesignMenu'),('VIEW','ImageOption'),('GUIDE','TVProgram'),('GAME','GWMenu'),('SOUND','SoundOption')]:
   single("BG_"+title,fullbg(source+suffix))
  group('SK_OPTIONS',selected(opt,[0,1,2,4,6,8,10]))
  group('SK_TOOLS',selected(tools,[0,4,6,8,10,12,14]))
  group('SK_THEMES',selected(design,[4,6,8,10,11,12]))
  group('SK_SOUND',selected(sound,[3,4,5,6,7,8,9,17,18,19,20,21,22,23,24,25]))
  group('SK_VIDEO',selected(video,[4,5,6,9,10,12,13,14,15,16,18,19,24,25,26,27]))
  group('SK_INFO',selected(guide,[3,4,6]))
  group('SK_GAME',selected(gw,[1,2,3,6,9,11,13,15,17,19,21,22,23,24,25,26,27,29,30,32]))
  # Use the original INFO blank button for the additional app actions.
  extra=clip(guide[3])
  # Store the original button with the centre columns extended as needed.
  button=Image.new('RGBA',(52,34))
  button.paste(extra.resize((52,34),Image.Resampling.NEAREST))
  single('SK_BUTTON',button)
  if t==3:
   for title,source in [('SET','Option'),('TOOL','Tools'),('THEME','DesignMenu'),('VIEW','ImageOption'),('GUIDE','TVProgram'),('GAME','GWMenu'),('SOUND','SoundOption')]:
    extras.append(img(fullbg(source+suffix,2)))
 # Screens that have a single visual style.
 extrasets={}
 def common(key,ims):
  ids=[img(m) for m in ims];extrasets[key]=ids
 trip=rawcells('Trip')
 common('SK_TRIP',selected(trip,[5]+list(range(56,103))))
 pos=list(cell_offsets('Trip'))
 def anchor(i):
  a,b=pos[i];x,y,xx,yy=trip[i].getbbox()
  return 10+112+a+x+(xx-x)//2,21+59+b+y+(yy-y)//2
 coords=[anchor(i) for i in range(56,103)]
 common('SK_REST',selected(rawcells('TuboMenu'),[1,2,3,5,7,9,11,13,15]))
 common('SK_FIGURE',selected(rawcells('Tubo'),[74,75,76,77,78,79,80,81]))
 common('SK_PEN',selected(rawcells('Memo'),[52,53,54,56,57,58,59,61,62,63,64,65,66]))
 common('SK_LOG',selected(rawcells('CaptionLog'),[8,9,10,11,12]))
 friends=rawcells('TVYan');data=list(anim('TVYan'));timings=[]
 origins=list(cell_offsets("TVYan"))
 for ty,mode,loop,timing in data:
  assert ty==65536 and mode in (1,2) and loop==0
  frames=[]
  for k,duration in timing:
   m=friends[k]
   l,t,_,_=m.getbbox() or (0,0,1,1)
   x,y=origins[k]
   frames.append((img(clip(m)),duration,x+l,y+t))
  timings.append((mode,frames))
 # Table mapping variable-length groups to slots with the same index in each design.
 slots=[];current=0
 for label in refs[0]:
  length=max(len(e[label]) for e in refs)
  defs.append("#define %s %d"%(label,current))
  current+=length
  for e in refs:e[label]+=[0]*(length-len(e[label]))
 for e in refs:slots.extend(itertools.chain.from_iterable(e.values()))
 defs.append("#define SK_STRIDE %d"%current)
 for name,ids in extrasets.items():
  defs.append("#define %s %d"%(name,len(slots)));slots+=ids
 defs.append("#define SK_NIGHT %d"%len(slots));slots+=extras
 assert len(tiles)<65535
 print("panel tiles",len(tiles),"images",len(sprites),"references",len(slots))
 payload=bytearray()
 for block in tiles:
  payload.extend(array('H',(0 if d<80 else 0x8000|(r>>3)|((g>>3)<<5)|((b>>3)<<10) for r,g,b,d in struct.iter_unpack('4B',block))).tobytes())
 offsets=[0]
 for item in sprites:
  offsets.append(len(payload)//2);payload.extend(item)
 packed=encode(payload)
 if len(out)%4:out.extend(b'\0\0')
 defs.extend(["#define SK_PACK %d"%(len(out)//2),"#define SK_PACK_WORDS %d"%(len(packed)//2),"#define SK_RAM %d"%len(payload)])
 out.extend(packed)
 print('UI unpacked',len(payload),'packed',len(packed))
 def arr(name,values,kind='unsigned short'):
  return 'static const '+kind+' '+name+'[]={'+','.join(map(str,values))+'};'
 tab=[arr('pictureOffset',offsets,'unsigned'),arr('tileID',slots)]
 for i,seq in enumerate(loops):
  tab.append(arr("cursor%d"%i,seq,'unsigned char'))
 tab.append('static const unsigned char *const cursors[]={cursor0,cursor1,cursor2,cursor3};')
 tab.append(arr("cursorTicks",list(map(len,loops))))
 steps=[];ranges=[]
 for mode,seq in timings:
  elapsed=0;first=len(steps)
  for ident,duration,x,y in seq:
   elapsed+=duration
   steps.append((ident,elapsed,x,y))
  ranges.append((first,len(steps)-1,elapsed,mode==2))
 assert len(steps)<65536 and all(0<s[1]<65536 for s in steps)
 tab.append('static const struct YanPose {unsigned short art,end;short x,y;} poses[]={'+','.join('{%d,%d,%d,%d}'%s for s in steps)+'};')
 tab.append('static const struct YanAct {unsigned short first,last,period,loop;} acts[]={'+','.join('{%d,%d,%d,%d}'%s for s in ranges)+'};')
 tab.append('static const unsigned char mapXY[47][2]={'+','.join('{%d,%d}'%(x,y) for x,y in coords)+'};')

 Path('panels.h').write_text('\n'.join(tab)+'\n',encoding='ascii')
