"""Produce a platform-independent Python zipapp carrying only converter code."""
import json, zipfile
from pathlib import Path

root = Path(__file__).resolve().parents[1]
build=root/'build'
build.mkdir(exist_ok=True)
target=build/'DSTV-Prepare-1.17.pyz'
allowed=['skin','handheld','panels','tones','yanlines']
sources={n+'.py':root/'source'/(n+'.py') for n in allowed}
sources.update({'__main__.py':root/'prepare.py','card_pack.py':root/'tools'/'card_pack.py'})
layout=(root/'tools'/'layout.json').read_text('utf-8')
with zipfile.ZipFile(target,'w',compression=zipfile.ZIP_DEFLATED) as archive:
    for name,path in sources.items():
        archive.writestr(name,path.read_bytes())
    archive.writestr('version_info.py','SPEC = '+repr(json.loads(layout))+'\n')
print(target)
