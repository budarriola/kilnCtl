#!/usr/bin/env python3
"""TCGAP-TWO matrix runner (docs/sim/TCGAP_STUDY.md section 8): several thermocouples open together on the real executor and guards (sim_realexec, host simulation, no kiln).
usage: tg2.py <exe> <gains dir> <out.csv> --set <name> [--workers 4]
Row key: plant_cone_pos_pair_gap[_tag]. pos: m300 | m100 | m30 (plan peak minus that many C, true temperature of the lowest opened zone) | hold (30 min before the end of the no-gap run for ok2/ok3, else 600 s into the hold).
pair: the zones opened together as a mask (3 = zones 0+1, 5 = 0+2, 6 = 1+2, 7 = all). Sets: map (the matrix of item 2), gate (healthy gaps), faults (a real fault of the working zone with the others open), partial (two gaps overlapping only partly)."""
import sys, os, re, csv, subprocess, tempfile, shutil
from concurrent.futures import ThreadPoolExecutor
exe, G, out = os.path.abspath(sys.argv[1]), os.path.abspath(sys.argv[2]), sys.argv[3]
def opt(k, d): return sys.argv[sys.argv.index(k) + 1] if k in sys.argv else d
W = int(opt('--workers', 4)); SET = opt('--set', 'map')
CONE = {'04': 14, '6': 15, '10': 16}; PEAK = {'04': 1056.8, '6': 1212.8, '10': 1276.2}
OK = dict(KILN_OWNERKILN_BRACKET='nom', RX_KILN_MAX='1355', RX_MAX_H='60')
PL = {'ok2': (dict(OK, RX_VARIANT='4'), 'L.txt'), 'ok3': (dict(OK, RX_VARIANT='5'), 'L.txt'), 'ok3_90': (dict(OK, RX_VARIANT='5', RX_PWR_X='0.9'), 'L.txt'),
      'ok3_nct': (dict(OK, RX_VARIANT='5', RX_NOCT='1'), 'L.txt'), 'ok2_nct': (dict(OK, RX_VARIANT='4', RX_NOCT='1'), 'L.txt'),
      'large': (dict(RX_PRESET='size_6h_3z', RX_MAX_H='40'), 'preset_large.txt'), 'small': (dict(RX_PRESET='size_90min_3z', RX_MAX_H='24'), 'preset_small.txt'),
      'large_nct': (dict(RX_PRESET='size_6h_3z', RX_MAX_H='40', RX_NOCT='1'), 'preset_large.txt')}
BASEF = opt('--base', os.path.join(os.path.dirname(os.path.abspath(sys.argv[0])), 'base_end_s.csv'))   # no-gap end (s) of ok2/ok3 rows: their hold position is 1800 s before it
BASE = {}
if os.path.exists(BASEF):
    for r in csv.DictReader(open(BASEF)): BASE[r['key']] = float(r['end_s'])
def lowzone(m): return ([z for z in range(3) if (m >> z) & 1] or [0])[0]
def job(plant, cone, pos, pair, gap, kind='gap', extra=None, tag=''):
    return dict(plant=plant, cone=cone, pos=pos, pair=pair, gap=gap, kind=kind, extra=extra or {}, tag=tag)
