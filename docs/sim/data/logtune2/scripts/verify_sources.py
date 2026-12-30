#!/usr/bin/env python3
"""LOGTUNE2 source byte checks. Run from the repository root:  python docs/sim/data/logtune2/scripts/verify_sources.py
Exit 0 only if (1) every line of sources.sha256 matches the bytes it names (a file in this tree or `git show <rev>:<path>`),
(2) the gains files of this study carry the numbers the LOGTUNE and the ownerkiln2 documents print, and (3) the logtune data this study reads
is byte-identical to commit 11fa073bf (the LOGTUNE study the prompt named)."""
import hashlib, os, re, subprocess, sys
HERE = os.path.dirname(os.path.abspath(__file__)); DATA = os.path.dirname(HERE)
ROOT = subprocess.run(['git', 'rev-parse', '--show-toplevel'], capture_output=True, text=True, cwd=HERE).stdout.strip()
bad = []
def sha(b): return hashlib.sha256(b).hexdigest()
def norm(b): return b.replace(b'\r\n', b'\n')  # a checkout with autocrlf must not change a verdict
def read(spec):
    if spec.startswith('git:'):
        rev, path = spec[4:].split(':', 1)
        r = subprocess.run(['git', 'show', '%s:%s' % (rev, path)], capture_output=True, cwd=ROOT)
        if r.returncode: raise FileNotFoundError(spec)
        return norm(r.stdout)
    return norm(open(os.path.join(ROOT, spec), 'rb').read())
n = 0
for line in open(os.path.join(DATA, 'sources.sha256'), encoding='utf-8'):
    line = line.strip()
    if not line or line.startswith('#'): continue
    h, spec = line.split(None, 1)
    n += 1
    try:
        if sha(read(spec)) != h: bad.append('hash mismatch: ' + spec)
    except Exception as e: bad.append('unreadable: %s (%s)' % (spec, e))
# (2) numbers
L = open(os.path.join(DATA, 'gains', 'L.txt')).read().replace('\r\n', '\n'); B = open(os.path.join(DATA, 'gains', 'B.txt')).read().replace('\r\n', '\n')
study = read('docs/sim/LOGTUNE_STUDY.md').decode('utf-8')
zl = {int(m.group(1)): m for m in re.finditer(r'RXZ (\d) kp (\S+) ki (\S+) kd (\S+) .*? k (\S+) tau (\S+) dead (\S+)', L)}
# file zone order: 0 bottom, 1 middle, 2 top; the study table lists top / middle / bottom
tab = {'Kp': ('0.0188', '0.0092', '0.0189'), 'K': ('1183', '2725', '1112'), 'tau': ('13570', '28810', '11480')}
for key, vals in tab.items():
    for v in vals:
        if v not in study: bad.append('number %s=%s not printed in LOGTUNE_STUDY.md' % (key, v))
def zone(z, g): return float(re.search(r'RXZ %d kp (\S+)' % z, L).group(1)) if g == 'kp' else None
exp = {2: (0.0188, 1183.0, 13570.0, 210.0), 1: (0.0092, 2725.0, 28810.0, 224.0), 0: (0.0189, 1112.0, 11480.0, 218.0)}
for z, (kp, k, tau, dead) in exp.items():
    m = zl.get(z)
    if not m: bad.append('zone %d missing in L.txt' % z); continue
    got = (float(m.group(2)), float(m.group(5)), float(m.group(6)), float(m.group(7)))
    if abs(got[0] - kp) > 6e-5 or abs(got[1] - k) > 1.0 or abs(got[2] - tau) > 5.0 or abs(got[3] - dead) > 1.0: bad.append('L.txt zone %d differs from the study table: %s vs %s' % (z, got, (kp, k, tau, dead)))
for z in range(3):
    m = re.search(r'RXZ %d kp (\S+) ki (\S+) kd (\S+)' % z, B)
    if not m or (float(m.group(1)), float(m.group(2)), float(m.group(3))) != (0.0371, 0.0001, 0.7476): bad.append('B.txt zone %d is not Kp 0.0371 Ki 0.0001 Kd 0.7476' % z)
if len(re.findall(r'ffon 0 ', B)) != 3 or 'ffon 1' in B: bad.append('B.txt must carry no model (ffon 0 in all three zones)')
if 'Kp 0.0371, Ki 0.0001, Kd 0.7476' not in study: bad.append('today\'s set not quoted in LOGTUNE_STUDY.md')
# (3) logtune data byte-identical to the named commit
for f in ('docs/sim/data/logtune/gains/logset.txt', 'docs/sim/data/logtune/gains/logset_nomodel.txt', 'docs/sim/data/logtune/gains/today.txt', 'docs/sim/LOGTUNE_STUDY.md'):
    try:
        if read(f) != read('git:11fa073bf:' + f): bad.append('differs from 11fa073bf: ' + f)
    except Exception as e: bad.append('unreadable %s (%s)' % (f, e))
for name, src in (('L.txt', 'logset.txt'), ('Ln.txt', 'logset_nomodel.txt'), ('B.txt', 'today.txt')):
    if norm(open(os.path.join(DATA, 'gains', name), 'rb').read()) != read('docs/sim/data/logtune/gains/' + src): bad.append('gains/%s is not the logtune %s byte for byte' % (name, src))
print('checked %d hashed sources, gains numbers and logtune byte identity' % n)
if bad:
    print('VERIFY FAILED'); [print('  ' + b) for b in bad]; sys.exit(1)
print('VERIFY OK')
