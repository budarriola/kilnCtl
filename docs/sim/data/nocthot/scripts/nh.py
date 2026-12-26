#!/usr/bin/env python3
"""DEADCOLD matrix runner. One sim_realexec firing per row (real profile executor on the ownerkiln2 plant); prints/records the user-visible events.
usage: dcrun.py <exe> <rows.json> <out.json> [workers]"""
import os, re, sys, json, subprocess, hashlib
from concurrent.futures import ThreadPoolExecutor
S = os.environ.get('DC_SCRATCH', 'C:/wt/nocthot_scratch')
def run(row):
    tag, env = row['tag'], row['env']
    e = dict(os.environ, KILN_OWNERKILN_BRACKET=row.get('bracket', 'nom'), RX_VARIANT='4', RX_MAX_H=str(row.get('maxh', 60)), RX_QUIET='0', RX_KILN_MAX='1355',
             RX_FILE='%s/g/%s' % (S, row.get('gains', 'L.txt')), RX_PROF=str(row.get('prof', 14)), RX_PHASE='1', RX_XZONE_C='150', RX_XZONE_PERIOD_S='1800', DC_EVENTS='1', DC_K4CLOSED='1')
    var = row.get('var', 0)
    if var == 1: e.update(RX_SEED='11', RX_START_C='18', RX_SUPPLY_AMP='0.01', RX_SUPPLY_SEED='1')
    if var == 2: e.update(RX_SEED='12', RX_START_C='28', RX_SUPPLY_AMP='0.01', RX_SUPPLY_SEED='2')
    if var >= 3: e.update(RX_SEED=str(10 + var), RX_START_C=str(16 + (var * 3) % 14), RX_SUPPLY_AMP='0.01', RX_SUPPLY_SEED=str(var))
    e.update(env)
    e['RX_TRACE'] = '%s/tr/%s.csv' % (S, hashlib.md5(tag.encode()).hexdigest()[:12])
    for k in list(e):
        if e[k] is None: del e[k]
    try:
        pr = subprocess.run([row['exe']], env=e, capture_output=True, text=True, errors='replace', timeout=3000); o = pr.stdout; err = pr.stderr
    except Exception as ex: return dict(tag=tag, err=str(ex))
    d = dict(tag=tag)
    g1w = [l for l in err.splitlines() if l.startswith('G1WIN')]
    d['g1win_last'] = g1w[-1:]
    d['trip_text'] = [l[:240] for l in o.splitlines() if l.startswith('TRIP')][:1]
    m = re.search(r'ROW .*? end of run (\d+) s = ([\d.]+) h \(end of hold ([\d.]+) h\) \| finished (\d) faulted (\d)', o)
    r = re.search(r'RESULT .*? hours ([\d.]+) cone_bot_mid_top ([-+\d.na]+) ([-+\d.na]+) ([-+\d.na]+) peakS (\d+) (\d+) (\d+) trips (\d+)', o)
    if 'START_REFUSED' in o: d['refused'] = re.search(r'START REFUSED: (.*)', o).group(1)[:120]
    if m: d.update(end_h=float(m.group(2)), hold_end_h=float(m.group(3)), finished=int(m.group(4)), faulted=int(m.group(5)))
    if r: d.update(cone=[r.group(i) for i in (2, 3, 4)], peakS=[int(r.group(i)) for i in (5, 6, 7)], trips=int(r.group(8)))
    d['trips_l'] = [dict(h=float(a), z=int(b), g=int(c)) for a, b, c in re.findall(r'TRIP [^\n]*? \(([\d.]+) h\) zone (\d) guard (\d+)', o)][:3]
    d['ev'] = [(int(a), t.strip()) for a, t in re.findall(r'^DCEV t (\d+) s (.*)$', o, re.M)]
    d['dcp'] = [(int(a), t.strip()) for a, t in re.findall(r'^DCP t (\d+) s (.*)$', o, re.M)]
    fs = re.search(r'FINSHORT ([^\n]*)', o); d['finshort'] = fs.group(1)[:100] if fs else ''
    dg = re.search(r'DIAG max lag behind target bot/mid/top (\d+) (\d+) (\d+) C;.*?ramp lock ([\d.]+) h', o)
    if dg: d['maxlag'] = [int(dg.group(i)) for i in (1, 2, 3)]; d['lock_h'] = float(dg.group(4))
    tr = e['RX_TRACE']
    if os.path.exists(tr) and not os.environ.get('DC_KEEP'): os.remove(tr)
    inj = re.search(r'FAULT injected at (\d+) s', o); d['inj_s'] = int(inj.group(1)) if inj else None
    fe = re.search(r'FAULTEND t=(\d+) s guard (\d+)', o); d['faultend'] = [int(fe.group(1)), int(fe.group(2))] if fe else None
    rf = re.search(r'RUN-FAULT: zone (\d)', o); d['runfault_zone'] = int(rf.group(1)) - 1 if rf else None
    return d
if __name__ == '__main__':
    exe, rows, out = sys.argv[1], json.load(open(sys.argv[2])), sys.argv[3]
    for r in rows: r['exe'] = exe
    with ThreadPoolExecutor(int(sys.argv[4]) if len(sys.argv) > 4 else 10) as ex: res = list(ex.map(run, rows))
    json.dump(res, open(out, 'w'), indent=0); print('done', len(res))
