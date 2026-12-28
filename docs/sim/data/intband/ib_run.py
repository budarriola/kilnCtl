#!/usr/bin/env python3
"""INTBAND matrix runner. usage: ib_run.py <exe> <out.csv> [--workers 5] [--set full|screen|faults] [--plants a,b] [--env K=V ...]"""
import sys, os, re, csv, subprocess, tempfile, shutil
from concurrent.futures import ThreadPoolExecutor
exe, out = sys.argv[1], sys.argv[2]
def opt(k, d): return sys.argv[sys.argv.index(k) + 1] if k in sys.argv else d
W = int(opt('--workers', 5)); SET = opt('--set', 'full'); ONLY = opt('--plants', '')
EXTRA = dict(a.split('=', 1) for a in sys.argv if '=' in a and a.split('=', 1)[0].isupper() and not a.startswith('--'))
G = os.path.join(os.path.dirname(os.path.abspath(__file__)), 'g')  # gains and model files used for the matrix, saved next to this script
OWN = dict(RX_VARIANT=4, KILN_OWNERKILN_BRACKET='nom', RX_KILN_MAX=1355, RX_MAX_H=40)
# plant: (env, nomodel base file, model file)
PL = {
 'nom_3z': (dict(RX_MAX_H=40), 'nom_Ln.txt', 'nom_L.txt', 3), 'nom_1z': (dict(RX_MAX_H=40, RX_ONEZONE=1), 'nom_Ln_oz.txt', 'nom_L_oz.txt', 1),
 'large_3z': (dict(RX_PRESET='size_6h_3z', RX_MAX_H=40), 'preset_large.txt', 'preset_large_m.txt', 3),
 'large_1z': (dict(RX_PRESET='size_6h_3z', RX_ONEZONE=1, RX_MAX_H=40), 'preset_large.txt', 'preset_large_m.txt', 1),
 'small_3z': (dict(RX_PRESET='size_90min_3z', RX_MAX_H=24), 'preset_small.txt', 'preset_small_m.txt', 3),
 'own2_3z': (dict(OWN), 'Ln.txt', 'L.txt', 3), 'own2_1z': (dict(OWN, RX_ONEZONE=1), 'Ln_oz.txt', 'L_oz.txt', 1),
 'ok3_3z': (dict(OWN, RX_VARIANT=5), 'Ln.txt', 'L.txt', 3), 'ok3_1z': (dict(OWN, RX_VARIANT=5, RX_ONEZONE=1), 'Ln_oz.txt', 'L_oz.txt', 1)}
GAINS = {'kiln': (0.037, 370), 'k01t900': (0.01, 900), 'k02t300': (0.02, 300), 'k02t900': (0.02, 900), 'k02t3000': (0.02, 3000), 'k04t900': (0.04, 900), 'def': None, 'model': 'm'}
CONES = {14: ('c04', [400, 800, 1000], 700), 15: ('c6', [400, 800, 1100], 900), 16: ('c10', [400, 800, 1100], 900)}
def gfile(plant, gid):
    base, mod = PL[plant][1], PL[plant][2]
    if gid == 'model': return os.path.join(G, mod)
    if gid == 'def': return os.path.join(G, base)
    kp, ti = GAINS[gid]; fn = os.path.join(G, 'g_%s_%s.txt' % (base[:-4], gid))
    if not os.path.exists(fn):
        t = open(os.path.join(G, base), errors='replace').read()
        t = re.sub(r'(RXZ \d+ kp )\S+( ki )\S+', lambda m: '%s%.8g%s%.8g' % (m.group(1), kp, m.group(2), kp / ti), t)
        open(fn, 'w').write(t)
    return fn
def events(prof, has_model):
    nm, lv, gl = CONES[prof]
    ev = ['none']
    for l in lv:
        for d in ((30, 600, 3600) if SET != 'screen' else (30, 600)): ev.append('pause%d@%d' % (d, l))
    ev += ['glitch10@%d' % gl, 'open60@%d' % gl, 'start600', 'start1000']
    if opt('--events',''): ev=[x for x in ev if x in opt('--events','').split(',')]
    return ev
def jobs_mid():
    cones_by_plant = {'nom_3z': (14, 15, 16), 'own2_3z': (14, 15, 16), 'large_3z': (14, 15, 16)}
    ev = ['none', 'pause30@400', 'pause30@800', 'pause30@1100', 'pause600@800', 'pause3600@800', 'glitch10@%d', 'open60@%d', 'start600', 'start1000']
    for pl in PL:
        if ONLY and pl not in ONLY.split(','): continue
        for prof in cones_by_plant.get(pl, (15,)):
            if pl == 'small_3z': prof = 14
            nm, lv, gl = CONES[prof]
            for gid in ('k01t900', 'k02t900', 'k04t900', 'k02t300', 'k02t3000', 'def', 'model'):
                for e in ev:
                    e = e % gl if '%d' in e else e
                    if e.startswith('pause') and prof == 14 and e.endswith('@1100'): e = e.replace('@1100', '@1000')
                    yield (pl, prof, gid, e)
