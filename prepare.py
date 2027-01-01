"""DS-TV AV v1.17: offline SD pack builder and file checker."""
import argparse
import json
import os
from pathlib import Path
import sys
import tempfile

ROOT = Path(__file__).resolve().parent
if (ROOT/'tools'/'card_pack.py').is_file():
    sys.path[:0] = [str(ROOT/'tools'),str(ROOT/'source')]
    SPEC = json.loads((ROOT/'tools'/'layout.json').read_text('utf8'))
else:
    from version_info import SPEC
from card_pack import assemble, check, need


def select_card():
    try:
        import tkinter
        from tkinter import filedialog
        handle = tkinter.Tk()
    except Exception:
        return input('DS-TV UNSJ01 (.nds) > ').strip().strip('"')
    try:
        handle.withdraw()
        return filedialog.askopenfilename(parent=handle, title='自分のDSテレビの .nds を選択',
                    filetypes=[('DSテレビ','*.nds')])
    finally:
        handle.destroy()


def verify_file(path):
    need(path.stat().st_size == SPEC['bytes'], 'ファイルのサイズが違います。作り直してください。')
    check(path.read_bytes(),SPEC)


def convert(card):
    need(card.is_file() and card.stat().st_size==8388608,'8 MiB の UNSJ01 rev.0 を指定してください。')
    with card.open('rb') as f:
        head=f.read(32)
    need(head[12:18]==b'UNSJ01' and head[30]==0,'対応カードは UNSJ01 rev.0 です。')
    try:
        import numpy
        from PIL import Image
    except ImportError as e:
        raise ValueError('Python の Pillow と NumPy が必要です。README の手順を確認してください。') from e
    os.environ['DSTV_CARD']=str(card)
    prev=Path.cwd()
    with tempfile.TemporaryDirectory(prefix='dstv117-') as tmp:
        try:
            # Keep the owner's generated headers in a private temporary subfolder.
            stage=Path(tmp)/'work'
            stage.mkdir()
            os.chdir(stage)
            import skin
            ui,defs=bytearray(),[]
            skin.generate(ui,defs,None)
            ui.extend(bytes(-len(ui)%4))
            result,_,spec=assemble(ui,'\n'.join(defs))
            need(spec==SPEC,'レイアウトが違います。1.17用ツールと対応カードを確認してください。')
            check(result,SPEC)
            return result
        finally:
            os.chdir(prev)


def main():
    ap=argparse.ArgumentParser(description=__doc__)
    ap.add_argument('nds',nargs='?',help='UNSJ01 rev.0 .nds')
    ap.add_argument('--out',type=Path,default=Path('SD'),help='SD root (default ./SD)')
    ap.add_argument('--check',type=Path,help='Verify an existing AV117.BIN without the ROM')
    args=ap.parse_args()
    if args.check:
        verify_file(args.check)
        print('OK  DS-TV AV 1.17  /  AV117.BIN')
        return
    need(__debug__, '通常モードの Python を使用してください。')
    if sys.byteorder!='little':
        raise ValueError('Use a little-endian PC.')
    name=args.nds or select_card()
    if not name:
        print('キャンセルしました。')
        return
    src=Path(name).expanduser().resolve()
    target=args.out.expanduser().resolve()/'DSTV'/'AV117.BIN'
    need(not target.is_symlink() and not target.parent.is_symlink(),'リンク先への書き込みを中止しました。')
    need(src!=target,'別の保存先を指定してください。')
    print('DS-TV AV 1.17   素材を変換しています…',flush=True)
    data=convert(src)
    target.parent.mkdir(parents=True,exist_ok=True)
    if target.exists():
        if target.is_file() and target.stat().st_size==len(data) and target.read_bytes()==data:
            print('作成済みです。内容を確認しました。')
        else:
            raise ValueError('同名の別ファイルがあります。--out で別の出力先を選んでください。')
    else:
        # Exclusive creation keeps existing files intact, even on a removable drive.
        with target.open('xb') as f:
            f.write(data)
            f.flush()
            os.fsync(f.fileno())
    verify_file(target)
    print('OK', target)
    print('3DSのSDカードに DSTV フォルダーごとコピーしてください。')
    print('配置先  SD:/DSTV/AV117.BIN   （このファイルは自分用です）')


if __name__=='__main__':
    try:
        main()
    except (Exception, KeyboardInterrupt) as e:
        print('ERROR:',str(e) or type(e).__name__,file=sys.stderr)
        sys.exit(1)
