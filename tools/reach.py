"""Which functions the game can reach: from every function outside the given library modules, follow direct
calls/jumps and constants naming a function entry, plus every dword in the data sections that names one
(function-pointer tables). Prints, per module asked for, the reachable and unreachable functions.

    python tools/reach.py gnw [--lib gnw,crt,net] [--names]
"""
import csv, struct, sys, collections
from pathlib import Path
import capstone
from capstone.x86 import X86_OP_IMM, X86_OP_MEM

OUT = Path(__file__).resolve().parent.parent / 'out'
d = (OUT / 'bm95.exe').read_bytes()
code = d[0x400:0x400 + 0x57000]
LO = 0x401000
names = {int(r['entry'], 16): r for r in csv.DictReader(open(OUT / 'names.csv', encoding='utf-8'))}
funcs = sorted((int(r['entry'], 16), int(r['end'], 16)) for r in csv.DictReader(open(OUT / 'functions.csv')))
entries = {a for a, e in funcs}
module = lambda a: names.get(a, {}).get('module', '?')


def reachable(lib):
    md = capstone.Cs(capstone.CS_ARCH_X86, capstone.CS_MODE_32)
    md.detail = True
    refs = collections.defaultdict(set)
    for a, e in funcs:
        for i in md.disasm(code[a - LO:e - LO], a):
            for op in i.operands:
                v = op.imm if op.type == X86_OP_IMM else op.mem.disp & 0xffffffff if op.type == X86_OP_MEM else None
                if v in entries: refs[a].add(v)
    pe = struct.unpack_from('<I', d, 0x3c)[0]
    ns = struct.unpack_from('<H', d, pe + 6)[0]
    oh = struct.unpack_from('<H', d, pe + 20)[0]
    roots = {a for a, e in funcs if module(a) not in lib}
    for k in range(ns):
        vs, va, rs, ro = struct.unpack_from('<IIII', d, pe + 24 + oh + 40 * k + 8)
        if va == 0x1000: continue                     # the code section: its constants are followed above
        for p in range(ro, ro + rs - 3):
            v = struct.unpack_from('<I', d, p)[0]
            if v in entries: roots.add(v)
    seen, todo = set(), list(roots)
    while todo:
        x = todo.pop()
        if x in seen: continue
        seen.add(x)
        todo.extend(refs[x])
    return seen


if __name__ == '__main__':
    args = [a for a in sys.argv[1:] if not a.startswith('--')]
    lib = {'gnw', 'crt', 'net'}
    for a in sys.argv[1:]:
        if a.startswith('--lib='): lib = set(a[6:].split(','))
    seen = reachable(lib)
    for m in args:
        fs = [(a, e) for a, e in funcs if module(a) == m]
        r = [a for a, e in fs if a in seen]
        u = [a for a, e in fs if a not in seen]
        print('%s: %d functions, %d reachable, %d unreachable (%d bytes)' % (m, len(fs), len(r), len(u),
              sum(e - a for a, e in fs if a in u)))
        if '--names' in sys.argv:
            print('reachable:', ' '.join(names[a]['name'] for a in r))
            print('unreachable:', ' '.join(names[a]['name'] for a in u))