def jobs():
    if SET == 'faults':
        for pl in ('ok3_3z','ok3_1z','nom_3z','nom_1z'):
            for gid in ('k02t900','def'):
                for f in ('dead','weld','detached','frozen'):
                    for at in (600,900): yield (pl,15,gid,'fault-%s@%d'%(f,at))
        return
    if SET == 'mid':
        yield from jobs_mid(); return
    for pl in PL:
        if ONLY and pl not in ONLY.split(','): continue
        for prof in ([int(x) for x in opt('--profs','').split(',')] if opt('--profs','') else (15,) if SET == 'screen' else (14, 15, 16)):
            if pl == 'small_3z' and prof != 14: continue
            for gid in (opt('--gains','').split(',') if opt('--gains','') else ('k02t900', 'k04t900', 'def', 'model') if SET == 'screen' else GAINS):
                for ev in events(prof, gid == 'model'): yield (pl, prof, gid, ev)
def run(j):
    pl, prof, gid, ev = j
    env = PL[pl][0]; nz = PL[pl][3]; fz = 0 if nz == 1 else 1
    e = dict(os.environ, RX_QUIET='1', RX_PROF=str(prof), RX_FILE=gfile(pl, gid))
    for k in list(e):
        if k.startswith('RX_') and k not in ('RX_QUIET', 'RX_PROF', 'RX_FILE'): e.pop(k)
    e.update({k: str(v) for k, v in env.items()}); e.update(EXTRA)
    m = re.match(r'pause(\d+)@(\d+)', ev)
    if m: e['RX_PAUSE_S'] = m.group(1); e['RX_PAUSE_AT_C'] = m.group(2)
    m = re.match(r'glitch(\d+)@(\d+)', ev)
    if m: e.update(RX_FAULT='tcstep', RX_STEP_C='-30', RX_STEP_DUR=m.group(1), RX_FAULT_AT=m.group(2), RX_FAULT_ZONE=str(fz))
    m = re.match(r'open(\d+)@(\d+)', ev)
    if m: e.update(RX_FAULT='open', RX_FAULT_DUR=m.group(1), RX_FAULT_AT=m.group(2), RX_FAULT_ZONE=str(fz))
    m = re.match(r'start(\d+)', ev)
    if m: e['RX_START_C'] = m.group(1)
    m = re.match(r'fault-(\w+)@(\d+)', ev)
    if m: e.update(RX_FAULT=m.group(1), RX_FAULT_AT=m.group(2), RX_FAULT_ZONE=str(fz))
    cwd = tempfile.mkdtemp(prefix='ib_')
    try: p = subprocess.run([exe], env=e, cwd=cwd, capture_output=True, text=True, errors='replace', timeout=3000); t = p.stdout
    except Exception as ex: t = 'ERR %s' % ex
    finally: shutil.rmtree(cwd, ignore_errors=True)
    r = dict(plant=pl, prof=prof, gains=gid, event=ev)
    m = re.search(r"^ROW .*? end of run (\d+) s = ([\d.]+) h .*finished (\d) faulted (\d)", t, re.M)
    r['end_h'], r['fin'], r['flt'] = (m.group(2), m.group(3), m.group(4)) if m else ('', -1, -1)
    m = re.search(r"START REFUSED: (.*)", t); r['refused'] = m.group(1)[:60] if m else ''
    tr = re.search(r"^TRIP .*? t=(\d+) s \(([\d.]+) h\) zone (\d+) (guard \d+|Pico S\d+)", t, re.M); r['trip'] = '%s@%s' % (tr.group(4), tr.group(1)) if tr else ''
    m = re.search(r"^RESULT .*? hours ([\d.]+) cone_bot_mid_top (\S+) (\S+) (\S+)", t, re.M); r['hours'], r['cone'] = (m.group(1), '/'.join(m.group(2, 3, 4))) if m else ('', '')
    return r
def have(j):
    if j[2] != 'model': return True
    return os.path.exists(gfile(j[0], 'model'))
js = [j for j in jobs() if have(j)]
SKIP = opt('--skip', '')
if SKIP:
    done = {(r['plant'], r['prof'], r['gains'], r['event']) for r in csv.DictReader(open(SKIP))}
    js = [j for j in js if (j[0], str(j[1]), j[2], j[3]) not in done]
print('rows', len(js), flush=True)
COLS = ['plant', 'prof', 'gains', 'event', 'end_h', 'fin', 'flt', 'refused', 'trip', 'hours', 'cone']
with ThreadPoolExecutor(W) as ex, open(out, 'w', newline='') as f:
    w = csv.DictWriter(f, COLS, extrasaction='ignore'); w.writeheader()
    from concurrent.futures import as_completed
    futs = [ex.submit(run, j) for j in js]
    for fu in as_completed(futs): w.writerow(fu.result()); f.flush()
print('done')
