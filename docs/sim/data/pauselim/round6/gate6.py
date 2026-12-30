import sys, os, re, csv, subprocess, tempfile, shutil, json
from concurrent.futures import ThreadPoolExecutor
G = 'C:/wt/pause6_s/g'; EXE = sys.argv[3]
OK = dict(KILN_OWNERKILN_BRACKET='nom', RX_KILN_MAX='1355', RX_MAX_H='60')
PL = {'ok3': (dict(OK, RX_VARIANT='5'), 'L.txt'), 'ok3_1z': (dict(OK, RX_VARIANT='5', RX_ONEZONE='1'), 'L_oz.txt'), 'large_1z': (dict(RX_PRESET='size_6h_3z', RX_MAX_H='60', RX_ONEZONE='1'), 'preset_large.txt')}
CONE = {'6': 15}
def run(r):
    plant, pwr, env = r
    env0, gf = PL[plant]
    e = dict(os.environ, RX_QUIET='1', RX_PROF='15'); e.update(env0); e['RX_FILE'] = os.path.join(G, gf)
    px = float(pwr) * (1.0)
    if px != 1.0: e['RX_PWR_X'] = '%g' % px
    e.update({k: str(v) for k, v in env.items()})
    cwd = tempfile.mkdtemp(prefix='g6_')
    try: t = subprocess.run([EXE], env=e, cwd=cwd, capture_output=True, text=True, errors='replace', timeout=3000).stdout
    finally: shutil.rmtree(cwd, ignore_errors=True)
    m = re.search(r"^ROW .*? end of run (\d+) s = ([\d.]+) h .*finished (\d) faulted (\d)", t, re.M)
    fin, flt = (int(m.group(3)), int(m.group(4))) if m else (-1, -1)
    fs = re.search(r"FINSHORT ([^\n]*?) zone (\d) at (\d+) s|FINSHORT guard 1 safety thermocouple end[^\n]* at (\d+) s", t)
    tr = re.search(r"^TRIP (?:(?!abort copy).)*? t=(\d+) s \(([\d.]+) h\) zone (\d+) (guard \d+ \([^)]*\)|Pico S\d+)(?:(?!abort copy).)*$", t, re.M)
    st = 'REFUSED' if 'START REFUSED' in t else 'FINSHORT' if fs else 'FAULT' if flt == 1 else 'FINISHED' if fin == 1 else 'UNFINISHED' if m else 'NORESULT'
    rr = re.search(r"^RESULT .*? cone_bot_mid_top (\S+) (\S+) (\S+) peakS (\S+) (\S+) (\S+)", t, re.M)
    return dict(plant=plant, pwr=pwr, env=json.dumps(env), state=st, detail=(tr.group(4)+' '+tr.group(2)) if tr and st == 'FAULT' else (fs.group(1) if fs else ''), end_h=m.group(2) if m else '', cones='/'.join(rr.groups()[:3]) if rr else '', peak=max(float(x) for x in rr.groups()[3:]) if rr else '')
which = sys.argv[1]; W = int(sys.argv[2]); rows = []
if which == 'ok3':
    rows.append(('ok3', '0.93', {}))
    for l in range(1108, 1136, 3): rows.append(('ok3', '0.93', dict(RX_PAUSE_AT_C=l, RX_PAUSE_S=60)))
elif which == 'peaks':
    for pw in ('1.0', '0.9'): rows.append(('ok3_1z', pw, {}))
elif which == 'big':
    pk = json.loads(sys.argv[4])
    for pw in ('1.0', '0.9'):
        for d in (100, 60, 40, 20): rows.append(('ok3_1z', pw, dict(RX_PAUSE_AT_C=int(pk[pw]) - d, RX_PAUSE_S=60)))
out = 'C:/wt/pause6_s/res6_%s.csv' % which
with ThreadPoolExecutor(W) as ex, open(out, 'w', newline='') as fh:
    w = csv.DictWriter(fh, ['plant', 'pwr', 'env', 'state', 'detail', 'end_h', 'cones', 'peak']); w.writeheader()
    for r in ex.map(run, rows): w.writerow(r); fh.flush(); print(r, flush=True)
