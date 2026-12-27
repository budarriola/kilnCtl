#!/usr/bin/env python3
"""PAUSEFIX round 2 runner (1 s sampling): copy of pg_run.py with the sets slip2 / lid / healthy2 / twice and per-row extra switches (job tuple element 6).
PAUSEG4 matrix runner: one sim_realexec firing per row, a pause/resume through the real profile_executor_pause()/_resume() (RX_PAUSE_* switches of the scratch harness patch).
usage: pg_run.py <exe> <gains dir> <out.csv> [--workers 6] [--set main|ramps|faults] [--env K=V ...]   (env K=V are added to every row, e.g. the fix switch PG_FIX=1)"""
import sys, os, re, csv, subprocess, tempfile, shutil
from concurrent.futures import ThreadPoolExecutor
exe, G, out = sys.argv[1], sys.argv[2], sys.argv[3]
def opt(k, d): return sys.argv[sys.argv.index(k) + 1] if k in sys.argv else d
W = int(opt('--workers', 6)); SET = opt('--set', 'main'); PROF = int(opt('--prof', 15)); ONLY = opt('--plants', '')
EXTRA = dict(a.split('=', 1) for a in sys.argv if '=' in a and a.split('=', 1)[0].isupper() and not a.startswith('--'))
OWN = dict(RX_VARIANT=4, KILN_OWNERKILN_BRACKET='nom', RX_KILN_MAX=1355, RX_MAX_H=40)
PL = {  # name: (env, ct)
 'own3_model_ct': (dict(OWN, RX_FILE=G + '/L.txt'), 1), 'own3_model_noct': (dict(OWN, RX_FILE=G + '/L.txt'), 0), 'own3_nomodel_ct': (dict(OWN, RX_FILE=G + '/Ln.txt'), 1),
 'own1_model_ct': (dict(OWN, RX_FILE=G + '/L_oz.txt', RX_ONEZONE=1), 1), 'own1_model_noct': (dict(OWN, RX_FILE=G + '/L_oz.txt', RX_ONEZONE=1), 0), 'own1_nomodel_ct': (dict(OWN, RX_FILE=G + '/Ln_oz.txt', RX_ONEZONE=1), 1),
 'small_3z': (dict(RX_FILE=G + '/preset_small.txt', RX_PRESET='size_90min_3z', RX_MAX_H=24), 1), 'large_3z': (dict(RX_FILE=G + '/preset_large.txt', RX_PRESET='size_6h_3z', RX_MAX_H=40), 1),
 'large_1z': (dict(RX_FILE=G + '/preset_large.txt', RX_PRESET='size_6h_3z', RX_ONEZONE=1, RX_MAX_H=40), 1),
 'ok3_3z': (dict(OWN, RX_VARIANT=5, RX_FILE=G + '/L.txt'), 1), 'ok3_1z': (dict(OWN, RX_VARIANT=5, RX_FILE=G + '/L_oz.txt', RX_ONEZONE=1), 1)}
