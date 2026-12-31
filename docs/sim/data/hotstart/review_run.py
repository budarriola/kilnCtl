#!/usr/bin/env python3
"""HOTSTART review runner, resumable. usage: runj.py <out.csv> <jobs.txt> <workers> ; job line: tag|plant|gain|prof|start|K=V|..."""
import sys, os, re, csv, subprocess, tempfile, shutil
from concurrent.futures import ThreadPoolExecutor
out, spec, W = sys.argv[1], sys.argv[2], int(sys.argv[3])
EXE = os.environ.get('HSEXE', 'C:/wt/hotstartrev_s/out/kilnctl_host_tests_sim_realexec.exe')
G = os.environ.get('HSG', 'C:/wt/hotstartrev_s/g')
OWN = dict(RX_VARIANT=5, KILN_OWNERKILN_BRACKET='nom', RX_KILN_MAX=1355, RX_MAX_H=40)
PL = {'large_1z': (dict(RX_PRESET='size_6h_3z', RX_ONEZONE=1, RX_MAX_H=40), 'preset_large'), 'large_3z': (dict(RX_PRESET='size_6h_3z', RX_MAX_H=40), 'preset_large'),
 'small_1z': (dict(RX_PRESET='size_90min_3z', RX_ONEZONE=1, RX_MAX_H=24), 'preset_small'), 'small_3z': (dict(RX_PRESET='size_90min_3z', RX_MAX_H=24), 'preset_small'),
 'ok3n_1z': (dict(OWN, RX_ONEZONE=1), 'Ln_oz'), 'ok3n_3z': (OWN, 'Ln'), 'ok3_1z': (dict(OWN, RX_ONEZONE=1), 'L_oz'), 'ok3_3z': (OWN, 'L'), 'nom_3z': (dict(RX_MAX_H=40), 'nom_Ln')}
C = ['tag','plant','gain','prof','start','extra','end_s','fin','flt','trip','msg','hours','cone','peakS','over3h','over3h_t','overall','low1h','refused']
def run(j):
    tag, pl, gn, prof, st = j[:5]; ex = dict(a.split('=', 1) for a in j[5:])
    env, b = PL[pl]; f = G + '/' + (b if gn == 'own' else 'g_%s_%s' % (b, gn)) + '.txt'
    e = {k: v for k, v in os.environ.items() if not k.startswith('RX_')}
    cwd = tempfile.mkdtemp(prefix='hr_')
    e.update(RX_QUIET='1', RX_PROF=prof, RX_SEED='1', RX_START_C=st, RX_FILE=f, RX_TRACE=cwd.replace('\\', '/') + '/t.csv'); e.update({k: str(v) for k, v in env.items()}); e.update(ex)
    r = dict(tag=tag, plant=pl, gain=gn, prof=prof, start=st, extra=' '.join(j[5:]), end_s=-1, fin=-1, flt=-1, refused=0)
    try:
        t = subprocess.run([EXE], env=e, cwd=cwd, capture_output=True, text=True, errors='replace', timeout=3000).stdout
        m = re.search(r"^ROW .*? end of run (\d+) s = ([\d.]+) h .*finished (\d) faulted (\d)", t, re.M)
        if m: r['end_s'], r['fin'], r['flt'] = m.group(1), m.group(3), m.group(4)
        m = re.search(r"^TRIP .*? t=(\d+) s \(([\d.]+) h\) zone (\d+) (guard \d+|Pico S\d+)([^\n]*)", t, re.M)
        if m: r['trip'], r['msg'] = '%s@%s z%s' % (m.group(4), m.group(1), m.group(3)), m.group(5).strip()[:90]
        m = re.search(r"^RESULT .*? hours ([\d.]+) cone_bot_mid_top (\S+) (\S+) (\S+)", t, re.M)
        if m: r['hours'], r['cone'] = m.group(1), '/'.join(m.group(2, 3, 4))
        m = re.search(r"^RESULT .*? peakS (\S+) (\S+) (\S+)", t, re.M)
        if m: r['peakS'] = '/'.join(m.group(1, 2, 3))
        if 'START REFUSED' in t: r['refused'], r['msg'] = 1, re.search(r"START REFUSED: (.*)", t).group(1)[:90]
        nz = 1 if 'RX_ONEZONE' in env else 3; o3 = oa = lo = -999.0; o3t = 0
        for q in csv.DictReader(open(cwd + '/t.csv')):
            tt, sp = float(q['t']), float(q['sp'])
            for z in range(nz):
                d = float(q['s%d' % z]) - sp
                if 600 <= tt <= 10800 and d > o3: o3, o3t = d, tt
                if tt >= 600 and d > oa: oa = d
                if tt <= 3600 and -d > lo: lo = -d
        r['over3h'], r['over3h_t'], r['overall'], r['low1h'] = '%.1f' % o3, '%.0f' % o3t, '%.1f' % oa, '%.1f' % lo
    except Exception as x: r['msg'] = 'ERR %s' % x
    finally: shutil.rmtree(cwd, ignore_errors=True)
    return r
jobs = [tuple(l.strip().split('|')) for l in open(spec) if l.strip()]
done = set()
if os.path.exists(out): done = {(r['tag'], r['plant'], r['gain'], r['prof'], r['start'], r['extra']) for r in csv.DictReader(open(out))}
todo = [j for j in jobs if (j[0], j[1], j[2], j[3], j[4], ' '.join(j[5:])) not in done]
new = not os.path.exists(out)
with ThreadPoolExecutor(W) as ex, open(out, 'a', newline='') as f:
    w = csv.DictWriter(f, C, extrasaction='ignore')
    if new: w.writeheader()
    for r in ex.map(run, todo): w.writerow(r); f.flush()
open(out + '.done', 'w').write('%d' % len(jobs))
