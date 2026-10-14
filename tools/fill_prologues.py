"""Fill in (or check) the original's first bytes in a rewrite file's PORT_FN/PORT_ASM lines.

    python tools/fill_prologues.py hook/rw_x.cpp

A PORT_FN(name, ...) whose byte list is a placeholder `0` gets the five bytes tools/prologue.py prints for
`name`; one with bytes already is checked against them (a difference is reported and fixed).
"""
import re, subprocess, sys, os

here = os.path.dirname(os.path.abspath(__file__))
path = sys.argv[1]
s = open(path, encoding='utf-8').read()
BYTES = r'0x[0-9a-f]{2}, 0x[0-9a-f]{2}, 0x[0-9a-f]{2}, 0x[0-9a-f]{2}, 0x[0-9a-f]{2}'

def prologue(name):
    out = subprocess.run([sys.executable, os.path.join(here, 'prologue.py'), name], capture_output=True, text=True).stdout
    lines = [l.strip() for l in out.splitlines() if l.strip().startswith('0x')]
    if not lines: raise SystemExit('no such function: ' + name)
    return lines[0]

def fix(m):
    head, name, tail = m.group(1), m.group(2), m.group(3)
    want = prologue(name)
    have = re.search(BYTES + r'$', tail)
    if have:
        if have.group(0) != want: print('%s: %s -> %s' % (name, have.group(0), want))
        return head + name + tail[:have.start()] + want + ')'
    if not tail.endswith(', 0'): raise SystemExit("can't read the byte list of " + name)
    return head + name + tail[:-1] + want + ')'

s = re.sub(r'^(PORT_FN\()(\w+)(, [^\n]*?)\)$', fix, s, flags=re.M)
open(path, 'w', encoding='utf-8').write(s)
