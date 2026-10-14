"""Find function starts Ghidra's analysis missed (functions only reached through pointers).

Candidates are code addresses that a relocation points at (function-pointer tables, callbacks), or
that follow the end of a known function or a ret, past Watcom's padding, and that begin with a
prologue (or Watcom's stack probe: push size; call __CHK) and lie in no known function. Writes out/extra_starts.txt for CreateFunctions.java.
"""
import bisect, csv, re, struct
from pathlib import Path

OUT = Path(__file__).resolve().parent.parent / 'out'
d = (OUT / 'bm95.exe').read_bytes()
pe = struct.unpack_from('<I', d, 0x3c)[0]; opt = pe + 24
sec = opt + struct.unpack_from('<H', d, pe + 20)[0]
secs = [struct.unpack_from('<IIII', d, sec + i * 40 + 8) for i in range(struct.unpack_from('<H', d, pe + 6)[0])]
BASE, TEXT_LO, TEXT_HI = 0x400000, 0x401000, 0x458000
code = d[0x400:0x400 + 0x57000]

def off(rva):
    for vs, va, rs, ro in secs:
        if va <= rva < va + max(vs, rs): return rva - va + ro

# every relocated dword (IMAGE_REL_BASED_HIGHLOW), and the value it holds
rrva, rsz = struct.unpack_from('<II', d, opt + 96 + 5 * 8)
p, end, targets = off(rrva), off(rrva) + rsz, {}
while p < end:
    page, size = struct.unpack_from('<II', d, p)
    if size == 0: break
    for k in range((size - 8) // 2):
        e = struct.unpack_from('<H', d, p + 8 + 2 * k)[0]
        if e >> 12 == 3:
            v = struct.unpack_from('<I', d, off(page + (e & 0xfff)))[0]
            targets.setdefault(v, []).append(BASE + page + (e & 0xfff))
    p += size

funcs = sorted((int(r['entry'], 16), int(r['end'], 16)) for r in csv.DictReader(open(OUT / 'functions.csv')))
def inside(a):
    i = bisect.bisect_right(funcs, (a, 1 << 40)) - 1
    return i >= 0 and funcs[i][0] <= a < funcs[i][1]

PROLOGUE = re.compile(rb'(?:[\x50-\x57]{1,6})(?:\x89\xe5|\x83\xec|\x81\xec|\x8b|\x89|\x31|\x85|\x80|\x83|\x0f|\xe8|\xa1|\xb8|\xba|\xbb)')
# Watcom's stack probe at a function's start: push <frame size> (6a ib / 68 id); call __CHK (0x446641)
CHK = 0x446641

def chk_probe(at):
    o = at - TEXT_LO
    n = 2 if code[o] == 0x6a else 5 if code[o] == 0x68 else 0
    if not n or code[o + n] != 0xe8: return False
    return at + n + 5 + struct.unpack_from('<i', code, o + n + 1)[0] == CHK

def is_start(at): return PROLOGUE.match(code, at - TEXT_LO) is not None or chk_probe(at)
# Watcom pads between functions with these no-op forms
NOPS = [b'\x2e\x8b\xc0', b'\x8d\x40\x00', b'\x8d\x76\x00', b'\x8b\xc0', b'\x89\xc0', b'\x90', b'\x00', b'\xcc']

def skip_pad(q):
    while q < TEXT_HI:
        for n in NOPS:
            if code.startswith(n, q - TEXT_LO): q += len(n); break
        else: return q
    return q

starts = set()
for v in targets:
    # only a real prologue: case labels of jump tables (in functions not found yet) are skipped
    if TEXT_LO <= v < TEXT_HI and not inside(v) and is_start(v):
        starts.add(v)
# after the end of a known function, or after a ret inside a gap, past padding: a prologue
after = [e for a, e in funcs]
for m in re.finditer(rb'\xc3|\xc2..', code, re.S):
    if not inside(TEXT_LO + m.start()): after.append(TEXT_LO + m.end())
for e in after:
    q = skip_pad(e)
    if q < TEXT_HI and not inside(q) and is_start(q):
        starts.add(q)
(OUT / 'extra_starts.txt').write_text(''.join('%x\n' % a for a in sorted(starts)))
print(len(starts), 'candidate starts ->', OUT / 'extra_starts.txt')
