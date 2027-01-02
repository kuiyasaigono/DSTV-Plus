"""Read-only structure check for finalized DS-TV AV 1.9 to 1.24 AVI files.
Usage: python check_avi.py R000001.AVI [R000002.AVI ...]
No decoder required. This does not judge picture or sound quality.
"""
from pathlib import Path
from struct import unpack_from,pack
import sys

def require(test, where):
    if not test:
        raise ValueError("Invalid or unfinished recording at "+str(where))

def check(path):
    size=path.stat().st_size
    with path.open('rb') as f:
        h=f.read(512)
        def u(offset):return unpack_from('<I',h,offset)[0]
        require(len(h)==512 and h[:4]==b'RIFF' and h[8:12]==b'AVI ' and u(4)+8==size,'RIFF')
        n=u(48)
        require(1<=n<=18000 and u(56)==2 and u(140)==n and u(264)==n*3200,'timing')
        require(h[108:112]==b'vids' and (u(128),u(132))==(3200,47605),'video clock')
        if u(188)==0:
            require((u(176),u(180))==(256,144) and h[186:188]==b'\x10\x00','RGB555')
            tag,frame_bytes=b'00db',73728
        else:
            tag,frame_bytes=b'00dc',55296
            require((u(176),u(180),u(192))==(256,144,55296) and h[186:192]==b'\x0c\x00I420' and h[112:116]==b'I420','I420')
        require(h[232:236]==b'auds' and unpack_from('<HHIIHH',h,296)==(1,2,47605,190420,4,16),'PCM')
        require(h[508:512]==b'movi' and size==508+u(504)+8+n*32,'movi')
        idx=bytearray()
        frames=0
        for j in range(n):
            pos=f.tell()-508
            head=f.read(8)
            require(len(head)==8 and head[:4]==tag,f'video {j}')
            z=unpack_from('<I',head,4)[0]
            require(z in (0,frame_bytes) and (z or j),f'image size {j}')
            if z:frames+=1
            f.seek(z,1)
            require(f.read(8)==pack('<4sI',b'01wb',12800),f'audio {j}')
            f.seek(12800,1)
            require(f.read(8)==pack('<4sI',b'JUNK',488),f'padding {j}')
            f.seek(488,1)
            idx+=pack('<4sIII4sIII',tag,16 if z else 0,pos,z,b'01wb',16,pos+8+z,12800)
        require(f.read(8)==pack('<4sI',b'idx1',len(idx)) and f.read(len(idx))==idx and f.tell()==size,'index')
        return n,frames

if __name__=='__main__':
    if len(sys.argv)<2:sys.exit(__doc__)
    errors=0
    for name in sys.argv[1:]:
        try:
            n,v=check(Path(name))
            print(f'{name} OK  {n*3200/47605:.3f} s  {v} pictures  {n-v} held  {n*3200} stereo samples')
        except (OSError,ValueError) as e:
            errors+=1
            print(name, e)
    sys.exit(bool(errors))
