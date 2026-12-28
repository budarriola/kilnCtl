import sys, os, re, csv, subprocess, tempfile, shutil
from concurrent.futures import ThreadPoolExecutor
G = 'C:/wt/pause4_s/g'
EXES = {'base': 'C:/wt/pause4_s/obase/kilnctl_host_tests_sim_realexec.exe', 'fin': 'C:/wt/pause4_s/ofin/kilnctl_host_tests_sim_realexec.exe'}
OK = dict(KILN_OWNERKILN_BRACKET='nom', RX_KILN_MAX='1355', RX_MAX_H='60')
PL = {'ok2': (dict(OK, RX_VARIANT='4'), 'L.txt'), 'ok3': (dict(OK, RX_VARIANT='5'), 'L.txt'), 'ok3_1z': (dict(OK, RX_VARIANT='5', RX_ONEZONE='1'), 'L_oz.txt'),
      'large': (dict(RX_PRESET='size_6h_3z', RX_MAX_H='40'), 'preset_large.txt'), 'small': (dict(RX_PRESET='size_90min_3z', RX_MAX_H='24'), 'preset_small.txt')}
CONE = {'04': 14, '6': 15, '10': 16}
rows = []
def row(grp, plant, pwr, cone='6', **env): rows.append(dict(grp=grp, plant=plant, pwr=pwr, cone=cone, env={k: str(v) for k, v in env.items()}))
def pz(plant, pwr, lvl, d, grp, cone='6', **x):
    if d: row(grp, plant, pwr, cone, RX_PAUSE_AT_C=lvl, RX_PAUSE_S=d, **x)
    else: row(grp, plant, pwr, cone, **x)
which = sys.argv[1]
if which == 'healthy':
    pz('ok3', '0.9', 0, 0, 'healthy')
    for l in (1100, 1115, 1135):
        for d in (60, 120, 300, 600, 1800, 7200): pz('ok3', '0.9', l, d, 'healthy')
elif which == 'two':
    for l in (1100, 1115, 1135):
        for d in (60, 300): pz('ok3', '0.9', l, d, 'two', RX_PAUSE2_S=d, RX_PAUSE2_AFTER_S=600)
elif which == 'short':
    for pl, pw in (('ok2', '1.0'), ('ok3', '0.9'), ('ok3_1z', '0.9')):
        pz(pl, pw, 0, 0, 'short')
        for l in (600, 1000, 1100):
            for d in (10, 20, 30, 45): pz(pl, pw, l, d, 'short')
elif which == 'offset':
    for off in (-5, 5):
        pz('ok3', '0.9', 1100, 60, 'offset', RX_CAL_OFFSET_C=off); pz('ok3', '0.9', 1100, 300, 'offset', RX_CAL_OFFSET_C=off); pz('ok3_1z', '0.9', 1100, 60, 'offset', RX_CAL_OFFSET_C=off)
elif which == 'fault':
    def f(plant, pw, fl, d):
        env = dict(RX_FAULT_AT=1090, RX_PAUSE_AFTER_FAULT_S=30, RX_PAUSE_S=d, RX_FAULT_ZONE=0 if plant.endswith('_1z') else 2)
        if fl.startswith('slide'): env['RX_SLIDE_CPM'] = {'slide03': '0.3'}[fl]; env['RX_FAULT'] = 'slide'
        else: env['RX_FAULT'] = fl
        row('fault:' + fl + ':%d' % d, plant, pw, '6', **env)
    for fl in ('dead', 'weld', 'pulled', 'detached', 'slide03', 'frozen'):
        for d in (60, 300): f('ok3', '1.0', fl, d)
    for fl in ('dead', 'slide03'):
        for d in (60, 300): f('ok2', '1.0', fl, d)
    for fl in ('dead', 'slide03'): f('ok3_1z', '1.0', fl, 300)
    for fl in ('slide03', 'dead'): f('ok3', '1.0', fl, 20)
elif which == 'nopause':
    for pl, pw in (('ok2', '1.0'), ('ok3', '0.9'), ('ok3_1z', '0.9'), ('large', '1.0'), ('small', '1.0')):
        for c in ('6', '04'): row('nopause', pl, pw, c)
def key(r): return r['grp'] + '|' + r['plant'] + '|' + r['pwr'] + '|c' + r['cone'] + '|' + ','.join('%s=%s' % kv for kv in sorted(r['env'].items()))
def run(a):
    name, r = a
    env0, gf = PL[r['plant']]
    e = dict(os.environ, RX_QUIET='1', RX_PROF=str(CONE[r['cone']]))
    for k in list(e):
        if k.startswith('RX_FAULT') or k.startswith('RX_PAUSE'): e.pop(k)
    e.update(env0); e['RX_FILE'] = os.path.join(G, gf)
    if r['pwr'] != '1.0': e['RX_PWR_X'] = r['pwr']
    e.update(r['env'])
    cwd = tempfile.mkdtemp(prefix='gt_')
    try: t = subprocess.run([EXES[name]], env=e, cwd=cwd, capture_output=True, text=True, errors='replace', timeout=3000).stdout
    except Exception as ex: t = 'ERR %s' % ex
    finally: shutil.rmtree(cwd, ignore_errors=True)
    m = re.search(r"^ROW .*? end of run (\d+) s = ([\d.]+) h .*finished (\d) faulted (\d)", t, re.M)
    fin, flt = (int(m.group(3)), int(m.group(4))) if m else (-1, -1)
    fs = re.search(r"FINSHORT ([^\n]*?) zone (\d) at (\d+) s|FINSHORT guard 1 safety thermocouple end[^\n]* at (\d+) s", t)
    tr = re.search(r"^TRIP (?:(?!abort copy).)*? t=(\d+) s \(([\d.]+) h\) zone (\d+) (guard \d+ \([^)]*\)|Pico S\d+)(?:(?!abort copy).)*$", t, re.M)
    if re.search(r"START REFUSED", t): st = 'REFUSED'
    elif fs: st = 'FINSHORT'
    elif flt == 1: st = 'FAULT'
    elif fin == 1: st = 'FINISHED'
    elif m: st = 'UNFINISHED'
    else: st = 'NORESULT'
    d = (tr.group(4) + ' ' + tr.group(2)) if tr and st == 'FAULT' else ''
    rr = re.search(r"^RESULT .*? cone_bot_mid_top (\S+) (\S+) (\S+)", t, re.M)
    return dict(exe=name, key=key(r), state=st, detail=d, end_h=m.group(2) if m else '', cones='/'.join(rr.groups()) if rr else '')
jobs = [(n, r) for r in rows for n in EXES]
out = 'C:/wt/pause4_s/res_%s.csv' % which
with ThreadPoolExecutor(int(sys.argv[2]) if len(sys.argv) > 2 else 5) as ex, open(out, 'w', newline='') as fh:
    w = csv.DictWriter(fh, ['exe', 'key', 'state', 'detail', 'end_h', 'cones']); w.writeheader()
    for r in ex.map(run, jobs): w.writerow(r); fh.flush()
print('done', len(jobs))
