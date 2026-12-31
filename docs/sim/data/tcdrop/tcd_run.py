#!/usr/bin/env python3
"""TCDROP copy of tg_run.py (docs/sim/TCDROP_STUDY.md): custom jobs 'plant,cone,phase,dur,rep,zone[,mask[,K=V;K=V]]'; phases also 'at<C>' (true C) and 'pkm<C>' (plan peak minus C); plants two_2z, nom/large/own plants of intband.
TCGAP matrix runner (docs/sim/TCGAP_STUDY.md): one sim_realexec firing per row (real executor and guards, host simulation, no kiln).
usage: tg_run.py <exe> <gains dir> <out.csv> [--set grid|faults|pause|healthy|long] [--workers 8] [--env K=V ...] [--plants a,b] [--cones 04,6,10] [--tag X]
Rows: a thermocouple open-circuit (RX_FAULT=open) of RX_FAULT_DUR seconds on one zone, once or repeated every 600 s (RX_OPEN_PERIOD_S), injected at 700 C (ramp), at plan peak - 100 C (last100) or 600 s into the peak hold.
Gains dir: G3_ROOT=<dir> python docs/sim/data/g3nomodel/scripts/g3nm_gen.py, then append `grep "^RXPROF 1[456] " <dir>/g/L.txt` to every <dir>/g/preset_*.txt.
TG_MODE (prototype bits, scratch patch only): 1 A hold own duty, 2 B keep PID state, 4 D freeze lead back-off, 8 E keep guard windows, 16 F one-zone hold (see tcgap_proto.patch.txt)."""
import sys, os, re, csv, subprocess, tempfile, shutil
from concurrent.futures import ThreadPoolExecutor
exe, G, out = os.path.abspath(sys.argv[1]), os.path.abspath(sys.argv[2]), sys.argv[3]
def opt(k, d): return sys.argv[sys.argv.index(k) + 1] if k in sys.argv else d
W = int(opt('--workers', 8)); SET = opt('--set', 'grid'); TAG = opt('--tag', '')
CONES = opt('--cones', '04,6,10').split(','); PLS = opt('--plants', '').split(',') if opt('--plants', '') else None
REPONLY = '--reponly' in sys.argv   # grid set: only the repeated (every 600 s) rows and the baselines
EXTRA = {}
for i, a in enumerate(sys.argv):
    if a == '--env': k, v = sys.argv[i + 1].split('=', 1); EXTRA[k] = v
CONE = {'04': 14, '6': 15, '10': 16}; PEAK = {'04': 1056.8, '6': 1212.8, '10': 1276.2}
OK = dict(KILN_OWNERKILN_BRACKET='nom', RX_KILN_MAX='1355', RX_MAX_H='60')
PL = {
 'ok2': (dict(OK, RX_VARIANT='4'), 'L.txt'), 'ok3': (dict(OK, RX_VARIANT='5'), 'L.txt'),
 'large': (dict(RX_PRESET='size_6h_3z', RX_MAX_H='40'), 'preset_large.txt'), 'small': (dict(RX_PRESET='size_90min_3z', RX_MAX_H='24'), 'preset_small.txt'),
 'large_1z_sep': (dict(RX_PRESET='size_6h_3z', RX_MAX_H='40', RX_ONEZONE='1', RX_PWR_X='2'), 'preset_large.txt'),
 'large_1z_same': (dict(RX_PRESET='size_6h_3z', RX_MAX_H='40', RX_ONEZONE='1', RX_J7_SAME='1', RX_PWR_X='2'), 'preset_large.txt'),
 'ok3_1z_sep': (dict(OK, RX_VARIANT='5', RX_ONEZONE='1', RX_PWR_X='2'), 'L.txt'), 'ok3_1z_same': (dict(OK, RX_VARIANT='5', RX_ONEZONE='1', RX_J7_SAME='1', RX_PWR_X='2'), 'L.txt'),}   # TCGAP built: ownerkiln3 as a one-zone kiln (custom set only)
