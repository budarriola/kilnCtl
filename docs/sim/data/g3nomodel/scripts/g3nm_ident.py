#!/usr/bin/env python3
"""A zone WITH a stored model must behave byte-identically: fires model-bearing rows (L gains, K/tau/dead + loss curve) with G3NM=0 and G3NM=255 (every
candidate bit on) and compares the whole stdout (the wall-clock token removed). usage: g3nm_ident.py <out.txt> [--workers 12]"""
import sys, os, re, subprocess, tempfile, shutil, hashlib
from concurrent.futures import ThreadPoolExecutor
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import g3nm_lib as L
W = int(sys.argv[sys.argv.index('--workers') + 1]) if '--workers' in sys.argv else 12
def full(env, m):
    e = dict(os.environ, RX_QUIET='1', G3NM=str(m)); e.update({k: str(v) for k, v in env.items()})
    cwd = tempfile.mkdtemp(prefix='g3i_')
    try: p = subprocess.run([L.EXE], env=e, cwd=cwd, capture_output=True, text=True, errors='replace', timeout=3000)
    finally: shutil.rmtree(cwd, ignore_errors=True)
    return re.sub(r'wall [\d.]+ s', 'wall X s', p.stdout + p.stderr)
jobs = []
for g, oz in (('L', 0), ('L_oz', 1)):
    for br in (('nom', 'low', 'high', 'asrun') if not oz else ('nom',)):
        for prof in (14, 15, 16, 901, 902):
            for fault in (None, 'weld', 'swap'):
                if oz and fault == 'swap': continue
                e = dict(RX_FILE=L.G + g + '.txt', RX_VARIANT=4, KILN_OWNERKILN_BRACKET=br, RX_KILN_MAX=1355, RX_MAX_H=20, RX_PROF=prof)
                if oz: e['RX_ONEZONE'] = 1
                if fault == 'weld': e.update(RX_FAULT='weld', RX_FAULT_AT=300, RX_FAULT_ZONE=0 if oz else 1, RX_NOCT=1)
                if fault == 'swap': e.update(RX_FAULT='swap', RX_FAULT_AT=300, RX_FAULT_ZONE=0, RX_SWAP_WITH=2)
                jobs.append(('%s %s p%d %s' % (g, br, prof, fault), e))
def one(j):
    a = full(j[1], 0); b = full(j[1], 255)
    return j[0], a == b, len(a), hashlib.md5(a.encode()).hexdigest()[:8]
with ThreadPoolExecutor(W) as ex: res = list(ex.map(one, jobs))
bad = [r for r in res if not r[1]]
with open(sys.argv[1], 'w') as f:
    for r in res: f.write('%s %s %d %s\n' % ('SAME' if r[1] else 'DIFF', r[0], r[2], r[3]))
    f.write('rows %d identical %d different %d\n' % (len(res), len(res) - len(bad), len(bad)))
print('rows', len(res), 'different', len(bad))
