"""Print each named function's first 5 bytes (what PORT_FN checks before replacing them) and its
arguments from game_api.h.   python tools/prologue.py strcpy memcpy ...
"""
import csv, re, sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
d = (ROOT / 'out/bm95.exe').read_bytes()
names = {r['name']: int(r['entry'], 16) for r in csv.DictReader(open(ROOT / 'out/names.csv', encoding='utf-8'))}
api = (ROOT / 'hook/game_api.h').read_text(encoding='utf-8')
for name in sys.argv[1:]:
    a = names.get(name)
    if a is None: print('// %s: no such function' % name); continue
    m = re.search(r'// %x: ([^\n]*)' % a, api)
    off = a - 0x401000 + 0x400
    print('// %s @ %x: %s' % (name, a, m.group(1) if m else ''))
    print('    ' + ', '.join('0x%02x' % b for b in d[off:off + 5]))
