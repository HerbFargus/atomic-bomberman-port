"""GNW's keyboard maps (stage 2.2c): what each kb_map_ascii_* function leaves in the key table, for each
keyboard layout, by running the function's own instructions on a small x86 interpreter.

    python tools/kbmap.py > hook/gnw_kbmaps.inc

The table (0x4a1fa0) is 256 keys (DirectInput scan codes) x 6 words; the functions fill it with 0xff and store
codes, choosing the physical key for a character by the layout (0x4a2ca4: 0 US, 1 French, 2 German, 3 Italian,
4 Spanish). Nothing else is read. The output is C++: per function, the layouts grouped by identical result, and
for each group the words that differ from the table it starts from (all 0xffff for the US map; the US map's
result for the others, which call it first).
"""
import capstone, struct, sys, os
from capstone.x86 import X86_OP_IMM, X86_OP_MEM, X86_OP_REG

here = os.path.dirname(os.path.abspath(__file__))
d = open(os.path.join(here, '..', 'out', 'bm95.exe'), 'rb').read()
CODE = d[0x400:0x400 + 0x57000]
TABLE, TABLE_END, LAYOUT = 0x4a1fa0, 0x4a1fa0 + 0xc00, 0x4a2ca4
MEMSET, US = 0x451940, 0x435ec8
FUNCS = [('english_us', 0x435ec8), ('french', 0x438500), ('german', 0x438c6c), ('italian', 0x4395f8), ('spanish', 0x439c34)]
md = capstone.Cs(capstone.CS_ARCH_X86, capstone.CS_MODE_32)
md.detail = True
REG32 = {'eax', 'ebx', 'ecx', 'edx', 'esi', 'edi', 'ebp', 'esp'}

def insn_at(a):
    return next(md.disasm(CODE[a - 0x401000:a - 0x401000 + 16], a))

