"""Convert only events present in the supplied card. No external samples.
This small reader intentionally only handles commands in the selected cues.
"""
import struct
from pathlib import Path
from functools import lru_cache
import numpy as np
from skin import fx,half,word

def sequence(group,idx):
 z=fx[10+group] if group>=0 else fx[0]
 base=word(z,24)
 a=32+idx*12
 start=base+(word(z,a) if group>=0 else 0)
 tracks=[(0,start,0)]
 events=[];tempo=[(0,120)]
 while tracks:
  track,pc,tick=tracks.pop(0)
  calls=[];loops=[];wait=1
  def byte():
   nonlocal pc
   v=z[pc];pc+=1;return v
  def var():
   v=0
   while True:
    n=byte();v=v*128+(n&127)
    if n<128:return v
  def ptr():
   return base+byte()+(byte()<<8)+(byte()<<16)
  for _ in range(4000):
   if tick>640 and group>=0 and not (group==0 and idx==64):break
   cmd=byte()
   if cmd<128:
    vel=byte();d=var();events.append((tick,track,-1,(cmd,vel,d)))
    if wait:tick+=d
   elif cmd==0x80:tick+=var()
   elif cmd==0x81:events.append((tick,track,cmd,var()))
   elif cmd==0x93:tracks.append((byte(),ptr(),tick))
   elif cmd==0x94:pc=ptr()
   elif cmd==0x95:
    q=ptr();calls.append(pc);pc=q
   elif cmd==0xFD:pc=calls.pop()
   elif cmd==0xFC:
    p,n=loops.pop()
    if n!=1:loops.append((p,n-1));pc=p
   elif cmd==0xFF:break
   elif cmd in [0xFE,0xE0,0xE1,0xE3]:
    v=byte()+(byte()<<8)
    if cmd==0xE1:tempo.append((tick,v))
    if cmd==0xE3:events.append((tick,track,cmd,v))
   elif 0xC0<=cmd<=0xD6:
    v=byte()
    if cmd==0xc7:wait=v
    if cmd==0xd4:loops.append((pc,v))
    events.append((tick,track,cmd,v))
   else:raise ValueError(group,idx,hex(cmd),hex(pc-base))
  else:raise ValueError("infinite control loop")
 return sorted(events,key=lambda x:x[0]),sorted(tempo,key=lambda x:x[0]),z[a+6] if group>=0 else 127

ui=[64,*range(0,7),7,8,9,10,11,12,13,15,16,19,20,21,23,24,25,26,54,55,56,58,61,62,63,65,66,67,68,69,72,75]

step=(7,8,9,10,11,12,13,14,16,17,19,21,23,25,28,31,34,37,41,45,50,55,60,66,73,80,88,97,107,118,130,143,157,173,190,209,230,253,279,307,337,371,408,449,494,544,598,658,724,796,876,963,1060,1166,1282,1411,1552,1707,1878,2066,2272,2499,2749,3024,3327,3660,4026,4428,4871,5358,5894,6484,7132,7845,8630,9493,10442,11487,12635,13899,15289,16818,18500,20350,22385,24623,27086,29794,32767)
change=(-1,-1,-1,-1,2,4,6,8)
def unpack(raw):
 pred,idx=struct.unpack_from('<hH',raw); out=[]
 for b in raw[4:]:
  for code in [b&15,b>>4]:
   u=step[idx]
   diff=(u>>3)+(u>>2 if code&1 else 0)+(u>>1 if code&2 else 0)+(u if code&4 else 0)
   pred=max(-32767,min(32767,pred+(-diff if code&8 else diff)))
   idx=max(0,min(88,idx+change[code&7]));out.append(pred)
 return np.array(out,dtype=float)
def pack(vals):
 pred=0;idx=40;out=bytearray(struct.pack('<hH',pred,idx))
 for n,v in enumerate(vals.astype(int).tolist()):
  d=v-pred;code=8 if d<0 else 0;u=step[idx]
  d=abs(d);diff=u>>3
  for k in (4,2,1):
   if d>=u:d-=u;diff+=u;code|=k
   u>>=1
  pred=max(-32767,min(32767,pred+(-diff if code&8 else diff)))
  idx=max(0,min(88,idx+change[code&7]))
  if n%2:out[-1]|=code<<4
  else:out.append(code)
 out+=bytes((-len(out))%4)
 return bytes(out)

