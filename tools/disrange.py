"""Linear disassembly of address ranges of BM95.EXE with names: disrange.py start end [start end ...] (hex)."""
import capstone, struct, sys, os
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
names = {}
for l in open(os.path.join(out, 'names.csv'), encoding='utf-8'):
    p = l.split(',')
    try: names[int(p[0], 16)] = p[1]
    except ValueError: pass
md = capstone.Cs(capstone.CS_ARCH_X86, capstone.CS_MODE_32)
md.skipdata = True
args = sys.argv[1:]
for k in range(0, len(args), 2):
    st, en = int(args[k], 16), int(args[k + 1], 16)
    for i in md.disasm(rd(st, en - st), st):
        if i.address in names: print('=== %x %s' % (i.address, names[i.address]))
        op = i.op_str
        try:
            t = int(op, 16)
            if t in names: op += '   ; ' + names[t]
        except ValueError:
            pass
        print('%x  %-24s %s %s' % (i.address, i.bytes.hex(), i.mnemonic, op))
