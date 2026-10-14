"""Turn ranges of BM95.EXE's code into NASM source (stage 2.1h's x87 runtime, 2.2's MMX and GNW's x87).

    x87asm.py spec.txt out.asm

The spec lists the code to bring over, one range per line:

    range <start> <end>               code to transcribe (hex, end exclusive)
    entry <addr> <name>               a global symbol at an instruction (the rewrite's name for it)
    data <start> <end>                bytes inside a range that are data, not code (skipped: the game's copy
                                      stays where it is and is addressed absolutely)
    replace <addr> <nasm text>        an instruction rewritten by hand (one per address; `|` separates lines)
    table <addr> <count>              a jump table in the game's data whose entries point into the ranges:
                                      rebuilt here pointing at the labels, and the code that reads it
                                      pointed at the copy

Every instruction comes over as NASM text with its operands as they were (absolute addresses stay
absolute: the game image is mapped where it always is), except branches: a target inside the ranges
becomes a label, one outside goes through a slot holding its address (call [x], jmp [x]; a conditional
one is turned round over a jmp [x]), so no register or flag changes. Each line is then assembled on its
own and compared with the original bytes; any that differ are written as the original bytes (with the
NASM text as a comment), so the result is the same code, instruction for instruction.
"""
import capstone, struct, subprocess, sys, os, re, tempfile

here = os.path.dirname(os.path.abspath(__file__))
d = open(os.path.join(here, '..', 'out', 'bm95.exe'), 'rb').read()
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
for l in open(os.path.join(here, '..', 'out', 'names.csv'), encoding='utf-8'):
    p = l.split(',')
    try: names[int(p[0], 16)] = p[1]
    except ValueError: pass
NASM = next((p for p in (os.path.expandvars(r'%LOCALAPPDATA%\bin\NASM\nasm.exe'), r'C:\Program Files\NASM\nasm.exe')
             if os.path.exists(p)), 'nasm')

ranges, entries, data, replace, tables = [], {}, [], {}, []
for line in open(sys.argv[1], encoding='utf-8'):
    line = line.split('#', 1)[0].strip()
    if not line: continue
    w = line.split(None, 2)
    if w[0] == 'range': ranges.append((int(w[1], 16), int(w[2], 16)))
    elif w[0] == 'entry': entries[int(w[1], 16)] = w[2]
    elif w[0] == 'data': data.append((int(w[1], 16), int(w[2], 16)))
    elif w[0] == 'replace': replace[int(w[1], 16)] = w[2].split('|')
    elif w[0] == 'table': tables.append((int(w[1], 16), int(w[2], 0)))
def inside(a): return any(s <= a < e for s, e in ranges) and not any(s <= a < e for s, e in data)

md = capstone.Cs(capstone.CS_ARCH_X86, capstone.CS_MODE_32)
md.detail = True
SEG = re.compile(r'\b(cs|ds|es|fs|gs|ss):\[')
STRING_OPS = re.compile(r'^(rep |repe |repne )?(movs|stos|lods|scas|cmps)[bwd]$')
def nasm_text(i):
    if STRING_OPS.match(i.mnemonic):
        return i.mnemonic                      # the implicit operands: NASM wants the bare mnemonic
    t = (i.mnemonic + ' ' + i.op_str).strip()
    t = t.replace('xword ptr', 'tword').replace(' ptr ', ' ')
    t = re.sub(r'(byte|word|dword|qword|tword) (cs|ds|es|fs|gs|ss):\[', r'\1 [\2:', t)
    t = SEG.sub(lambda m: '[' + m.group(1) + ':', t)
    t = re.sub(r'\bst\((\d)\)', r'st\1', t)
    return t

insns = []                                      # (addr, bytes, kind, text, target)
for s, e in ranges:
    a = s
    while a < e:
        skip = next((de for ds_, de in data if ds_ <= a < de), None)
        if skip: a = skip; continue
        i = next(md.disasm(rd(a, 16), a), None)
        if i is None: raise SystemExit('undecodable at %x' % a)
        if a + i.size > e: raise SystemExit('%x: %s %s runs past the range end %x (padding? mark it data)' % (a, i.mnemonic, i.op_str, e))
        kind, target = 'plain', None
        if i.group(capstone.CS_GRP_JUMP) or i.group(capstone.CS_GRP_CALL):
            ops = i.operands
            if ops and ops[0].type == capstone.x86.X86_OP_IMM:
                kind, target = ('call' if i.group(capstone.CS_GRP_CALL) else 'jump'), ops[0].imm
        insns.append((i.address, bytes(i.bytes), kind, nasm_text(i), target, i.mnemonic))
        a += i.size

# a range must end on a way out (ret, jmp) or run into the next range: else the end was cut short
for s_, e_ in ranges:
    last = [ins for ins in insns if s_ <= ins[0] < e_]
    if last and not (last[-1][5] in ('ret', 'jmp', 'int3') or any(rs == e_ for rs, re_ in ranges)):
        raise SystemExit('range %x-%x ends on %x %s: not a ret or jmp (cut short?)' % (s_, e_, last[-1][0], last[-1][3]))

# jump tables: their entries are targets too, and the code reading them is pointed at the copy
table_targets = {}
for ta, n in tables:
    table_targets[ta] = [struct.unpack('<I', rd(ta + 4 * k, 4))[0] for k in range(n)]
