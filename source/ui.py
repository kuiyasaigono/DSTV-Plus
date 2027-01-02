"""Build DS RGB555 screens, text strips and an original 16-colour icon."""
from pathlib import Path
from PIL import Image, ImageFont, ImageDraw
from functools import lru_cache
import os,struct
dst=Path('ui.bin')
out=bytearray()
defs=[]
dark='#000000'
blue='#133754'
green='#63ffc1'
white='#ffffff'
pale='#b1ccd8'
light='#edf4f5'
ink='#122e42'
teal='#006965'
muted='#456476'
amber='#ffca6c'
red='#ff9a89'

@lru_cache(maxsize=None)
def font(sz,bold=False,mono=False):
    key='MONO' if mono else 'BOLD' if bold else 'REG'
    filename='consolab.ttf' if mono else 'meiryob.ttc' if bold else 'meiryo.ttc'
    return ImageFont.truetype(os.environ.get('DSTV_'+key,'C:/Windows/Fonts/'+filename),sz)
def panel(w,h,bg):
    global im,d
    im=Image.new('RGB',(w,h),bg)
    d=ImageDraw.Draw(im)
def label(x,y,t,s,col,b=False,m=False,anchor='lm'):
    f=font(s,b,m)
    box=d.textbbox((x,y),t,font=f,anchor=anchor)
    assert box[0]>=0 and box[2]<=im.width and box[1]>=0 and box[3]<=im.height, (t,box)
    d.text((x,y),t,font=f,anchor=anchor,fill=col)
def rect(x,y,w,h,c,r=0):
    d.rounded_rectangle((x,y,x+w-1,y+h-1),r,fill=c)
def pixels(image):
    return image.get_flattened_data() if hasattr(image,'get_flattened_data') else image.getdata()
def save(name):
    defs.append(f'#define {name} {len(out)//2}')
    for r,g,b in pixels(im):
        out.extend(struct.pack('<H',0x8000|(b>>3)<<10|(g>>3)<<5|(r>>3)))
    im.save(name+'.png')
def logo(x,y):
    d.line([(x+4,y),(x+11,y+6),(x+18,y)],fill=green,width=2)
    rect(x,y+5,23,17,green,4)
    rect(x+3,y+8,14,11,dark,2)
    rect(x+19,y+9,2,3,dark,1)
    d.line([(x+5,y+15),(x+8,y+15),(x+10,y+11),(x+12,y+16),(x+15,y+13)],fill=green,width=1)

panel(32,32,dark)
logo(4,5)
# A white plus in the TV badge, drawn at the native 32 x 32 resolution.
d.ellipse((16,16,31,31),fill=dark)
d.ellipse((18,18,30,30),fill='#ef493e')
d.rectangle((23,20,25,28),fill=white)
d.rectangle((20,23,28,25),fill=white)
icon=im.quantize(colors=15,dither=Image.Dither.NONE)
# Index 0 is transparent. Reserve it for the rounded corners.
idx=Image.new('P',(32,32))
idx.putpalette([248,0,248]+icon.getpalette()[:45]+[0]*(768-48))
idx.putdata([a+1 for a in pixels(icon)])
for x,y in [(0,0),(0,1),(1,0),(0,31),(0,30),(1,31),(31,0),(31,1),(30,0),(31,31),(31,30),(30,31)]:
    idx.putpixel((x,y),0)
idx.save('icon.bmp')



states=[
 ('アンテナを伸ばしてください','A で選局   X で自動検索',green),
 ('カードの動作を確認中','通常通信モードで応答を確認しています',green),
 ('DSテレビを照合中','初期化データを読み取っています',green),
 ('受信機を初期化中','カードを抜かないでください',green),
 ('受信機に転送中','初期化が終わるまでお待ちください',green),
 ('選局中','準備中は別の局を経由します',green),
 ('再生を準備中','映像と音声のデータを確認しています',green),
 ('両方のデータに変化あり','映像・音声の候補です。再生は未確認です',green),
 ('取得の判定を保留','受信状態またはデータの変化が不十分です',amber),
 ('受信状態を確認できません','選局は完了しました。詳細はログを確認',amber),
 ('カードがありません','終了してからDSテレビを挿してください',amber),
 ('通常通信を確認できません','チューナーの操作前に停止しました',amber),
 ('カード照合に失敗','チューナーの操作前に停止しました',amber),
 ('受信機の応答を確認できません','下のステージとログを確認してください',amber),
 ('準備を中止しました','途中までの計測結果を確認してください',amber),
 ('SDに保存できません','SDの空き容量と書き込み設定を確認',red),
 ('タイマー異常で停止','下画面のログ名とステージを確認',amber),
 ('黒画面・無音のみ','読み取った全区間で変化がありません',amber),
 ('映像候補に変化あり','音声データの変化を確認できません',green),
 ('音声候補に変化あり','映像データの変化を確認できません',green)
,
 ('再生を停止しました','ログの保存結果を確認してください',green)
]
import skin,json
defs.append('static const char *const statusText[][2]={'+','.join('{'+json.dumps(t,ensure_ascii=False)+','+json.dumps(d,ensure_ascii=False)+'}' for t,d,c in states)+'};')
skin.generate(out,defs,font)
defs.append(f'#define NUM_STATES {len(states)}')
from capfont import atlas,unicode_table
if len(out)%4:out.extend(bytes(2))
# Identical glyphs (including undefined JIS positions) share one tile.
raw=atlas()
size=(94*94+96)*64
unique={}
defs.append(f'#define JP_INDEX {len(out)//2}')
for pos in range(0,size,64):
 g=raw[pos:pos+64]
 i=unique.setdefault(g,len(unique))
 out.extend(struct.pack('<H',i))
glyphs=list(unique)
assert all(glyphs[struct.unpack_from('<H',out,len(out)-size//32+k//32)[0]]==raw[k:k+64] for k in range(0,size,64))
defs.append(f'#define JP_ATLAS {len(out)//2}')
out.extend(b''.join(unique))
defs.append(f'#define JP_UNICODE {len(out)//2}')
out.extend(unicode_table())
out.extend(raw[size:])
print('caption glyphs',len(unique),'bytes saved',size-64*len(unique)-size//32)
dst.write_bytes(out)
Path('ui.h').write_text('\n'.join(defs)+'\n',encoding='utf8')