@lru_cache(None)
def wave(id):
 z=fx[14];p=word(z,60+4*id);fmt=z[p];loop=half(z,p+6)*4
 raw=z[p+12:p+12+loop+word(z,p+8)*4]
 assert fmt in [1,2]
 data=np.frombuffer(raw,dtype='<i2').astype(float) if fmt==1 else unpack(raw)
 return data,half(z,p+2),((loop//2 if fmt==1 else 2*loop-8) if z[p+1] else -1)
def fall(v):
 return (65535 if v==127 else 15360 if v==126 else (v*2+1 if v<50 else 7680//(126-v)))/1280*192
def render(group,index,sr):
 ev,tempos,vol=sequence(group,index)
 tempo=dict(tempos);assert len(tempo)==1
 tick=60/(48*tempo[0])
 bank=fx[12+max(group,0)]
 complete=group<0 or (group==0 and index==64)
 if complete:
  last=max(t+v[2] for t,tr,cmd,v in ev if cmd==-1)
  cap=last*tick+2.5
 else:cap=({10:.46,23:.4}.get(index,1.15) if group==0 else 1.7)
 size=round(sr*cap)
 stereo=group<0
 signal=np.zeros((size,2 if stereo else 1))
 settings=[{} for _ in range(16)]
 for start,tr,cmd,val in ev:
  st=settings[tr]
  if cmd>=0:
   st[cmd]=val;continue
  offset=round(tick*start*sr)
  if offset>=size:continue
  key,velocity,gate=val
  addr=word(bank,60+st.get(0x81,0)*4);p=addr>>8
  assert addr&255==1,(index,addr&255)
  data,freq,loop=wave(half(bank,p))
  root=bank[p+4]
  a,d,s,r=[st.get(208+j,bank[p+5+j]) for j in range(4)]
  span=round(gate*tick*sr) if gate else size
  tail=max(round(.002*sr),round(80*sr/fall(r)))
  length=min(size-offset,span+tail)
  if loop<0:length=min(length,int((len(data)+2)*sr/freq*2**((root-key+st.get(197,2))/12)))
  # Apply volume, pan and bends that occur while a voice is sounding.
  def curve(op,initial):
   points=[(0,st.get(op,initial))]
   for t,c,o,v in ev:
    j=round((t-start)*tick*sr)
    if j>=length:break
    if j>0 and c==tr and o==op:points.append((j,v))
   if len(points)==1:return points[0][1]
   return np.repeat([v for j,v in points],np.diff([j for j,v in points]+[length]))
  pos=np.arange(length);bend=(curve(196,0)+128)%256-128
  stride=(freq/sr)*2**((key-root+bend*st.get(197,2)/128)/12)
  phase=pos*stride if np.isscalar(stride) else np.cumsum(stride)-stride[0]
  if loop>=0:
   assert 0<=loop<len(data)
   phase=np.where(phase>=len(data),loop+(phase-loop)%(len(data)-loop),phase)
  sample=np.interp(phase,np.arange(len(data)),data,right=0)
  attack=0 if a==127 else .0052*max(1,(127-a)/5)
  env=np.ones(length)
  if attack:env*=np.minimum(1,pos/(attack*sr))
  if s<127:env*=np.maximum((s/127)**2,10.**(-np.maximum(0,pos/sr-attack)*fall(d)/20))
  env*=np.maximum(0,1-np.maximum(0,(pos-span)/tail))**3
  tone=sample*env*(velocity/127.)**2*(curve(193,127)/127.)**2
  if stereo:
   pan=curve(192,bank[p+9])/127
   signal[offset:offset+length,0]+=tone*np.sqrt(1-pan)
   signal[offset:offset+length,1]+=tone*np.sqrt(pan)
  else:signal[offset:offset+length,0]+=tone
 peak=np.abs(signal).max()
 assert peak>1,(group,index)
 if complete:
  # Keep the source's last gated voice and its release. The title's
  # visible duration is determined from the final encoded sample count.
  active=np.flatnonzero(np.max(np.abs(signal),axis=1)>peak*.00025)
  assert active[-1]<size-sr//80
  end=max(round(last*tick*sr),active[-1]+1)+sr//20
 else:end=min(size,np.nonzero(np.max(np.abs(signal),axis=1)>peak*.001)[0][-1]+round(.003*sr))
 signal=signal[:end]*(27500/peak)*min(1,(vol/100)**.65)
 fade=min(len(signal),round(sr*(.002 if complete else .008)))
 signal[-fade:]*=np.linspace(1,0,fade)[:,None]
 return signal

def generate(out,defs):
 start=len(out)
 table=['/* In-memory one-shot audio, offsets in halfwords. */',
 'static const struct { unsigned pos,len; unsigned short timer,gain; } cues[132]={']
 # 1 and 2 are conventional button/back. The remaining slots use the
 # supplied sequence ID plus a bank offset. 130/131 form a stereo pair.
 for group,ids in ((0,ui),(1,range(31)),(-1,[0])):
  for i in ids:
   sr=24000 if group<0 else 16384
   data=render(group,i,sr)
   for j,channel in enumerate(data.T):
    raw=pack(channel)
    if len(out)%4:out.extend(bytes(2))
    if group<0 and j==0:
     frames=5+int(np.ceil((len(raw)-4)*2*60*round(16756991/sr)/16756991))
     defs.append(f'#define TITLE_FRAMES {frames}u')
     print("title",round(len(channel)/sr,3),"seconds",frames,"frames")
    no=130+j if group<0 else (96+i if group else (i if i in [1,2] else 5+i))
    gain=745 if group<0 else 300 if group else 830 if i in (10,1) else 470
    table.append('[%d]={%d,%d,%d,%d},'%(no,len(out)//2,len(raw)//4,round(16756991/sr),gain))
    out.extend(raw)
 Path("cues.h").write_text('\n'.join(table+['};','']),encoding='ascii')
 print("cue bank bytes",len(out)-start)
