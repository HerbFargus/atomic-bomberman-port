import subprocess, sys, time
inst = r'C:\Users\seamus\Desktop\claude-code\atomic-bomberman\installs\port'
t = time.time()
p = subprocess.Popen([inst + r'\BM95.EXE'], cwd=inst)
try:
    rc = p.wait(timeout=float(sys.argv[1]) if len(sys.argv) > 1 else 120)
    print('exited', rc, 'after %.1f s' % (time.time() - t))
except subprocess.TimeoutExpired:
    p.kill(); print('killed after timeout')
