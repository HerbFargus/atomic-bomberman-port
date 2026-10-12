"""How much of BEGTEXT the known functions cover, and the biggest uncovered gaps."""
import csv, sys
from pathlib import Path
OUT = Path(__file__).resolve().parent.parent / 'out'
LO, HI = 0x401000, 0x458000
code = (OUT / 'bm95.exe').read_bytes()[0x400:0x400 + 0x57000]
f = sorted((int(r['entry'], 16), int(r['end'], 16), int(r['size'])) for r in csv.DictReader(open(OUT / 'functions.csv')))
cov = sum(s for a, e, s in f if LO <= a < HI)
print(len(f), 'functions, cover %.1f%% of code' % (100 * cov / (HI - LO)))
prev, gaps = LO, []
for a, e, s in f:
    if a > prev: gaps.append((prev, a))
    prev = max(prev, e)
gaps.append((prev, HI))
gaps = [(a, b) for a, b in gaps if b - a > 32 and code[a - LO:b - LO].strip(b'\0\x90\xcc')]
print(len(gaps), 'gaps > 32 bytes of non-padding, %d bytes' % sum(b - a for a, b in gaps))
for a, b in sorted(gaps, key=lambda g: g[0] - g[1])[:int(sys.argv[1]) if len(sys.argv) > 1 else 12]:
    print(' %x-%x %5d %s' % (a, b, b - a, code[a - LO:a - LO + 12].hex()))
