import sys, os, re, csv, subprocess, tempfile, shutil, json
from concurrent.futures import ThreadPoolExecutor
S = os.environ.get('G7_ROOT', 'C:/wt/pause7_s'); G = S + '/g'
EXES = {'base': S + '/obase/kilnctl_host_tests_sim_realexec.exe', 'fin': S + '/ofin/kilnctl_host_tests_sim_realexec.exe'}
OK = dict(KILN_OWNERKILN_BRACKET='nom', RX_KILN_MAX='1355', RX_MAX_H='60')
PL = {'ok3': (dict(OK, RX_VARIANT='5'), 'L.txt'), 'ok3_1z': (dict(OK, RX_VARIANT='5', RX_ONEZONE='1'), 'L_oz.txt'),
      'ok2': (dict(OK, RX_VARIANT='4'), 'L.txt'), 'ok3_1zn': (dict(OK, RX_VARIANT='5', RX_ONEZONE='1'), 'Ln_oz.txt'), 'ok3_1zm': (dict(OK, RX_VARIANT='5', RX_ONEZONE='1', RX_NOMODEL='7'), 'Ln_oz.txt'), 'large_1z': (dict(RX_PRESET='size_6h_3z', RX_MAX_H='60', RX_ONEZONE='1'), 'preset_large.txt'),
      'large': (dict(RX_PRESET='size_6h_3z', RX_MAX_H='40'), 'preset_large.txt'), 'large_1zk': (dict(RX_PRESET='size_6h_3z', RX_MAX_H='60', RX_ONEZONE='1'), 'preset_large_k.txt'), 'small': (dict(RX_PRESET='size_90min_3z', RX_MAX_H='24'), 'preset_small.txt')}
rows = []
def row(grp, plant, pwr, **env): rows.append(dict(grp=grp, plant=plant, pwr=pwr, env={k: str(v) for k, v in env.items()}))
def pz(grp, plant, pwr, lvl, d, **x):
    if d: row(grp, plant, pwr, RX_PAUSE_AT_C=lvl, RX_PAUSE_S=d, **x)
    else: row(grp, plant, pwr, **x)
which = sys.argv[1]
if which == 'h1':
    for lv, d in ((800, 30), (400, 30), (800, 600)): pz('h1', 'large_1zk', '1.0', lv, d)
    PN = os.environ.get('H1PLANT', 'ok3_1zn')
    for pw, lv, d in (('1.05', 800, 60), ('1.05', 800, 300), ('1.05', 950, 60), ('1.02', 800, 60), ('1.02', 600, 60), ('1.02', 800, 300)): pz('h1', PN, pw, lv, d)
    pz('h1c', 'large_1zk', '1.0', 0, 0); pz('h1c', PN, '1.05', 0, 0); pz('h1c', PN, '1.02', 0, 0)
elif which == 'fine90':
    pz('fine90', 'ok3', '0.9', 0, 0)
    for l in range(1030, 1141, 10):
        for d in (20, 60, 300, 1800): pz('fine90', 'ok3', '0.9', l, d)
elif which == 'ten':
    for l in (600, 1000, 1100): pz('ten', 'ok3', '0.9', l, 20, RX_PAUSE_N=10, RX_PAUSE_GAP_S=300)
elif which == 'r6':
    row('r6', 'ok3', '0.93')
    for l in range(1108, 1136, 3): pz('r6', 'ok3', '0.93', l, 60)
    for pw in ('1.0', '0.9'): row('r6', 'ok3_1z', pw)
    pk = {'1.0': 1187, '0.9': 1130}
    for pw in ('1.0', '0.9'):
        for d in (100, 60, 40, 20): pz('r6', 'ok3_1z', pw, pk[pw] - d, 60)
elif which == 'nopause':
    for pl, pw in (('ok2', '1.0'), ('ok3', '0.9'), ('ok3_1z', '0.9'), ('large', '1.0'), ('small', '1.0')): row('nopause', pl, pw)
def key(r): return r['grp'] + '|' + r['plant'] + '|' + r['pwr'] + '|c6|' + ','.join('%s=%s' % kv for kv in sorted(r['env'].items()))
def run(a):
    name, r = a
    env0, gf = PL[r['plant']]
    e = dict(os.environ, RX_QUIET='1', RX_PROF='15')
    for k in list(e):
        if k.startswith('RX_FAULT') or k.startswith('RX_PAUSE'): e.pop(k)
    e.update(env0); e['RX_FILE'] = os.path.join(G, gf)
    if r['pwr'] != '1.0': e['RX_PWR_X'] = r['pwr']
    e.update(r['env'])
    cwd = tempfile.mkdtemp(prefix='g7_')
    try: t = subprocess.run([EXES[name]], env=e, cwd=cwd, capture_output=True, text=True, errors='replace', timeout=3000).stdout
    except Exception as ex: t = 'ERR %s' % ex
    finally: shutil.rmtree(cwd, ignore_errors=True)
    m = re.search(r"^ROW .*? end of run (\d+) s = ([\d.]+) h .*finished (\d) faulted (\d)", t, re.M)
    fin, flt = (int(m.group(3)), int(m.group(4))) if m else (-1, -1)
    fs = re.search(r"FINSHORT ([^\n]*?) zone (\d) at (\d+) s|FINSHORT guard 1 safety thermocouple end[^\n]* at (\d+) s", t)
    tr = re.search(r"^TRIP (?:(?!abort copy).)*? t=(\d+) s \(([\d.]+) h\) zone (\d+) (guard \d+ \([^)]*\)|Pico S\d+)(?:(?!abort copy).)*$", t, re.M)
    st = 'REFUSED' if 'START REFUSED' in t else 'FINSHORT' if fs else 'FAULT' if flt == 1 else 'FINISHED' if fin == 1 else 'UNFINISHED' if m else 'NORESULT'
    d = (tr.group(4) + ' ' + tr.group(2)) if tr and st == 'FAULT' else ''
    rr = re.search(r"^RESULT .*? cone_bot_mid_top (\S+) (\S+) (\S+)", t, re.M)
    return dict(exe=name, key=key(r), state=st, detail=d, end_h=m.group(2) if m else '', cones='/'.join(rr.groups()) if rr else '')
jobs = [(n, r) for r in rows for n in EXES]
out = S + '/res_%s%s.csv' % (which, os.environ.get('G7TAG', ''))
with ThreadPoolExecutor(int(sys.argv[2]) if len(sys.argv) > 2 else 4) as ex, open(out, 'w', newline='') as fh:
    w = csv.DictWriter(fh, ['exe', 'key', 'state', 'detail', 'end_h', 'cones']); w.writeheader()
    for r in ex.map(run, jobs): w.writerow(r); fh.flush()
print('done', len(jobs))
