import sys, os, re, csv, subprocess, tempfile, shutil
sys.path.insert(0, 'C:/wt/g3early_s/sw')
import run as R
from concurrent.futures import ThreadPoolExecutor
exes = sys.argv[1:-1]; out = sys.argv[-1]
G = 'C:/wt/g3early_s/g2'
cfgs = []
for pl, gs in (('ok3_3z', ['L','B']), ('own2_3z', ['L','B']), ('ok3_1z', ['L_oz','B_oz'])):
    for g in gs:
        for p in (100, 110, 120):
            for pw in (0.9,):
                cfgs.append(dict(pl=pl,g=g,prof=p,pw=pw,st=20,noise=0,lag=0,seed=5))
def env(j, extra):
    e = dict(os.environ, RX_QUIET='1', RX_FILE=os.path.join(G, j['g'] + '.txt'), RX_PROF=str(j['prof']), RX_PWR_X=str(j['pw']), RX_SEED='5', RX_MAX_H='40', RX_NOCT='1', RX_START_C='20')
    e.update({k: str(v) for k, v in R.PL[j["pl"]].items()}); e.update({k: str(v) for k, v in extra.items()}); return e
def go(exe, e):
    return subprocess.run([exe], env=e, capture_output=True, text=True, errors='replace', timeout=3000).stdout
def parse(t):
    tr = re.search(r"^TRIP .*? t=(\d+) s \(([\d.]+) h\) zone (\d+) (guard \d+|Pico S\d+)[^\n]*?true sensor node ([\d. -]+) C\]", t, re.M)
    m = re.search(r"^ROW .*? end of run (\d+) s .*finished (\d) faulted (\d)", t, re.M)
    if tr: return f"{tr.group(4)}@{tr.group(1)}", tr.group(5).strip().replace('  ',' ')
    return ('RUN' if not m else 'END%s@%s' % (m.group(2), m.group(1))), ''
def job(a):
    exe, j, z, tag, tw = a
    t = go(exe, env(j, dict(RX_FAULT='weld', RX_FAULT_ZONE=z, RX_FAULT_T=tw)))
    f, tn = parse(t)
    return dict(exe=os.path.basename(exe), cfg=f"{j['pl']}/{j['g']}/{j['prof']}/{j['pw']}", zone=z, point=tag, tw=tw, result=f, true=tn)
work = []
for j in cfgs:
    base = tempfile.mkdtemp(prefix='wl_'); tf = os.path.join(base, 't.csv')
    t = go(exes[0], env(j, dict(RX_TRACE2=tf, RX_MAX_H='40')))
    res, _ = parse(t)
    if res.startswith('guard'): continue
    rows = list(csv.reader(open(tf))); h = rows[0]; rows = rows[1:]
    nz = 1 if j['pl'].endswith('1z') else 3
    for z in range(nz):
        ri = h.index('r%d' % z); rd = [float(r[ri]) for r in rows]; ts = [int(r[0]) for r in rows]
        pk = max(rd)
        pts = [('start', 1)]
        for lv in (100, 300, 600, 1000):
            for tt, x in zip(ts, rd):
                if x >= lv: pts.append(('at%d' % lv, tt)); break
        for tt, x in zip(ts, rd):
            if x >= pk - 30: pts.append(('peak-30', tt)); break
        for tag, tw in pts:
            for e in exes: work.append((e, j, z, tag, tw))
    shutil.rmtree(base, ignore_errors=True)
with ThreadPoolExecutor(4) as ex: rs = list(ex.map(job, work))
with open(out, 'w', newline='') as f:
    w = csv.DictWriter(f, fieldnames=list(rs[0])); w.writeheader(); w.writerows(rs)
print(len(rs))