class Cpu:
    def __init__(self, layout):
        self.r = {k: 0 for k in REG32}
        self.r['esp'] = 0x100000
        self.mem = {}
        self.layout = layout
        self.f = {'zf': 0, 'sf': 0, 'cf': 0, 'of': 0}
        self.stack = {}
        self.layout_written = None
    # registers, including the 16- and 8-bit views
    def get(self, name):
        if name in REG32: return self.r[name]
        base = {'ax': 'eax', 'bx': 'ebx', 'cx': 'ecx', 'dx': 'edx', 'si': 'esi', 'di': 'edi', 'bp': 'ebp'}
        if name in base: return self.r[base[name]] & 0xffff
        lo = {'al': 'eax', 'bl': 'ebx', 'cl': 'ecx', 'dl': 'edx'}
        hi = {'ah': 'eax', 'bh': 'ebx', 'ch': 'ecx', 'dh': 'edx'}
        if name in lo: return self.r[lo[name]] & 0xff
        if name in hi: return self.r[hi[name]] >> 8 & 0xff
        raise SystemExit('register ' + name)
    def set(self, name, v):
        v &= 0xffffffff
        if name in REG32: self.r[name] = v; return
        base = {'ax': 'eax', 'bx': 'ebx', 'cx': 'ecx', 'dx': 'edx', 'si': 'esi', 'di': 'edi', 'bp': 'ebp'}
        if name in base: self.r[base[name]] = self.r[base[name]] & 0xffff0000 | v & 0xffff; return
        lo = {'al': 'eax', 'bl': 'ebx', 'cl': 'ecx', 'dl': 'edx'}
        hi = {'ah': 'eax', 'bh': 'ebx', 'ch': 'ecx', 'dh': 'edx'}
        if name in lo: self.r[lo[name]] = self.r[lo[name]] & 0xffffff00 | v & 0xff; return
        if name in hi: self.r[hi[name]] = self.r[hi[name]] & 0xffff00ff | (v & 0xff) << 8; return
        raise SystemExit('register ' + name)
    def addr(self, i, op):
        m = op.mem
        a = m.disp
        if m.base: a += self.get(i.reg_name(m.base))
        if m.index: a += self.get(i.reg_name(m.index)) * m.scale
        return a & 0xffffffff
    def load(self, a, n):
        if a == LAYOUT and n == 4: return self.layout
        if 0xf0000 <= a < 0x110000:
            return sum(self.stack.get(a + k, 0) << 8 * k for k in range(n))
        if all(a + k in self.mem for k in range(n)):
            return sum(self.mem[a + k] << 8 * k for k in range(n))
        raise SystemExit('read of %x (%d bytes)' % (a, n))
    def store(self, a, n, v):
        if 0xf0000 <= a < 0x110000:
            for k in range(n): self.stack[a + k] = v >> 8 * k & 0xff
            return
        if a == LAYOUT and n == 4:                   # (a map that sets the layout itself)
            self.layout = v
            self.layout_written = v
            return
        if not (TABLE <= a and a + n <= TABLE_END): raise SystemExit('write outside the table: %x' % a)
        for k in range(n): self.mem[a + k] = v >> 8 * k & 0xff
    def val(self, i, op, size):
        if op.type == X86_OP_IMM: return op.imm & ((1 << 8 * size) - 1)
        if op.type == X86_OP_REG: return self.get(i.reg_name(op.reg))
        return self.load(self.addr(i, op), op.size)
    def put(self, i, op, v):
        if op.type == X86_OP_REG: self.set(i.reg_name(op.reg), v)
        else: self.store(self.addr(i, op), op.size, v & ((1 << 8 * op.size) - 1))
    def flags_sub(self, a, b, size):
        bits = 8 * size
        m = (1 << bits) - 1
        r = (a - b) & m
        self.f = {'zf': r == 0, 'sf': r >> bits - 1 & 1, 'cf': a & m < b & m,
                  'of': ((a ^ b) & (a ^ r)) >> bits - 1 & 1}
        return r
    def flags_logic(self, r, size):
        bits = 8 * size
        r &= (1 << bits) - 1
        self.f = {'zf': r == 0, 'sf': r >> bits - 1 & 1, 'cf': 0, 'of': 0}
        return r
    def cond(self, mn):
        f = self.f
        return {'je': f['zf'], 'jne': not f['zf'], 'jb': f['cf'], 'jae': not f['cf'], 'jbe': f['cf'] or f['zf'],
                'ja': not f['cf'] and not f['zf'], 'jl': f['sf'] != f['of'], 'jge': f['sf'] == f['of'],
                'jle': f['zf'] or f['sf'] != f['of'], 'jg': not f['zf'] and f['sf'] == f['of'],
                'js': f['sf'], 'jns': not f['sf']}[mn]

    def run(self, entry, calls):
        ret_to = [None]
        self.r['esp'] -= 4
        a = entry
        steps = 0
        while True:
            steps += 1
            if steps > 200000: raise SystemExit('runaway')
            i = insn_at(a)
            nxt = a + i.size
            mn, ops = i.mnemonic, i.operands
            size = ops[0].size if ops else 4
            if mn == 'ret':
                if len(ret_to) == 1: return
                a = ret_to.pop()
                self.r['esp'] += 4
                continue
            if mn == 'call':
                t = ops[0].imm
                calls.append(t)
                if t == MEMSET:                       # memset(eax, edx, ebx)
                    for k in range(self.r['ebx']): self.store(self.r['eax'] + k, 1, self.r['edx'])
                    a = nxt
                    continue
                ret_to.append(nxt)
                self.r['esp'] -= 4
                a = t
                continue
            if mn == 'jmp': a = ops[0].imm; continue
            if mn.startswith('j'):
                a = ops[0].imm if self.cond(mn) else nxt
                continue
            if mn == 'push':
                self.r['esp'] -= 4; self.store(self.r['esp'], 4, self.val(i, ops[0], 4))
            elif mn == 'pop':
                self.put(i, ops[0], self.load(self.r['esp'], 4)); self.r['esp'] += 4
            elif mn == 'mov': self.put(i, ops[0], self.val(i, ops[1], ops[1].size))
            elif mn == 'movzx': self.put(i, ops[0], self.val(i, ops[1], ops[1].size))
            elif mn == 'lea': self.put(i, ops[0], self.addr(i, ops[1]))
            elif mn == 'cmp': self.flags_sub(self.val(i, ops[0], size), self.val(i, ops[1], size), size)
            elif mn == 'sub': self.put(i, ops[0], self.flags_sub(self.val(i, ops[0], size), self.val(i, ops[1], size), size))
            elif mn == 'add':
                r = self.val(i, ops[0], size) + self.val(i, ops[1], size)
                self.put(i, ops[0], self.flags_logic(r, size))
            elif mn == 'test': self.flags_logic(self.val(i, ops[0], size) & self.val(i, ops[1], size), size)
            elif mn == 'and': self.put(i, ops[0], self.flags_logic(self.val(i, ops[0], size) & self.val(i, ops[1], size), size))
            elif mn == 'or': self.put(i, ops[0], self.flags_logic(self.val(i, ops[0], size) | self.val(i, ops[1], size), size))
            elif mn == 'xor': self.put(i, ops[0], self.flags_logic(self.val(i, ops[0], size) ^ self.val(i, ops[1], size), size))
            elif mn == 'shl': self.put(i, ops[0], self.flags_logic(self.val(i, ops[0], size) << self.val(i, ops[1], 1), size))
            elif mn == 'imul' and len(ops) == 3:
                self.put(i, ops[0], self.val(i, ops[1], size) * self.val(i, ops[2], size))
            elif mn == 'imul' and len(ops) == 2:
                self.put(i, ops[0], self.val(i, ops[0], size) * self.val(i, ops[1], size))
            elif mn == 'inc': self.put(i, ops[0], self.val(i, ops[0], size) + 1)
            elif mn == 'dec': self.put(i, ops[0], self.val(i, ops[0], size) - 1)
            elif mn == 'nop': pass
            else: raise SystemExit('%x: %s %s' % (a, mn, i.op_str))
            a = nxt