for idx, ins in enumerate(insns):
    a_, b_, k_, t_, tg_, mn_ = ins
    for ta in table_targets:
        if ('0x%x' % ta) in t_:
            insns[idx] = (a_, b_, 'tableref', t_.replace('0x%x' % ta, 'T_%x' % ta), tg_, mn_)
targets = {t for (_, _, k, _, t, _) in insns if t is not None}
targets |= {t for v in table_targets.values() for t in v}
labels = {t for t in targets if inside(t)} | set(entries)
external = sorted({t for t in targets if not inside(t)})
starts = {a for (a, _, _, _, _, _) in insns}
for t in sorted(labels):
    if t not in starts: raise SystemExit('%x: a label or entry that is not at an instruction (padding before it? mark it data)' % t)

# check the plain instructions: each assembled alone must give the original bytes
plain = [(a, b, t) for (a, b, k, t, _, _) in insns if k == 'plain' and a not in replace]
with tempfile.TemporaryDirectory() as tmp:
    src = os.path.join(tmp, 'c.asm')
    with open(src, 'w') as f:
        f.write('bits 32\n')
        for a, b, t in plain: f.write('%s\n' % t)
    lst = os.path.join(tmp, 'c.lst')
    r = subprocess.run([NASM, '-f', 'bin', '-o', os.path.join(tmp, 'c.bin'), '-l', lst, src], capture_output=True, text=True)
    bad_lines = set()
    for m in re.finditer(r'c\.asm:(\d+): error', r.stderr): bad_lines.add(int(m.group(1)))
    got = {}
    if os.path.exists(lst):
        cur = None
        for line in open(lst):
            m = re.match(r'\s*(\d+)\s+[0-9A-F]{8}\s+([0-9A-F\[\]()]+)(-?)\s', line)
            if m:
                n = int(m.group(1))
                got.setdefault(n, '')
                got[n] += re.sub(r'[\[\]()]', '', m.group(2))
same = {}
for k, (a, b, t) in enumerate(plain):
    line = k + 2
    same[a] = line not in bad_lines and got.get(line, '').lower() == b.hex()

out = []
out.append('; generated by tools/x87asm.py from %s -- the runtime\'s x87 code, instruction for instruction' % os.path.basename(sys.argv[1]))
out.append('bits 32')
out.append('%ifidn __OUTPUT_FORMAT__, win32')
out.append('  %define SYM(x) _ %+ x')
out.append('%else')
out.append('  %define SYM(x) x')
out.append('%endif')
out.append('section .text')
for a, nm in sorted(entries.items()): out.append('global SYM(%s)' % nm)
out.append('')
copied = 0
for (a, b, k, t, tg, mn) in insns:
    if a in entries:
        out.append('')
        out.append('SYM(%s):                    ; %x %s' % (entries[a], a, names.get(a, '')))
    elif a in labels:
        out.append('L_%x:' % a)
    if a in replace:
        for r_ in replace[a]: out.append('    %-40s ; (by hand: was %s)' % (r_.strip(), t))
        continue
    if k == 'tableref':
        out.append('    %-40s ; %x (the table copied below)' % (t, a))
        continue
    if k == 'plain':
        if same[a]: out.append('    %-40s ; %x' % (t, a))
        else:
            out.append('    db %-37s ; %x  %s' % (', '.join('0x%02x' % x for x in b), a, t))
            copied += 1
        continue
    if inside(tg):
        dest = 'SYM(%s)' % entries[tg] if tg in entries else 'L_%x' % tg
        out.append('    %-40s ; %x' % ('%s %s' % (mn, dest), a))
    else:
        slot = 'X_%x' % tg
        if k == 'call' or mn == 'jmp': out.append('    %-40s ; %x -> %s' % ('%s [%s]' % (mn, slot), a, names.get(tg, hex(tg))))
        else:                                  # jcc out: turn it round over an indirect jmp
            inv = {'je': 'jne', 'jne': 'je', 'ja': 'jbe', 'jbe': 'ja', 'jb': 'jae', 'jae': 'jb', 'jg': 'jle',
                   'jle': 'jg', 'jl': 'jge', 'jge': 'jl', 'js': 'jns', 'jns': 'js', 'jp': 'jnp', 'jnp': 'jp',
                   'jo': 'jno', 'jno': 'jo'}[mn]
            out.append('    %-40s ; %x -> %s' % ('%s S_%x' % (inv, a), a, names.get(tg, hex(tg))))
            out.append('    jmp [%s]' % slot)
            out.append('S_%x:' % a)
out.append('')
out.append('section .data')
out.append('; where branches out of the ranges go (the game\'s own code)')
for t in external: out.append('X_%x: dd 0x%x                        ; %s' % (t, t, names.get(t, '')))
for ta, v in table_targets.items():
    out.append('; the jump table at 0x%x, pointing here' % ta)
    out.append('T_%x:' % ta)
    for t in v: out.append('    dd %s' % ('SYM(%s)' % entries[t] if t in entries else 'L_%x' % t))
open(sys.argv[2], 'w').write('\n'.join(out).replace('%%%%', '..') + '\n')
print('%d instructions, %d copied as bytes, %d labels, %d branches out' % (len(insns), copied, len(labels), len(external)))