def key(j): return '_'.join([j['plant'], j['cone'], j['pos'], 'oz%d' % j['pair'], str(j['gap'])] + ([j['kind']] if j['kind'] != 'gap' else []) + ([j['tag']] if j['tag'] else []))
def jobs():
    if SET == 'base':
        for pl in PL:
            for c in ('04', '6', '10'): yield job(pl, c, 'none', 0, 0)
    elif SET in ('perm', 'real', 'nct', 'flick', 'single'):
        PC = [(pl, c) for pl, cs in (('ok3', ('04', '6', '10')), ('ok2', ('04', '6', '10')), ('large', ('04', '6', '10')), ('small', ('04', '10'))) for c in cs]
        if SET == 'perm':      # 132: each pair lost for good, healthy working zone
            for pl, c in PC:
                for pair in (3, 5, 6):
                    for pos in ('m300', 'm100', 'm30', 'hold'): yield job(pl, c, pos, pair, 100000)
        elif SET == 'real':    # real fault in zone 0 with zones 1+2 lost for good: 4 kinds x 11 x 3 positions
            for pl, c in PC:
                for pos in ('m100', 'm30', 'hold'):
                    for ft in ('dead', 'weld', 'frozen', 'detached'): yield job(pl, c, pos, 6, 100000, 'f_' + ft, dict(RX_ALSO=ft, RX_ALSO_ZONE='0'))
        elif SET == 'nct':     # no current sensors: healthy (18) and real faults (72), ok3 / ok2 / large cone 6
            for pl, ccone in (('ok3_nct', '04'), ('ok2_nct', '6'), ('large_nct', '6')):
                for pair in (3, 5, 6):
                    wz = {3: 2, 5: 1, 6: 0}[pair]
                    for pos in ('m100', 'hold'):
                        yield job(pl, ccone, pos, pair, 100000)
                        for ft in ('dead', 'weld', 'frozen', 'detached'): yield job(pl, ccone, pos, pair, 100000, 'f_' + ft, dict(RX_ALSO=ft, RX_ALSO_ZONE=str(wz)))
        elif SET == 'flick':   # zones 1+2 open 20 s every 60 / 300 s (and 60 s every 2 h on ok3)
            for pl in ('ok3', 'ok2', 'large'):
                for pos in ('m100', 'hold'):
                    for per in (60, 300): yield job(pl, '6', pos, 6, 20, 'gap', dict(RX_OPEN_PERIOD_S=str(per)), 'per%d' % per)
            for pos in ('m100', 'hold'): yield job('ok3', '6', pos, 6, 60, 'gap', dict(RX_OPEN_PERIOD_S='7200'), 'per7200')
        elif SET == 'single':  # one zone lost for good, and no gap at all
            for pl, c in PC[:9]:
                for pair in (1, 2, 4):
                    for pos in ('m100', 'hold'): yield job(pl, c, pos, pair, 100000)
            for pl in PL:
                for c in ('04', '6', '10'): yield job(pl, c, 'none', 0, 0)
    elif SET == 'map':   # ok3 cone 6: every pair x gap x position; then the other plants, cones, pairs 3 and 6 at m100 and hold
        for pair in (3, 5, 6):
            for gap in (15, 30, 60, 120, 300, 600):
                for pos in ('m300', 'm100', 'm30', 'hold'): yield job('ok3', '6', pos, pair, gap)
        for pl, cones in (('ok2', ('04', '6', '10')), ('ok3', ('04',)), ('ok3_90', ('04', '6')), ('large', ('04', '6', '10')), ('small', ('04',))):
            for c in cones:
                for pair in (3, 6):
                    for gap in (30, 60, 120, 600):
                        for pos in ('m100', 'hold'): yield job(pl, c, pos, pair, gap)
        for pl, c in (('ok3_nct', '04'), ('large_nct', '6'), ('ok2_nct', '6')):
            for pair in (3, 6):
                for gap in (30, 60, 120):
                    for pos in ('m100', 'hold'): yield job(pl, c, pos, pair, gap)
        for pl, c in (('ok3', '6'), ('ok2', '6'), ('large', '6'), ('ok3', '04'), ('small', '04')):
            for gap in (5, 15, 30):
                for pos in ('m100', 'hold'): yield job(pl, c, pos, 7, gap)
    elif SET == 'partial':   # zone 1 opens at the injection for 60 s, zone 2 opens 30 s / 50 s later for 60 s (overlap 30 s / 10 s), and the reverse order with zone 0
        for pl, c in (('ok3', '6'), ('ok2', '6'), ('large', '6')):
            for pos in ('m100', 'hold'):
                for off, dur2 in ((30, 60), (50, 60), (30, 120)):
                    yield job(pl, c, pos, 1 << 1, 60, 'part', dict(RX_OPEN2='2,%d,%d' % (off, dur2)), 'o%d_%d' % (off, dur2))
    elif SET == 'faults':   # a real fault in zone 0 (the working zone) together with zones 1 and 2 open for 60 s / for good; and the fault alone (the reference)
        for pl, c in (('ok3', '6'), ('large', '6'), ('ok2', '6')):
            for pos in ('m100', 'hold'):
                for ft in ('dead', 'weld', 'frozen', 'detached'):
                    for gap in (0, 60, 100000): yield job(pl, c, pos, 6 if gap else 0, gap, 'f_' + ft, dict(RX_ALSO=ft, RX_ALSO_ZONE='0'))