PL['two_2z'] = (dict(RX_PRESET='size_6h_2z', RX_NZ='2', RX_MAX_H='40'), 'preset_two.txt')
PL['nom3'] = (dict(RX_MAX_H='40'), 'nom_Ln.txt'); PL['nom1'] = (dict(RX_MAX_H='40', RX_ONEZONE='1'), 'nom_Ln_oz.txt'); PL['nom3k'] = (dict(RX_MAX_H='40'), 'g_nom_Ln_k02t900.txt'); PL['nom1k'] = (dict(RX_MAX_H='40', RX_ONEZONE='1'), 'g_nom_Ln_oz_k02t900.txt')
PL['large_nm'] = (dict(RX_PRESET='size_6h_3z', RX_MAX_H='40'), 'preset_large.txt'); PL['ok3nm'] = (dict(OK, RX_VARIANT='5'), 'Ln.txt'); PL['ok3nm1'] = (dict(OK, RX_VARIANT='5', RX_ONEZONE='1', RX_PWR_X='2'), 'Ln_oz.txt')
BASE = {}; DEFER = {}
bf = opt('--base', os.path.join(os.path.dirname(os.path.abspath(__file__)), 'rows', 'grid_today.csv'))
if os.path.exists(bf):
    for r in csv.DictReader(open(bf)):
        if r['phase'] == 'none': BASE[(r['plant'], r['cone'], r.get('xenv', ''))] = float(r['end_h']) * 3600.0; DEFER[(r['plant'], r['cone'], r.get('xenv', ''))] = float(r['defer_t']) if r.get('defer_t') else None
SUBSET = {('ok2', '6'), ('ok3', '6'), ('large', '6'), ('large', '04'), ('small', '04'), ('large_1z_sep', '04'), ('large_1z_sep', '6')}   # faults / long / pause sets: a representative subset
def plant_cones(pl):
    if SET == 'custom': return CONES
    if SET in ('faults', 'long', 'pause', 'pauseonly'): return [c for c in CONES if (pl, c) in SUBSET and (not PLS or pl in PLS)]
    if PLS and pl not in PLS: return []
    if pl == 'small': return [c for c in CONES if c == '04']
    if pl.startswith('large_1z'): return [c for c in CONES if c in ('04', '6')]
    if pl == 'ok3': return [c for c in CONES if c != '10']   # ok3 cone 10 finishes 8 cones short without any dropout
    return CONES
def jobs():
    if SET == 'custom':   # --jobfile: one job per line 'plant,cone,phase,dur,rep,zone[,open_zones_mask]' (phase none = the no-dropout baseline); TCGAP built: gaps 300-900 s, several zones at once, large one-zone cone 10
        for ln in open(opt('--jobfile', 'jobs.txt')):
            f = ln.strip().split(',')
            if len(f) >= 6 and not ln.startswith('#'): yield dict(plant=f[0], cone=f[1], phase=f[2], dur=int(f[3]) if f[3].isdigit() else f[3], rep=int(f[4]), zone=int(f[5]), oz=int(f[6]) if len(f) > 6 else 0, xenv=f[7] if len(f) > 7 else '')
        return
    for pl in PL:
        if pl.startswith('ok3_1z'): continue   # custom set only
        nz = 1 if pl.endswith('1z') or '_1z' in pl else 3
        for cone in plant_cones(pl):
            yield dict(plant=pl, cone=cone, phase='none', dur=0, rep=0, zone=0)
            zs = [0] if nz == 1 else [0, 1, 2]
            if SET == 'grid':
                for z in zs:
                    for ph, ds in (() if REPONLY else (('ramp', (30, 120)), ('last100', (5, 30, 60, 120)), ('hold', (30, 120)))):
                        for d in ds: yield dict(plant=pl, cone=cone, phase=ph, dur=d, rep=0, zone=z)
                    for ph in ('last100', 'hold'):
                        for d in (30, 60): yield dict(plant=pl, cone=cone, phase=ph, dur=d, rep=600, zone=z)
            elif SET == 'faults':   # real faults that begin as a gap (zones 0 and 1; last100 and hold)
                for z in zs[:2]:
                    for ph in ('last100', 'hold'):
                        for kind in ('pulled', 'detached', 'open_perm', 'open60_dead', 'open60_weld', 'open20_dead'): yield dict(plant=pl, cone=cone, phase=ph, dur=kind, rep=0, zone=z)
            elif SET == 'pause':   # a gap together with a pause: gap 60 s starting 30 s before the pause / 20 s into it, pause 120 s at 900 C-equivalent (RX_PAUSE_AT_C = peak - 100)
                for z in zs[:2]:
                    for d in (30, 60):
                        for pm in ('before', 'inside'): yield dict(plant=pl, cone=cone, phase='pause_' + pm, dur=d, rep=0, zone=z)
            elif SET == 'pauseonly':   # no dropout: a pause of D s at plan peak - 100 C (INTEGRAL: does the resume sag come from the same reseed?)
                for d in (60, 120, 300): yield dict(plant=pl, cone=cone, phase='pauseonly', dur=d, rep=0, zone=0)
            elif SET == 'long':   # long gaps: ride-through must still work as today
                for z in zs:
                    for d in (300, 900, 3600, 100000): yield dict(plant=pl, cone=cone, phase='last100', dur=d, rep=0, zone=z)
