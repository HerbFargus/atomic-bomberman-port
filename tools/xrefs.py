"""Who references an address: direct calls/jumps to it, and instructions holding it as a constant or
memory operand, each with the function it sits in.   python tools/xrefs.py 41b03b 4617a4 ..."""
import bisect, csv, struct, sys
from pathlib import Path
from capstone import CS_ARCH_X86, CS_MODE_32, Cs
from capstone.x86 import X86_OP_IMM, X86_OP_MEM
OUT = Path(__file__).resolve().parent.parent / 'out'
code = (OUT / 'bm95.exe').read_bytes()[0x400:0x400 + 0x57000]; LO = 0x401000
funcs = sorted((int(r['entry'], 16), int(r['end'], 16)) for r in csv.DictReader(open(OUT / 'functions.csv')))
names = {int(r['entry'], 16): r['name'] for r in csv.DictReader(open(OUT / 'functions.csv'))}
md = Cs(CS_ARCH_X86, CS_MODE_32); md.detail = True
want = {int(a, 16) for a in sys.argv[1:]}
hits = {a: [] for a in want}
for a, e in funcs:
    for ins in md.disasm(code[a - LO:e - LO], a):
        for op in ins.operands:
            v = op.imm if op.type == X86_OP_IMM else op.mem.disp & 0xffffffff if op.type == X86_OP_MEM else None
            if v in want: hits[v].append((ins.address, a, '%s %s' % (ins.mnemonic, ins.op_str)))
for t in sorted(want):
    print('%x: %d refs' % (t, len(hits[t])))
    for site, fn, text in hits[t]:
        print('  %x in %-24s %s' % (site, names.get(fn, '%x' % fn), text))