LEVELS = ['200', '600', '900', '1050', '1150', 'hold'] if PROF == 15 else ['200', '600', '900', '1000', 'hold'] if PROF == 14 else ['600', '900', '1100', '1250', 'hold']; DURS = [60, 120, 300, 900, 3600]
if opt('--durs', ''): DURS = [int(x) for x in opt('--durs', '').split(',')]
if opt('--levels', ''): LEVELS = opt('--levels', '').split(',')
def jobs():
    if SET == 'main':
        for pl in PL:
            if ONLY and pl not in ONLY.split(','): continue
            yield (pl, PROF, 'none', 0, '')
            for lv in LEVELS:
                for d in DURS: yield (pl, PROF, lv, d, '')
    elif SET == 'ramps':
        for prof in (951, 952, 953):
            for lv in ('600', '900', 'hold'):
                for d in (120, 300, 900): yield ('own3_model_ct', prof, lv, d, '')
            yield ('own3_model_ct', prof, 'none', 0, '')
        for lv in ('600', '1050'):
            for d in (120, 300, 900): yield ('own1_model_ct', 15, lv, d, '')
    elif SET == 'healthy':  # the PAUSEFIX review matrix: healthy firings, no fault, every plant, both cones, pauses 60 s to 3 h
        for pl in ('own3_model_ct', 'own1_model_ct', 'ok3_3z', 'ok3_1z', 'large_3z', 'large_1z', 'small_3z'):
            if ONLY and pl not in ONLY.split(','): continue
            for prof in (14, 15):
                if pl == 'small_3z' and prof == 15: continue  # does not finish cone 6 in 24 h even without a pause
                yield (pl, prof, 'none', 0, '')
                for lv in ('600', '900', '1050', 'hold'):
                    for d in [int(x) for x in opt('--hdurs', '60,300,900,3600,10800').split(',')]: yield (pl, prof, lv, d, '')
    elif SET == 'slip':  # a thermocouple that slips by a constant offset at the pause (RX_STEP_C, permanent): 1 zone with its own independent safety thermocouple (sep) and with one that follows the zone (same), 3 zones
        for pl, kind in (('own1_model_ct', 'sep'), ('own1_model_ct', 'same'), ('own3_model_ct', 'sep')):
            for prof in (14, 15):
                for slip in [int(x) for x in opt('--slips', '-15,-20,-30,-40,-60,-100,-150').split(',')]:
                    yield (pl, prof, '900', 300, 'slip%d%s' % (slip, kind))
                    yield (pl, prof, 'nopause', 0, 'slip%d%s' % (slip, kind))
    elif SET == 'slip2':  # slip of SIZE C arriving over DUR s at the pause (RX_STEP_FALL_S, permanent), pause 300 s at 900 C; plants as the slip set
        for pl, kind in (('own1_model_ct', 'same'), ('own1_model_ct', 'sep'), ('own3_model_ct', 'sep')):
            for prof in (14, 15):
                for slip in [int(x) for x in opt('--slips', '-40,-60,-100,-150,-250').split(',')]:
                    for dur in [int(x) for x in opt('--sdurs', '0,3,10,30,60,300').split(',')]:
                        yield (pl, prof, '900', 300, 'slip%d%s' % (slip, kind), {'RX_STEP_FALL_S': dur} if dur > 0 else {})
    elif SET == 'lid':  # a lid: fall SIZE over FALL s, recovery over REC s, at the pause; pauses 300 / 900 s at 900 C; one zone (same) and three zones (all zones)
        for pl, kind, allz in (('own1_model_ct', 'same', 0), ('own3_model_ct', 'sep', 1), ('own3_model_ct', 'sep', 0)):
            for prof in (14,):
                for size in (-40, -70, -100):
                    for fall in (10, 60):
                        for rec in (120, 600, 1800):
                            for pz in (300, 900):
                                x = {'RX_STEP_FALL_S': fall, 'RX_STEP_REC_S': rec}
                                if allz: x['RX_STEP_ALL'] = 1
                                for nz in opt('--noises', '0.3').split(','): yield (pl, prof, '900', pz, 'slip%d%s' % (size, kind), dict(x, RX_NOISE_C=nz))
    elif SET == 'twice':  # healthy rows with a second pause: 12 rows (cone 04 and 6, hold and 900 C, first pause 900 s, second 5 / 60 / 120 s, 120 s and 20 min after the first resume), 3-zone and 1-zone
        for pl in ('own3_model_ct', 'own1_model_ct'):
            for prof in (14, 15):
                for lv in ('900', 'hold'):
                    for d2, after in ((5, 120), (120, 1200)):
                        yield (pl, prof, lv, 900, '', {'RX_PAUSE2_S': d2, 'RX_PAUSE2_AFTER_S': after})
    elif SET == 'integral':  # small_3z cone 10 (prof 16) and the other plants: the pause levels and durations of the integral study
        for pl in (opt('--plants', 'small_3z,own3_model_ct,own1_model_ct,ok3_3z,ok3_1z,large_3z,large_1z').split(',')):
            for prof in ([int(x) for x in opt('--profs', '16').split(',')]):
                yield (pl, prof, 'none', 0, '')
                for lv in opt('--levels', '600,900,hold').split(','):
                    for d in (60, 300, 900, 3600, 10800): yield (pl, prof, lv, d, '')
    elif SET == 'faults':
        for pl in ('own3_model_ct', 'own3_model_noct', 'own1_model_ct'):
            for fl in ('dead', 'weld', 'detached', 'pulled'):
                for lv in ('900', '1050', 'hold'):
                    for d in (120, 300, 900): yield (pl, PROF, lv, d, fl)