def keyof(j): return '_'.join(str(j[k]) for k in ('plant', 'cone', 'phase', 'dur', 'rep', 'zone')) + ('_oz%d' % j['oz'] if j.get('oz') else '') + ('_' + j['xenv'].replace(';', '_').replace('=', '') if j.get('xenv') else '')
def plant_of(n):
    if '|' in n: f = n.split('|'); return dict(kv.split(':', 1) for kv in f[1].split('+') if ':' in kv), f[2]   # 'tag|K:V+K:V|gainsfile' (any plant, any gains file)
    return PL[n]
def run(j):
    env, fm = plant_of(j['plant'])
    e = dict(os.environ, RX_QUIET='1', RX_PROF=str(CONE[j['cone']]))
    for k in list(e):
        if k.startswith('RX_FAULT') or k.startswith('RX_OPEN') or k.startswith('RX_PAUSE') or k == 'RX_ALSO' or k in ('RX_NOCT', 'RX_SEED', 'RX_PWR_X', 'RX_TRACE', 'RX_ONEZONE', 'RX_VARIANT', 'RX_PRESET', 'RX_J7_SAME'): e.pop(k)
    e.update(env); e['RX_FILE'] = os.path.join(G, fm)
    if j['phase'] == 'pauseonly':
        e.update(RX_PAUSE_AT_C=str(PEAK[j['cone']] - 100), RX_PAUSE_S=str(j['dur']))
    elif j['phase'].startswith('pause_'):
        e.update(RX_PAUSE_AT_C=str(PEAK[j['cone']] - 100), RX_PAUSE_S='120', RX_FAULT='open', RX_FAULT_DUR=str(j['dur']), RX_FAULT_ZONE=str(j['zone']))
        if j['phase'] == 'pause_inside': e['RX_FAULT_PAUSE'] = '20'
        else: e['RX_FAULT_AT'] = str(PEAK[j['cone']] - 100 - 3)   # about 30 s before the pause at the plan's last 100 C
    elif isinstance(j['dur'], str) and j['phase'] != 'none':
        k = j['dur']; e['RX_FAULT_ZONE'] = str(j['zone'])
        if k in ('pulled', 'detached', 'frozen', 'dead', 'weld'): e['RX_FAULT'] = k
        else:
            e.update(RX_FAULT='open'); e['RX_ALSO'] = 'dead' if k.endswith('dead') else 'weld'
            mo = re.match(r'open(\d+)_', k)
            if mo: e['RX_FAULT_DUR'] = mo.group(1)
        if k == 'open_perm': e['RX_FAULT'] = 'open'
        if j['phase'] == 'last100': e['RX_FAULT_AT'] = str(PEAK[j['cone']] - 100)
        else: e.update(RX_FAULT_HOLD='1', RX_FAULT_DELAY_S='600')
    elif j['phase'] != 'none':
        e.update(RX_FAULT='open', RX_FAULT_DUR=str(j['dur']), RX_FAULT_ZONE=str(j['zone']))
        if j['rep']: e['RX_OPEN_PERIOD_S'] = str(j['rep'])
        if j['phase'] == 'ramp': e['RX_FAULT_AT'] = '700'
        elif j['phase'].startswith('def'): e['RX_FAULT_T'] = str(int(DEFER[(j['plant'], j['cone'], j.get('xenv', ''))] + 3600.0 * float(j['phase'][3:])))
        elif j['phase'].startswith('at'): e['RX_FAULT_AT'] = j['phase'][2:]
        elif j['phase'].startswith('pkm'): e['RX_FAULT_AT'] = str(PEAK[j['cone']] - float(j['phase'][3:]))
        elif j['phase'] == 'last100': e['RX_FAULT_AT'] = str(PEAK[j['cone']] - 100)
        else: e.update(RX_FAULT_HOLD='1', RX_FAULT_DELAY_S='600')
    if e.get('RX_FAULT_HOLD') and j['plant'] in ('ok2', 'ok3') and (j['plant'], j['cone'], j.get('xenv', '')) in BASE:   # these plants never start a dwell (they end at the plateau): the 'hold' rows inject 30 minutes before the no-dropout run's end
        e.pop('RX_FAULT_HOLD'); e.pop('RX_FAULT_DELAY_S', None); e['RX_FAULT_T'] = str(int(BASE[(j['plant'], j['cone'], j.get('xenv', ''))] - 1800))
    if j.get('oz'): e['RX_OPEN_ZONES'] = str(j['oz'])
    for kv in j.get('xenv', '').split(';'):
        if '=' in kv: k, v = kv.split('=', 1); e[k] = v
    e.update(EXTRA)
    cwd = tempfile.mkdtemp(prefix='tg_')
    try: p = subprocess.run([exe], env=e, cwd=cwd, capture_output=True, text=True, errors='replace', timeout=3000); t = p.stdout
    except Exception as ex: t = 'ERR %s' % ex
    finally: shutil.rmtree(cwd, ignore_errors=True)
    r = dict(j); r['key'] = keyof(j)
    m = re.search(r"^ROW .*? end of run (\d+) s = ([\d.]+) h .*finished (\d) faulted (\d)", t, re.M)
    fin, flt = (int(m.group(3)), int(m.group(4))) if m else (-1, -1); r['end_h'] = m.group(2) if m else ''
    ref = re.search(r"START REFUSED: (.*)", t)
    fs = re.search(r"FINSHORT ([^\n]*?) zone (\d) at (\d+) s|FINSHORT guard 1 safety thermocouple end[^\n]* at (\d+) s", t)
    tr = re.search(r"^TRIP (?:(?!abort copy).)*? t=(\d+) s \(([\d.]+) h\) zone (\d+) (guard \d+ \([^)]*\)|Pico S\d+)(?:(?!abort copy).)*$", t, re.M)
    if ref: r['state'] = 'REFUSED'
    elif fs: r['state'] = 'FINSHORT'; r['detail'] = fs.group(1) or 'guard 1 safety thermocouple end'
    elif flt == 1: r['state'] = 'FAULT'
    elif fin == 1: r['state'] = 'FINISHED'
    elif m: r['state'] = 'UNFINISHED'
    else: r['state'] = 'NORESULT'
    if tr and flt == 1: r['detail'] = tr.group(4); r['trip_h'] = tr.group(2); r['trip_zone'] = tr.group(3)
    rr = re.search(r"^RESULT .*? cone_bot_mid_top (\S+) (\S+) (\S+) peakS (\S+) (\S+) (\S+)", t, re.M)
    if rr: r['cones'] = '/'.join(rr.group(i) for i in (1, 2, 3)); r['peak'] = '/'.join(rr.group(i) for i in (4, 5, 6))
    mi = re.search(r'^FAULT injected at (\d+) s', t, re.M); r['inj'] = 1 if mi else 0; r['inj_t'] = mi.group(1) if mi else ''
    me = re.search(r'^ROW .*? end of run (\d+) s', t, re.M); r['end_s'] = me.group(1) if me else ''
    mp = re.search(r'^TRIP .*? t=(\d+) s .*? zone (-?\d+) (guard \d+ \([^)]*\)|Pico S\d+)', t, re.M); r['first_trip'] = ('%s s %s zone %s' % (mp.group(1), mp.group(3), mp.group(2))) if mp else ''
    md = re.search(r'^(?:LBDEFER|PKDEFER) t (\d+) s', t, re.M); r['defer_t'] = md.group(1) if md else ''; r['xenv'] = j.get('xenv', '')
    rs = re.search(r"ride-through seen (\d+)", t); r['rt'] = rs.group(1) if rs else ''
    fe = re.search(r"^FAULTEND t=(\d+) s guard (\d+)", t, re.M)
    if fe: r['fend_t'] = fe.group(1); r['fend_guard'] = fe.group(2)
    if os.environ.get('TG_SAVE_OUT'): open(os.path.join(os.environ['TG_SAVE_OUT'], TAG + keyof(j) + '.out'), 'w').write(t)
    return r
js = list(jobs())
COLS = ['key', 'plant', 'cone', 'phase', 'dur', 'rep', 'zone', 'state', 'detail', 'trip_h', 'trip_zone', 'fend_t', 'fend_guard', 'end_h', 'cones', 'peak', 'rt', 'inj', 'inj_t', 'end_s', 'first_trip', 'defer_t', 'xenv']
done = set(r['key'] for r in csv.DictReader(open(out))) if os.path.exists(out) else set()
js = [j for j in js if keyof(j) not in done]; print('rows', len(js), 'to run,', len(done), 'already done', flush=True)
with ThreadPoolExecutor(W) as ex, open(out, 'a' if done else 'w', newline='') as f:
    w = csv.DictWriter(f, COLS, extrasaction='ignore')
    if not done: w.writeheader()
    for r in ex.map(run, js): w.writerow(r); f.flush()
print('done')
