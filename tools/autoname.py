"""The naming pass's automatic part: a name and module for every function that can be had mechanically.

In order of trust:
  1. tools/names/seed.csv    -- identified by hand
  2. tools/names/*.csv       -- the reading pass's names, one file per batch (name, module, summary)
  3. a debug string naming the function ("you_getinput(): ...")
  4. a single-import wrapper  -- a small function whose only outside call is one Windows import
Modules come from the names, the __FILE__ tags (out/modules.csv), and then the call graph: an untagged
function whose callers all sit in one module, between two functions of that module, joins it.

Writes out/names.csv (entry,name,module,how,summary) for ApplyNames.java, and prints what's left.
"""
import collections, csv, glob, os, re
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
OUT = ROOT / 'out'

funcs = {int(r['entry'], 16): r for r in csv.DictReader(open(OUT / 'modules.csv'))}
order = sorted(funcs)
callers = collections.defaultdict(set)
callees = collections.defaultdict(set)
for r in csv.DictReader(open(OUT / 'callgraph.csv')):
    a, b = int(r['caller'], 16), int(r['callee'], 16)
    callers[b].add(a); callees[a].add(b)
imports = collections.defaultdict(set)
for r in csv.DictReader(open(OUT / 'imports.csv')):
    if r['caller']: imports[int(r['caller'], 16)].add(r['function'])

names = {}            # entry -> (name, module, how, summary)

def take(path, how):
    for r in csv.DictReader(l for l in open(path, encoding='utf-8-sig') if not l.startswith('#')):
        e = int(r['entry'], 16)
        if e in funcs and e not in names:
            names[e] = (r['name'], r.get('module', '') or '', how, r.get('summary', '') or '')

take(ROOT / 'tools/names/seed.csv', 'seed')
for p in sorted(glob.glob(str(ROOT / 'tools/names/batch_*.csv'))):
    if p.endswith('_globals.csv'): continue
    take(p, 'read:' + Path(p).stem)

ident = re.compile(r'^[a-z][a-z0-9]*(_[A-Za-z0-9_]+|[A-Z][A-Za-z0-9]*)$')
for e, r in funcs.items():
    if e in names: continue
    h = r['hints'].split()
    if len(h) == 1 and ident.match(h[0]):
        names[e] = (h[0], r['module'].replace('.c', ''), 'debug string', '')
for e, r in funcs.items():
    if e in names: continue
    imp = imports.get(e, set())
    if len(imp) == 1 and int(r['size']) < 64 and not callees.get(e):
        i = next(iter(imp))
        names[e] = ('call_' + i.lstrip('#'), '', 'import wrapper', 'calls %s' % i)

# modules: from the name, the __FILE__ tags, then callers + neighbours
module = {}
for e, r in funcs.items():
    m = r['module'].replace('.c', '')
    if e in names and names[e][1]: m = names[e][1]
    module[e] = m
for _ in range(3):
    for i, e in enumerate(order):
        if module[e]: continue
        cm = {module[c] for c in callers.get(e, ()) if module.get(c)}
        prev = next((module[order[j]] for j in range(i - 1, -1, -1) if module[order[j]]), '')
        nxt = next((module[order[j]] for j in range(i + 1, len(order)) if module[order[j]]), '')
        if len(cm) == 1 and next(iter(cm)) in (prev, nxt):
            module[e] = next(iter(cm))

# one name per function: a name already used gets its address appended (the first keeps it)
used = set()
for e in order:
    if e not in names: continue
    n = names[e]
    if n[0] in used: names[e] = (n[0] + '_%x' % e,) + n[1:]
    used.add(names[e][0])

with open(OUT / 'names.csv', 'w', newline='', encoding='utf-8') as f:
    w = csv.writer(f)
    w.writerow(['entry', 'name', 'module', 'how', 'summary'])
    for e in order:
        n = names.get(e)
        w.writerow(['%x' % e, n[0] if n else '', module[e], n[2] if n else '', n[3] if n else ''])

hows = collections.Counter(n[2].split(':')[0] for n in names.values())
print('%d functions: %d named (%s), %d with a module' % (
    len(funcs), len(names), ', '.join('%s %d' % kv for kv in hows.most_common()), sum(1 for m in module.values() if m)))
regions = [('game', 0x401000, 0x42dae0), ('GNW95', 0x42dae0, 0x444550), ('libraries + runtime', 0x444550, 0x458000)]
for label, a, b in regions:
    left = [e for e in order if a <= e < b and e not in names]
    print('  %-20s %4d left to name (%d KB of code)' % (label, len(left), sum(int(funcs[e]['size']) for e in left) // 1024))
