"""Build a data-only SD pack. Generated headers are local inputs, never shipped.
Run from the private generation directory, with this module and source/ on sys.path.
"""
from pathlib import Path
import json
import re
import struct
import zlib

MAGIC = b'DSTV117\0'
HEADER = struct.Struct('<8sII')


def need(ok, message):
    if not ok:
        raise ValueError(message)


def read(stem):
    return Path(stem + '.h').read_text(encoding='utf-8')


def values(s):
    return [int(v, 0) for v in re.findall(r'0x[0-9a-fA-F]+|-?\d+', s)]


def cstr(s, width):
    b = s.encode('utf-8')
    need(len(b) < width and b'\0' not in b, 'String too long for this pack')
    return b.ljust(width, b'\0')


def indexed(table, rows, fmt):
    buf = bytearray(rows * struct.calcsize('<'+fmt))
    used = set()
    for idx, line in re.findall(r'^\[(\d+)\]=\{([^{}]*)\},', table, re.M):
        i = int(idx)
        need(i < rows and i not in used, 'Invalid table index')
        struct.pack_into('<'+fmt, buf, struct.calcsize('<'+fmt)*i, *values(line))
        used.add(i)
    need(used or not table.strip(), 'Invalid indexed table')
    return buf


def assemble(ui, defines):
    """Emit only array types, sizes, public logic and checksums into the CIA.
    Actual card data is written solely to the local SD pack. No pointers,
    native code, file paths or relocations are deserialized from this file.
    """
    data = bytearray()
    decl = ['#pragma once', '#include <stdint.h>', '#include <stddef.h>',
            'typedef struct {unsigned offset; unsigned short width,height; short x,y;} LCDCell;',
            'typedef struct {char pref[24],name[64]; unsigned char ch[13]; char labels[13][64];} LocalArea;',
            '#define SKYTREE 13u', '#define NUM_AREAS 77u',
            'struct YanPose {unsigned short art,end; short x,y;};',
            'struct YanAct {unsigned short first,last,period,loop;};']
    pieces = []

    def add(ctype, name, dims, raw):
        need(raw and name not in pieces, 'Bad section ' + name)
        decl.append(f'_Alignas(32) static {ctype} {name}{dims};')
        decl.append(f'_Static_assert(sizeof({name})=={len(raw)}u,"{name} ABI");')
        pieces.append(name)
        data.extend(raw)

    def table(ctype, name, fmt, nums, stride=1, dims=None):
        need(len(nums) % stride == 0, 'Bad stride for '+name)
        n = len(nums)//stride
        add(ctype, name, dims or f'[{n}]', struct.pack('<'+fmt*n, *nums))

    defs = {k:int(v) for k,v in re.findall(r'#define (\w+) (\d+)', defines)}
    cues = read('cues')
    samples = [values(t) for t in re.findall(r'^\[\d+\]=\{([^{}]*)\},', cues, re.M)]
    sound_start = 2 * min(x[0] for x in samples)
    sound_end = defs['FACE'] * 2
    need(0 < sound_start < sound_end < len(ui), 'Bad audio section')
    for pos, size, timer, gain in samples:
        need(2*pos+4*size <= sound_end and size and timer and gain <= 2047, 'Invalid sample')
    add('uint16_t', '_binary_ui_bin_start', f'[{len(ui)//2}]', ui)
    add('struct {unsigned pos,len; unsigned short timer,gain;}', 'cues', '[132]', indexed(cues,132,'IIHH'))
    table('struct {unsigned short ch,idx;}', 'map','HH',values(read('letter').split('=',1)[1]),2)
    art = read('gameart')
    banks = re.findall(r'^\{\n(.*?)^\},', art, re.M|re.S)
    need(len(banks) == 9, 'LCD bank count')
    add('LCDCell','art','[9][72]',b''.join(indexed(row,72,'IHHhh') for row in banks))
    for name, body in re.findall(r'static const unsigned char (\w+)\[.*?=(.*?);',art):
        table('unsigned char',name,'B',values(body),dims='[6][10]' if name=='endBlink' else None)

    panels = read('panels')
    for name, typ, fmt, stride, dims in [
        ('pictureOffset','unsigned','I',1,None), ('tileID','unsigned short','H',1,None),
        *[(f'cursor{i}','unsigned char','B',1,None) for i in range(4)],
        ('cursorTicks','unsigned short','H',1,None), ('poses','struct YanPose','HHhh',4,None),
        ('acts','struct YanAct','HHHH',4,None),('mapXY','unsigned char','B',1,'[47][2]')]:
        m = re.search(r'\b'+name+r'\[.*?=(.*?);',panels)
        need(m is not None, 'Missing panel '+name)
        table(typ,name,fmt,values(m[1]),stride,dims)
    decl.append('static const unsigned char *const cursors[]={cursor0,cursor1,cursor2,cursor3};')
    area = read('region')
    rows = {}
    for idx, row in re.findall(r'^\[(\d+)\]=(\{.*\}),$',area,re.M):
        pref, name, ch, labels = json.loads(row.replace('{','[').replace('}',']'))
        need(len(labels)==len(ch)==13 and int(idx) not in rows, 'Invalid area')
        rows[int(idx)] = cstr(pref,24)+cstr(name,64)+bytes(ch)+b''.join(cstr(s,64) for s in labels)
    need(sorted(rows)==list(range(77)), 'Area count')
    add('LocalArea','localities','[77]',b''.join(rows[i] for i in range(77)))
    table('unsigned char','geographical','B',values(area.split('geographical[NUM_AREAS]=')[1]))
    phrases = read('yanlines')
    strings, ranges = phrases.split('};',1)
    lines = [json.loads(v[:-1]) for v in strings.splitlines() if v.startswith('"')]
    need(len(lines)==668, 'Dialogue count')
    add('char','originals','[668][96]',b''.join(cstr(v,96) for v in lines))
    # The ranges come from the source code in yanlines.py, not the strings.
    decl.append(ranges.strip())
    # Floating point differences can change individual ADPCM samples. They
    # never affect offsets or sizes. Cover all metadata and graphics with a
    # fixed CRC, and check the entire payload against its own CRC as well.
    fixed = zlib.crc32(data[sound_end:], zlib.crc32(data[:sound_start]))
    decl.extend([f'#define PACK_SIZE {len(data)}u', f'#define PACK_LAYOUT 0x{fixed:08x}u',
                 f'#define PACK_AUDIO_BEGIN {sound_start}u', f'#define PACK_AUDIO_END {sound_end}u',
                 'static const struct {void *dst; uint32_t bytes;} cardParts[]={'])
    decl.extend(' {' + name + ',sizeof('+name+')},' for name in pieces)
    decl.extend(['};', ''])
    payload = HEADER.pack(MAGIC,len(data),zlib.crc32(data)) + data
    spec = dict(version='1.17',bytes=len(payload),layout=f'{fixed:08x}',audio=[sound_start,sound_end])
    return payload, '\n'.join(decl), spec


def check(blob, spec):
    need(len(blob) == spec['bytes'], 'Wrong length. Recreate AV117.BIN.')
    magic, size, crc = HEADER.unpack_from(blob)
    b = blob[HEADER.size:]
    need(magic == MAGIC and size == len(b), 'Incorrect version')
    need(zlib.crc32(b)==crc, 'File checksum failed')
    start,end=spec['audio']
    need(f'{zlib.crc32(b[end:], zlib.crc32(b[:start])):08x}'==spec['layout'], 'Unsupported card or incompatible asset layout')


if __name__ == '__main__':
    # Build step only. The public tool skips the independent caption font.
    defs = read('ui')
    offset = int(re.search(r'#define JP_INDEX (\d+)',defs)[1])*2
    ui = Path('ui.bin').read_bytes()
    pack,header,layout=assemble(ui[:offset],defs)
    check(pack,layout)
    Path('cardpack.h').write_text(header,encoding='utf-8')
    Path('caption.bin').write_bytes(ui[offset:])
    Path('AV117.BIN').write_bytes(pack)
    Path('layout.json').write_text(json.dumps(layout,indent=2)+'\n',encoding='utf-8')
    print('SD pack',layout)