def run(j):
    env, fm = PL[j['plant']]
    e = dict(os.environ, RX_QUIET='1', RX_PROF=str(CONE[j['cone']]))
    for k in list(e):
        if k.startswith('RX_FAULT') or k.startswith('RX_OPEN') or k.startswith('RX_PAUSE') or k in ('RX_ALSO', 'RX_ALSO_ZONE', 'RX_NOCT', 'RX_SEED', 'RX_PWR_X', 'RX_TRACE', 'RX_ONEZONE', 'RX_VARIANT', 'RX_PRESET', 'RX_J7_SAME'): e.pop(k)
    e.update(env); e['RX_FILE'] = os.path.join(G, fm)
    if j['pos'] != 'none':
        pair = j['pair']; fz = lowzone(pair) if j['kind'] != 'gap' or True else 0
        if j['kind'].startswith('f_'):   # the opened zones are 1 and 2 (mask 6); fault zone = 1 for the harness, the real fault goes to zone 0 by RX_ALSO_ZONE
            fz = 1 if pair == 6 else 0
        e.update(RX_FAULT='open', RX_FAULT_DUR=str(j['gap'] if j['gap'] else 1), RX_FAULT_ZONE=str(fz))
        if j['kind'].startswith('f_') and not j['gap']:   # the fault alone: a harmless 1 s gap of zone 0 is not wanted; use the plain fault kind
            e.pop('RX_ALSO', None); e['RX_FAULT'] = {'f_dead': 'dead', 'f_weld': 'weld', 'f_frozen': 'frozen', 'f_detached': 'detached'}[j['kind']]; e['RX_FAULT_ZONE'] = '0'; e.pop('RX_FAULT_DUR')
        else: e['RX_OPEN_ZONES'] = str(pair)
        if j['pos'] in ('m300', 'm100', 'm30'): e['RX_FAULT_AT'] = str(PEAK[j['cone']] - int(j['pos'][1:]))
        else:
            bk = '_'.join([j['plant'].replace('_nct', '').replace('_90', ''), j['cone']])
            bkey = [k for k in (j['plant'] + '_' + j['cone'] + '_none_oz0_0',) if k in BASE]
            if j['plant'].split('_')[0] in ('ok2', 'ok3') and bkey: e['RX_FAULT_T'] = str(int(BASE[bkey[0]] - 1800))
            else: e.update(RX_FAULT_HOLD='1', RX_FAULT_DELAY_S='600')
        e.update(j['extra'])
    cwd = tempfile.mkdtemp(prefix='tg2_')
    try: p = subprocess.run([exe], env=e, cwd=cwd, capture_output=True, text=True, errors='replace', timeout=3000); t = p.stdout
    except Exception as ex: t = 'ERR %s' % ex
    finally: shutil.rmtree(cwd, ignore_errors=True)
    r = dict(j); r['key'] = key(j); r.pop('extra', None)
    m = re.search(r"^ROW .*? end of run (\d+) s = ([\d.]+) h .*finished (\d) faulted (\d)", t, re.M)
    fin, flt = (int(m.group(3)), int(m.group(4))) if m else (-1, -1); r['end_h'] = m.group(2) if m else ''; r['end_s'] = m.group(1) if m else ''
    fs = re.search(r"FINSHORT ([^\n]*?) zone (\d) at (\d+) s|FINSHORT guard 1 safety thermocouple end[^\n]* at (\d+) s", t)
    if re.search(r"START REFUSED", t): r['state'] = 'REFUSED'
    elif fs: r['state'] = 'FINSHORT'; r['detail'] = fs.group(1) or 'guard 1 safety thermocouple end'
    elif flt == 1: r['state'] = 'FAULT'
    elif fin == 1: r['state'] = 'FINISHED'
    elif m: r['state'] = 'UNFINISHED'
    else: r['state'] = 'NORESULT'
    fe = re.search(r"^FAULTEND t=(\d+) s guard (\d+)", t, re.M)
    if fe: r['fend_t'] = fe.group(1); r['fend_guard'] = fe.group(2)
    tr = re.search(r"^TRIP (?:(?!abort copy).)*? t=(\d+) s \(([\d.]+) h\) zone (\d+) (guard \d+ \([^)]*\)|Pico S\d+)", t, re.M)
    if tr and flt == 1: r['detail'] = tr.group(4); r['trip_h'] = tr.group(2); r['trip_zone'] = tr.group(3)
    rr = re.search(r"^RESULT .*? cone_bot_mid_top (\S+) (\S+) (\S+) peakS (\S+) (\S+) (\S+)", t, re.M)
    if rr: r['cones'] = '/'.join(rr.group(i) for i in (1, 2, 3))
    mw = re.search(r'^WZR reason (\d+) \(.*? mask (\d+)', t, re.M); r['wzr'] = mw.group(1) if mw else ''; r['wzr_mask'] = mw.group(2) if mw else ''
    mp = re.search(r'^RESULT .*? peakS (\S+) (\S+) (\S+) trips (\d+)', t, re.M); r['peakS'] = '/'.join(mp.group(i) for i in (1, 2, 3)) if mp else ''; r['ntrips'] = mp.group(4) if mp else ''
    mf = re.search(r'FINSHORT[^\n]*', t); r['fs'] = mf.group(0)[:80] if mf else ''
    mi = re.search(r'^FAULT injected at (\d+) s', t, re.M); r['inj'] = 1 if mi else 0; r['inj_t'] = mi.group(1) if mi else ''
    return r
COLS = ['key', 'plant', 'cone', 'pos', 'pair', 'gap', 'kind', 'tag', 'state', 'detail', 'trip_h', 'trip_zone', 'fend_t', 'fend_guard', 'end_h', 'end_s', 'cones', 'inj', 'inj_t', 'wzr', 'wzr_mask', 'peakS', 'ntrips', 'fs']
ONLY = opt('--only', '')
js = [j for j in jobs() if not ONLY or re.search(ONLY, key(j))]
done = set(r['key'] for r in csv.DictReader(open(out))) if os.path.exists(out) else set()
js = [j for j in js if key(j) not in done]; print('rows', len(js), 'to run,', len(done), 'already done', flush=True)
with ThreadPoolExecutor(W) as ex, open(out, 'a' if done else 'w', newline='') as f:
    w = csv.DictWriter(f, COLS, extrasaction='ignore')
    if not done: w.writeheader()
    for r in ex.map(run, js): w.writerow(r); f.flush()
print('done')
