"""Run the port install's game once (it records or replays a session as its bmport.ini says) and wait for it.

    replay.py [timeout seconds, default 120] [--exe [path to bmport.exe]]

By default BM95.EXE runs (with the hook DLL beside it). --exe, or the environment variable BMPORT_EXE (a path, or 1),
runs the standalone bmport.exe instead -- the install's own bmport.exe unless a path is given -- in the install's
folder, where it finds BM95.EXE and bmport.ini.
"""
import os, subprocess, sys, time
inst = r'C:\Users\seamus\Desktop\claude-code\atomic-bomberman\installs\port'
args = sys.argv[1:]
exe = os.environ.get('BMPORT_EXE') or None
if '--exe' in args:
    i = args.index('--exe')
    exe = args[i + 1] if i + 1 < len(args) and not args[i + 1].replace('.', '', 1).isdigit() else '1'
    del args[i:i + (2 if exe != '1' else 1)]
if exe == '1':
    exe = inst + r'\bmport.exe'
cmd = [exe] if exe else [inst + r'\BM95.EXE']
t = time.time()
p = subprocess.Popen(cmd, cwd=inst)
try:
    rc = p.wait(timeout=float(args[0]) if args else 120)
    print('exited', rc, 'after %.1f s' % (time.time() - t))
except subprocess.TimeoutExpired:
    p.kill(); print('killed after timeout')
