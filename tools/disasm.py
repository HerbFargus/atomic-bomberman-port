"""Disassemble functions of BM95.EXE with names: disasm.py <hex addr>... (each to the function's end)."""
import capstone, struct, csv, sys, os
here = os.path.dirname(os.path.abspath(__file__))
out = os.path.join(here, '..', 'out')
d = open(os.path.join(out, 'bm95.exe'), 'rb').read()
pe = struct.unpack_from('<I', d, 0x3c)[0]
ns = struct.unpack_from('<H', d, pe + 6)[0]
oh = struct.unpack_from('<H', d, pe + 20)[0]
secs = []
for i in range(ns):
    o = pe + 24 + oh + 40 * i
    vs, va, rs, ro = struct.unpack_from('<IIII', d, o + 8)
    secs.append((va, max(vs, rs), ro))
def rd(a, n):
    a -= 0x400000
    for va, vs, ro in secs:
        if va <= a < va + vs: return d[ro + a - va:ro + a - va + n]
ends = {int(r['entry'], 16): int(r['end'], 16) for r in csv.DictReader(open(os.path.join(out, 'functions.csv')))}
names = {}
for l in open(os.path.join(out, 'names.csv')):
    p = l.split(',')
    try: names[int(p[0], 16)] = p[1]
    except ValueError: pass
md = capstone.Cs(capstone.CS_ARCH_X86, capstone.CS_MODE_32)
for arg in sys.argv[1:]:
    st = int(arg, 16)
    print('=== %x %s' % (st, names.get(st, '')))
    for i in md.disasm(rd(st, ends[st] - st), st):
        op = i.op_str
        try:
            t = int(op, 16)
            if t in names: op += '   ; ' + names[t]
        except ValueError:
            pass
        print('%x %s %s' % (i.address, i.mnemonic, op))
