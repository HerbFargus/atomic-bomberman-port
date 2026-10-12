"""List the imported functions, their IAT slots, and the functions that call each (out/imports.csv)."""
import bisect, csv, struct, sys
from pathlib import Path
OUT = Path(__file__).resolve().parent.parent / 'out'
d = (OUT / 'bm95.exe').read_bytes()
pe = struct.unpack_from('<I', d, 0x3c)[0]; opt = pe + 24
sec = opt + struct.unpack_from('<H', d, pe + 20)[0]
secs = [struct.unpack_from('<IIII', d, sec + i * 40 + 8) for i in range(struct.unpack_from('<H', d, pe + 6)[0])]
def off(rva):
    for vs, va, rs, ro in secs:
        if va <= rva < va + max(vs, rs): return rva - va + ro
code = d[0x400:0x400 + 0x57000]; LO = 0x401000
funcs = sorted((int(r['entry'], 16), int(r['end'], 16)) for r in csv.DictReader(open(OUT / 'functions.csv')))
def owner(a):
    i = bisect.bisect_right(funcs, (a, 1 << 40)) - 1
    return funcs[i][0] if i >= 0 and funcs[i][0] <= a < funcs[i][1] else None
irva = struct.unpack_from('<I', d, opt + 96 + 8)[0]
i, slots = off(irva), {}
while True:
    ilt, _, _, name, iat = struct.unpack_from('<IIIII', d, i)
    if not name: break
    dll = d[off(name):].split(b'\0')[0].decode().lower()
    t, k = off(ilt or iat), 0
    while True:
        v = struct.unpack_from('<I', d, t + 4 * k)[0]
        if not v: break
        fn = d[off(v) + 2:].split(b'\0')[0].decode() if not v & 0x80000000 else '#%d' % (v & 0xffff)
        slots[0x400000 + iat + 4 * k] = (dll, fn)
        k += 1
    i += 20
rows = []
# stubs: jmp dword ptr [slot] (ff 25), and direct calls: call dword ptr [slot] (ff 15)
stubs = {}
for p in range(len(code) - 6):
    if code[p] == 0xff and code[p + 1] in (0x15, 0x25):
        s = struct.unpack_from('<I', code, p + 2)[0]
        if s in slots:
            if code[p + 1] == 0x25: stubs[LO + p] = s
            else: rows.append((slots[s], LO + p))
for p in range(len(code) - 5):
    if code[p] == 0xe8:
        t = LO + p + 5 + struct.unpack_from('<i', code, p + 1)[0]
        if t in stubs: rows.append((slots[stubs[t]], LO + p))
with open(OUT / 'imports.csv', 'w', newline='') as f:
    w = csv.writer(f); w.writerow(['dll', 'function', 'site', 'caller'])
    for (dll, fn), site in sorted(rows):
        o = owner(site)
        w.writerow([dll, fn, '%x' % site, '%x' % o if o else ''])
want = sys.argv[1:]
for (dll, fn), site in sorted(rows):
    if not want or fn in want:
        o = owner(site); print('%-12s %-22s site %x in %s' % (dll, fn, site, '%x' % o if o else '?'))
