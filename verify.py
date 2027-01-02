"""Check the single-content homebrew TWL package and its embedded header."""
from pathlib import Path
from hashlib import sha256
from struct import unpack_from
data=Path('build/DSTV-Plus.cia').read_bytes()
srl=Path('build/DSTV-Plus.srl').read_bytes()
def align(x):
    return (x+63)&~63
def crc16(buf):
    n=65535
    for b in buf:
        n^=b
        for _ in range(8):
            n=(n>>1)^(0xa001 if n&1 else 0)
    return n
header,typ,ver,cert,tik,tmd,meta,length=unpack_from('<IHHIIIIQ',data)
start=align(header)+align(cert)
title=bytes.fromhex('000480044856384A')
assert data[start+0x1dc:start+0x1e4]==title
assert unpack_from('>H',data,start+0x1e6)[0]==0x6000
start+=align(tik)
assert data[start+0x18c:start+0x194]==title
assert unpack_from('>HH',data,start+0x1dc)==(0x6000,1)  # Title version, content count
assert sha256(srl).digest()==data[start+0xb14:start+0xb34]
start+=align(tmd)
assert srl==data[start:start+length]
assert srl[0x12]==3 and srl[0xc:0x10]==b'HV8J' and srl[0x1e]==24
assert unpack_from('<Q',srl,0x230)[0]==0x000300044856384A
assert unpack_from('<I',srl,0x1b4)[0]==0x128
assert crc16(srl[:350])==unpack_from('<H',srl,350)[0]
banner=unpack_from('<I',srl,0x68)[0]
assert crc16(srl[banner+0x20:banner+0x840])==unpack_from('<H',srl,banner+2)[0]
assert b'DSTV+ 1.24' in srl and b'sd:/DSTVLOG/' in srl
assert b'READY_TRACE stage=' in srl and b'AV_SUMMARY ch=' in srl
assert all(x in srl for x in (b'LIVE ch=',b'PLAY_END reason=',b'PLAY_BEGIN ch=',b'PLAYBACK_STOPPED'))
assert all(x in srl for x in (b'BUFFER_BEGIN',b'BUFFER_END',b'v_gap_us=',b'a_gap_us=',b'PREROLL ch=',b'HANDOFF ch=',b'PHASE_FIX ch=',b'AUDIO_STATS ch='))
assert all(x in srl for x in (b'CC_REPLY ch=',b'CC_MODE ch=',b'CC_SUSPEND ch=',b'CC_END ch=',b'SIL OPEN FONT LICENSE'))
assert all(x in srl for x in (b'sd:/DSTVREC/',b'REC_BEGIN ch=',b'REC_END ch=',b'REC_FILE ch='))
assert srl[:12].rstrip(b'\0') == b'DSTVPLUS'
assert unpack_from('<H',srl,banner)[0] == 1
for language in range(6):
    pos = banner + 0x240 + 256 * language
    label = srl[pos:pos+256].decode('utf-16-le').rstrip('\0')
    assert label == 'DSTV+\nLive TV 1.24\nHomebrew', (language, label)
assert b'DSTV+ 1.24 TWL' in srl and b'DSTV+ 1.24 REPLAY_OPEN' in srl
assert b' DS-TV AV ' in srl and b' DSTV+ ' in srl   # scan history in both formats
assert all(x in srl for x in (b'SYNC_BEGIN ch=',b'SYNC_SET ch=',b'SYNC_END ch=',b'REC_IO ch=',b'SD_PREP ',b'I420'))
assert all(x in srl for x in (b'QUICK_READY ',b'PLAY_READY ',b'EPG113.DAT',b'AREA_BEGIN ',b'AREA_END ',b'AREA_CH ',b'EPG_END ',b'REPLAY_END ',b'REPLAY_OPEN '))
assert all(x in srl for x in (b'TV112R',b'TV113A',b'TV114M',b'AREA_PLAN ',b'AREA_EARLY ',b'AREA_TIME '))
assert all(x in srl for x in (b'EPG_REARM ch=',b'EPG_QUALITY ch=',b'REC_RATE ch=',b'copy_kib=',b'drain_ms='))
assert all(x in srl for x in (b'WARM_CHECK ',b'WARM_FALLBACK ',b'AREA_PROBE ',b'TIMER_BEGIN ',b'TIMER_END ',b'TMR119A.DAT',b'TMR119B.DAT',b'TMR121A.DAT',b'TMR121B.DAT',b'TIMER_PLAN '))
assert all(x in srl for x in (b'TIMER_UI ',b'TIMER_EDIT ',b'AREA_LIMIT ',b'AREA_PASS1 '))
assert all(x in srl for x in (b'TIMER_CLOCK ',b'trigger=',b'timer_id=',b'stop_rtc=',b'MANUAL',b'AUTO',b'TOUCH'))
assert all(x in srl for x in (b'REC_TXT first=',b'REPLAY_TVYAN opens=',b'R%06u.txt',b'hold_reuse=',b'snapshots='))
assert all(x in srl for x in (b'REPLAY_CC frames=',b'EPG_GENRE ch=',b'RX_STALL ch=',b'RX_TUNE ch=',b'RX_RESUMED ch=',b'REC_GAP ch=',b'REC_META ch='))
assert b'MOCK INPUT' not in srl and b'sdmc:/' not in srl
assert b'sd:/DSTV/AV117.BIN' in srl and b'DSTV117' in srl
# Reject packaging the private input or the original all-in-one bank.
bank=Path('build/ui.bin').read_bytes()
pack=Path('build/AV117.BIN').read_bytes()
font=Path('build/caption.bin').read_bytes()
assert bank.endswith(font) and font in srl
assert pack not in data and bank[:len(bank)-len(font)] not in data
assert Path('tools/layout.json').read_text('utf-8') == Path('build/layout.json').read_text('utf-8')
assert b'AV117.BIN' in srl and b'File damaged' in srl
print("Verified TWL title, payload, SD path, header and icon checksums")
print("CIA SHA256",sha256(data).hexdigest())
