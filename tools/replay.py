"""Run the port install's game once (it records or replays a session as its bmport.ini says) and wait for it.

    replay.py [timeout seconds, default 120] [--exe [path to bmport.exe]] [--linux]

By default BM95.EXE runs (with the hook DLL beside it). --exe, or the environment variable BMPORT_EXE (a path, or 1),
runs the standalone bmport.exe instead -- the install's own bmport.exe unless a path is given -- in the install's
folder, where it finds BM95.EXE and bmport.ini.
"""
import os, subprocess, sys, time
# the install to run: BMPORT_INSTALL, else atomic-bomberman/installs/port beside this repository
inst = os.environ.get('BMPORT_INSTALL') or os.path.normpath(os.path.join(
    os.path.dirname(os.path.abspath(__file__)), '..', '..', 'atomic-bomberman', 'installs', 'port'))
args = sys.argv[1:]
exe = os.environ.get('BMPORT_EXE') or None
if '--exe' in args:
    i = args.index('--exe')
    exe = args[i + 1] if i + 1 < len(args) and not args[i + 1].replace('.', '', 1).isdigit() else '1'
    del args[i:i + (2 if exe != '1' else 1)]
if exe == '1':
    exe = inst + r'\bmport.exe'
cmd = [exe] if exe else [inst + r'\BM95.EXE']
# --linux (or BMPORT_LINUX=1): the native i386 build (hook/build/linux/bmport) under WSL, on the same install
linux = os.environ.get('BMPORT_LINUX') == '1'
if '--linux' in args:
    args.remove('--linux')
    linux = True
if linux:
    def wsl_path(w):
        w = os.path.abspath(w)
        return '/mnt/' + w[0].lower() + w[2:].replace(os.sep, '/')
    here = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
    cmd = ['wsl', '-e', wsl_path(os.path.join(here, 'hook', 'build', 'linux', 'bmport')), '--game', wsl_path(inst)]
t = time.time()
p = subprocess.Popen(cmd, cwd=inst)
try:
    rc = p.wait(timeout=float(args[0]) if args else 120)
    print('exited', rc, 'after %.1f s' % (time.time() - t))
except subprocess.TimeoutExpired:
    p.kill(); print('killed after timeout')
