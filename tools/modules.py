"""Map every function to its source file (module), and collect naming hints.

BM95.EXE carries no symbols, but its debug allocator takes __FILE__ (malloc/realloc/free are called
with "ani.c" etc.), and many error strings start with "file.c:" or "function: ". Functions that
reference such a string are tagged directly; untagged functions between two functions of the same
file are tagged by contiguity (Watcom links each object file's code in one block).

Writes out/modules.csv (entry,end,size,module,how,hints) and prints a per-module summary.
"""
import bisect, collections, csv, re, struct
from pathlib import Path
from capstone import CS_ARCH_X86, CS_MODE_32, Cs
from capstone.x86 import X86_OP_IMM, X86_OP_MEM

OUT = Path(__file__).resolve().parent.parent / 'out'
d = (OUT / 'bm95.exe').read_bytes()
TEXT_LO, TEXT_HI = 0x401000, 0x458000
DATA_LO, DATA_HI, DATA_OFF = 0x458000, 0x45d200, 0x57400
code = d[0x400:0x400 + 0x57000]

def cstr(va):
    if not DATA_LO <= va < DATA_HI: return None
    o = va - DATA_LO + DATA_OFF
    e = d.find(b'\0', o, o + 256)
    s = d[o:e] if e > o else b''
    return s.decode('latin-1') if len(s) >= 3 and all(32 <= c < 127 or c in (9, 10) for c in s) else None

FILE_RE = re.compile(r'^([a-z0-9_]+\.c)\b', re.I)
NAME_RE = re.compile(r'^([A-Za-z_][A-Za-z0-9_]{3,})(?:\(\))?: ')

funcs = sorted((int(r['entry'], 16), int(r['end'], 16), int(r['size'])) for r in csv.DictReader(open(OUT / 'functions.csv')))
md = Cs(CS_ARCH_X86, CS_MODE_32); md.detail = True
rows = []
for a, e, size in funcs:
    files, hints, strs = collections.Counter(), [], []
    for ins in md.disasm(code[a - TEXT_LO:e - TEXT_LO], a):
        for op in ins.operands:
            v = op.imm if op.type == X86_OP_IMM else op.mem.disp if op.type == X86_OP_MEM and op.mem.base == 0 else None
            s = cstr(v & 0xffffffff) if v is not None else None
            if not s: continue
            strs.append(s)
            m = FILE_RE.match(s)
            if m: files[m.group(1).lower()] += 1
            m = NAME_RE.match(s)
            if m and m.group(1) not in hints: hints.append(m.group(1))
    rows.append(dict(entry=a, end=e, size=size, files=files, hints=hints, strs=strs))

for r in rows:
    r['module'], r['how'] = (r['files'].most_common(1)[0][0], 'direct') if r['files'] else ('', '')
# fill by contiguity: an untagged run between two tags of the same module belongs to it
tagged = [i for i, r in enumerate(rows) if r['module']]
for i, j in zip(tagged, tagged[1:]):
    if rows[i]['module'] == rows[j]['module']:
        for k in range(i + 1, j):
            rows[k]['module'], rows[k]['how'] = rows[i]['module'], 'between'

with open(OUT / 'modules.csv', 'w', newline='') as f:
    w = csv.writer(f)
    w.writerow(['entry', 'end', 'size', 'module', 'how', 'hints', 'strings'])
    for r in rows:
        w.writerow(['%x' % r['entry'], '%x' % r['end'], r['size'], r['module'], r['how'], ' '.join(r['hints']),
                    ' | '.join(s.replace('\n', '\\n')[:60] for s in r['strs'][:6])])

# summary: modules in address order (the link order), with their span
print('%-12s %8s %8s %5s %7s' % ('module', 'from', 'to', 'fns', 'bytes'))
spans = []
for r in rows:
    if spans and spans[-1][0] == r['module']:
        spans[-1][2] = r['end']; spans[-1][3] += 1; spans[-1][4] += r['size']
    else:
        spans.append([r['module'], r['entry'], r['end'], 1, r['size']])
for m, a, e, n, b in spans:
    if m or b > 2000: print('%-12s %8x %8x %5d %7d' % (m or '?', a, e, n, b))
tot = sum(r['size'] for r in rows)
known = sum(r['size'] for r in rows if r['module'])
print('tagged %d/%d functions, %.0f%% of bytes; %d naming hints' % (
    sum(1 for r in rows if r['module']), len(rows), 100 * known / tot, sum(len(r['hints']) for r in rows)))