def table_after(entry, layout):
    cpu = Cpu(layout)
    calls = []
    cpu.run(entry, calls)
    words = [cpu.mem.get(TABLE + 2 * k, None) for k in range(0x600)]
    hi = [cpu.mem.get(TABLE + 2 * k + 1, None) for k in range(0x600)]
    return tuple(None if words[k] is None else words[k] | hi[k] << 8 for k in range(0x600)), (calls, cpu.layout_written)

# DirectInput's names for the scan codes, for readability
DIK = {0x01: 'ESCAPE', 0x0e: 'BACK', 0x0f: 'TAB', 0x1c: 'RETURN', 0x1d: 'LCONTROL', 0x2a: 'LSHIFT', 0x36: 'RSHIFT',
       0x38: 'LMENU', 0x39: 'SPACE', 0x3a: 'CAPITAL', 0x45: 'NUMLOCK', 0x46: 'SCROLL', 0x9d: 'RCONTROL', 0xb8: 'RMENU',
       0xc7: 'HOME', 0xc8: 'UP', 0xc9: 'PRIOR', 0xcb: 'LEFT', 0xcd: 'RIGHT', 0xcf: 'END', 0xd0: 'DOWN', 0xd1: 'NEXT',
       0xd2: 'INSERT', 0xd3: 'DELETE'}

def code(v):
    if 0x20 <= v < 0x7f and chr(v) not in "'\\": return "'%s'" % chr(v)
    return '0x%x' % v

def main():
    out = []
    out.append('// generated by tools/kbmap.py from BM95.EXE\'s kb_map_ascii_* (run on each layout): the key table\'s')
    out.append('// words each map leaves, as {scan code, field, code}: fields 1 plain, 2 Shift, 3 left Alt, 4 right Alt,')
    out.append('// 5 Ctrl (field 0 isn\'t written by them). Layouts grouped where the result is the same; the group with')
    out.append('// layout 2 is every value that isn\'t 0, 1, 3 or 4.')
    us = {L: table_after(US, L)[0] for L in range(8)}
    for L in (5, 6, 7):                              # (every map tests for 0, 1, 3 and 4 only)
        if us[L] != us[2]: raise SystemExit('layout %d differs from 2' % L)
    for name, entry in FUNCS:
        groups = {}
        for L in range(8):
            t, calls = table_after(entry, L)
            base = (0xffff,) * 0x600 if entry == US else us[L]
            if None in t: raise SystemExit('%s layout %d leaves words unwritten' % (name, L))
            diff = tuple((k, t[k]) for k in range(0x600) if t[k] != base[k])
            groups.setdefault(diff, []).append(L)
        out.append('')
        out.append('// %s: %d group(s)' % (name, len(groups)))
        for n, (diff, layouts) in enumerate(groups.items()):
            out.append('static const KeyWord k_%s_%d[] = {   // layouts %s' % (name, n, ', '.join(map(str, layouts))))
            for k, v in diff:
                key, field = k // 6, k % 6
                out.append('    {0x%02x, %d, %s},%s' % (key, field, code(v), '   // ' + DIK[key] if key in DIK else ''))
            out.append('};')
        out.append('static const KeyMapGroup k_%s[] = {' % name)
        for n, (diff, layouts) in enumerate(groups.items()):
            mask = sum(1 << L for L in layouts)
            out.append('    {0x%02x, k_%s_%d, %d},' % (mask, name, n, len(diff)))
        out.append('};')
    print('\n'.join(out))

if '--report' in sys.argv:
    for name, e in FUNCS:
        for L in range(6):
            t, (calls, lw) = table_after(e, L)
            print(name, L, 'calls', ' '.join('%x' % c for c in calls), 'layout written', lw)
else:
    main()
