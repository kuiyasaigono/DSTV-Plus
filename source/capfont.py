"""Pack a fixed Japanese caption atlas as 2-bit coverage, 16x16 per cell."""
from pathlib import Path
from PIL import ImageFont,Image,ImageDraw
import os,hashlib,struct
# Unicode text for the same JIS/ARIB slots used by the renderer.
# DRCS is bitmap-only and intentionally has no guessed reading.
def unicode_table():
    extra={0x7a50:'Ｈ',0x7a51:'Ｓ',0x7a52:'Ｐ',0x7a53:'Ｗ',0x7a54:'映',0x7a55:'手',
           0x7a56:'字',0x7a57:'双',0x7a59:'デ',0x7a5a:'Ｓ',0x7a5b:'二',0x7a5c:'多',
           0x7a5d:'解',0x7a5e:'Ｂ',0x7a5f:'Ｎ',0x7a60:'■',0x7a61:'●',0x7a66:'再',
           0x7a6b:'終',0x7a6a:'新',0x7a6c:'生',0x7a6d:'販',0x7a6e:'声',
           0x7c21:'→',0x7c22:'←',0x7c23:'↑',0x7c24:'↓',0x7c25:'●',0x7c26:'○',
           0x7d60:'☀',0x7d61:'☁',0x7d62:'☂',0x7d63:'雪'}
    slots=[chr(i) for i in range(32,127)]+['□']
    for i in range(33,127):
        for j in range(33,127):
            try:t=bytes([i+128,j+128]).decode('euc_jp')
            except UnicodeError:t=extra.get((i<<8)|j,'□')
            slots.append(t)
    return ''.join(slots).encode('utf-16-le')

def atlas():
    fontfile=Path(os.getenv('DSTV_JP','C:/Windows/Fonts/NotoSansJP-VF.ttf'))
    notice=Path('../font_license.txt').read_bytes()
    key=hashlib.sha256(fontfile.read_bytes()+notice+Path(__file__).read_bytes()).hexdigest()
    cache=Path('glyphs-'+key[:16]+'.bin')
    if cache.is_file() and cache.stat().st_size==(94*94+96)*64+len(notice):
        return cache.read_bytes()
    ft=ImageFont.truetype(str(fontfile),16)
    try:ft.set_variation_by_axes([530])
    except (OSError,AttributeError):pass
    def cell(t,ascii_char=False):
        im=Image.new('L',(16,16))
        a,_,b,_=ft.getbbox(t,anchor='ls')
        ImageDraw.Draw(im).text(((16-b-a)//2,13 if ascii_char else 14),t,font=ft,anchor='ls',fill=255)
        code=bytearray()
        src=im.tobytes()
        if not sum(src) and t not in (' ','　'):return None
        for n in range(0,len(src),4):
            code.append(sum(min(3,(x+38)//83)<<(2*i) for i,x in enumerate(src[n:n+4])))
        return bytes(code)
    missing=cell('□')
    data=bytearray()
    for k in range(32,128):
        data.extend(missing if k==127 else cell(chr(k),True) or missing)
    for t in unicode_table().decode('utf-16-le')[96:]:
        data.extend(missing if t=='□' else cell(t) or missing)
    assert len(data)==(94*94+96)*64
    data+=notice
    cache.write_bytes(data)
    return bytes(data)
if __name__=='__main__':print(len(atlas()))