def run(j):
    pl, prof, lv, d, fl = j[:5]; xe = j[5] if len(j) > 5 else {}
    env, ct = PL[pl]
    e = dict(os.environ, RX_QUIET='1', RX_PROF=str(prof)); [e.pop(k, None) for k in ('RX_NOCT', 'RX_PAUSE_S', 'RX_PAUSE_AT_C', 'RX_PAUSE_HOLD', 'RX_PAUSE_DELAY_S')]
    e.update({k: str(v) for k, v in env.items()}); e.update(EXTRA); e.update({k: str(v) for k, v in xe.items()})
    if not ct: e['RX_NOCT'] = '1'
    if fl.startswith('slip'):
        m = re.match(r'slip(-?\d+)(sep|same)', fl); e['RX_FAULT'] = 'tcstep'; e['RX_STEP_C'] = m.group(1); e['RX_FAULT_ZONE'] = '0' if 'RX_ONEZONE' in env else '2'
        if m.group(2) == 'same': e['RX_J7_SAME'] = '1'
        if lv == 'nopause': e['RX_FAULT_AT'] = '900'
        else: e['RX_FAULT_PAUSE'] = '0'
    elif fl: e['RX_FAULT'] = fl; e['RX_FAULT_ZONE'] = '0' if 'RX_ONEZONE' in env else '1'; e['RX_FAULT_PAUSE'] = '1'
    if lv == 'nopause': lv = 'none'
    if lv != 'none':
        e['RX_PAUSE_S'] = str(d)
        if lv == 'hold': e['RX_PAUSE_HOLD'] = '1'; e['RX_PAUSE_DELAY_S'] = '120'
        else: e['RX_PAUSE_AT_C'] = lv
    cwd = tempfile.mkdtemp(prefix='pg_')
    try: p = subprocess.run([exe], env=e, cwd=cwd, capture_output=True, text=True, errors='replace', timeout=3000); t = p.stdout
    except Exception as ex: t = 'ERR %s' % ex
    finally: shutil.rmtree(cwd, ignore_errors=True)
    r = dict(plant=pl, prof=prof, level=j[2], pause_s=d, fault=fl)
    m = re.search(r"PAUSEG4 fall30 ([\d.]+) C", t); r['fall30'] = m.group(1) if m else ''
    m = re.search(r"PAUSEG4 fallref ([\d.-]+) C", t); r['fallref'] = m.group(1) if m else ''
    m = re.search(r"TCSTEP zone (\d) notice", t); r['notice'] = m.group(1) if m else ''
    m = re.search(r"^RESULT .*? peakS (\S+) (\S+) (\S+)", t, re.M); r['peakS'] = '/'.join(m.group(1, 2, 3)) if m else ''
    m = re.search(r"^ROW .*? end of run (\d+) s = ([\d.]+) h .*finished (\d) faulted (\d)", t, re.M)
    r['end_s'], r['fin'], r['flt'] = (int(m.group(1)), int(m.group(3)), int(m.group(4))) if m else (-1, -1, -1)
    m = re.search(r"START REFUSED: (.*)", t); r['refused'] = m.group(1)[:80] if m else ''
    tr = re.search(r"^TRIP .*? t=(\d+) s \(([\d.]+) h\) zone (\d+) (guard \d+|Pico S\d+)[^\n]*", t, re.M)
    r['trip_s'], r['trip_zone'], r['trip_guard'] = (int(tr.group(1)), int(tr.group(3)), tr.group(4)) if tr else ('', '', '')
    m = re.search(r"PAUSEG4 pause t (\d+) s ok (\d) sp ([\d.]+) seg (\d+) dwell (\d) read (\S+) (\S+) (\S+)", t); r['pause_t'] = int(m.group(1)) if m else ''; r['pause_ok'] = m.group(2) if m else ''
    r['pause_read'] = '/'.join(m.group(i) for i in (6, 7, 8)) if m else ''; r['sp_at_pause'] = m.group(3) if m else ''
    m = re.search(r"PAUSEG4 resume t (\d+) s ok (\d) sp ([\d.]+) read (\S+) (\S+) (\S+) fell (\S+) (\S+) (\S+)", t); r['resume_t'] = int(m.group(1)) if m else ''; r['sp_at_resume'] = m.group(3) if m else ''
    r['fell'] = '/'.join(m.group(i) for i in (7, 8, 9)) if m else ''
    r['min_after_resume'] = round((r['trip_s'] - r['resume_t']) / 60.0, 1) if (tr and m) else ''
    ms = re.findall(r"PAUSEG4 track t\+(\d+) s g4max (\d+) s lagmax ([\d.-]+) C in_band_after (\S+) s regained_after (\S+) s", t)
    if ms: r['g4max_s'], r['lagmax_c'], r['in_band_s'], r['regain_s'] = ms[-1][1], ms[-1][2], ms[-1][3], ms[-1][4]
    m = re.search(r"^RESULT .*? hours ([\d.]+) cone_bot_mid_top (\S+) (\S+) (\S+)", t, re.M); r['hours'], r['cone'] = (m.group(1), '/'.join(m.group(2, 3, 4))) if m else ('', '')
    return r
js = list(jobs()); print('rows', len(js), flush=True)
COLS = ['plant', 'prof', 'level', 'pause_s', 'fault', 'end_s', 'fin', 'flt', 'refused', 'trip_s', 'trip_zone', 'trip_guard', 'min_after_resume', 'pause_t', 'pause_ok', 'sp_at_pause', 'sp_at_resume', 'pause_read', 'fell', 'g4max_s', 'lagmax_c', 'in_band_s', 'regain_s', 'hours', 'cone', 'peakS', 'fall30', 'fallref', 'notice']
with ThreadPoolExecutor(W) as ex, open(out, 'w', newline='') as f:
    w = csv.DictWriter(f, COLS, extrasaction='ignore'); w.writeheader()
    for r in ex.map(run, js): w.writerow(r); f.flush()
print('done')
