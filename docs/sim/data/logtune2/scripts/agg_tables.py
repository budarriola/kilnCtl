#!/usr/bin/env python3
"""LOGTUNE2: aggregate the run JSON files (main, ext, q4) into compact CSV and markdown tables.
usage: python agg_tables.py <dir with main.json ext.json q4.json> <out dir>"""
import json, sys, os, csv, collections
import numpy as np
src, out = sys.argv[1], sys.argv[2]
os.makedirs(out, exist_ok=True)
R = []
for f in ('main.json', 'ext.json'): R += json.load(open(os.path.join(src, f)))
Q = json.load(open(os.path.join(src, 'q4.json'))); P = json.load(open(os.path.join(src, 'q4_profs.json')))
def cone(r): return r.get('cone_sections') or r.get('cone')
def outcome(r):
    if r.get('refused'): return 'refused'
    if r.get('faulted'):
        t = r['trip_list'][0] if r.get('trip_list') else {}
        return 'FAULT g%s %.1fh' % (t.get('guard'), t.get('h', 0))
    if not r.get('finished'): return 'unfinished %.0fh' % r.get('total_h', 0)
    if r.get('finshort'): return 'finished short'
    w = r.get('wzr', {}).get('reason')
    return {1: 'done (heat work)', 2: 'done (lead cap)', 3: 'done (hold-back cap)'}.get(w, 'done')
# ---- runs.csv
cols = ['tag', 'kind', 'set', 'bracket', 'cone', 'witness', 'var', 'outcome', 'cone_b', 'cone_m', 'cone_t', 'hold_end_h', 'total_h', 'peak_true_c', 'peak_read_c', 'peak_minus_prog_c', 'over_hold_c', 'spread_mean_c', 'spread_max_c', 'read_spread_max_c', 'maxlag_c', 'g1_probe_starts', 'g1_defer_s', 'g3_off_longest_s', 'g3_off_rise_c', 'trip_guard', 'trip_h', 'trip_text', 'wzr', 'finshort']
rows = []
for r in R:
    k, st, br, pr, w, v = r['tag'].split('|')
    c = cone(r) or [None] * 3
    sp = r.get('spread_climb') or {}
    g3 = max((x for x in r.get('g3_off_longest_s_rise_rate', [[0, 0, 0]])), key=lambda x: x[0])
    t = r['trip_list'][0] if r.get('trip_list') else {}
    rows.append(dict(tag=r['tag'], kind=k, set=st, bracket=br, cone={14: '04', 15: '6', 16: '10'}[int(pr)], witness=w[1:], var=v[1:], outcome=outcome(r), cone_b=c[0], cone_m=c[1], cone_t=c[2], hold_end_h=r.get('hold_end_h'), total_h=r.get('total_h'),
        peak_true_c=r.get('peak_true_any'), peak_read_c=r.get('peak_read_any'), peak_minus_prog_c=(r['peak_read_any'] - {'14': 1056.8, '15': 1212.79, '16': 1276.18}[pr]) if r.get('peak_read_any') is not None else '', over_hold_c=max(r['over_hold']) if r.get('over_hold') else '', spread_mean_c=sp.get('mean', ''), spread_max_c=sp.get('max', ''),
        read_spread_max_c=r.get('read_spread_max', ''), maxlag_c=max(r['diag']['maxlag']) if r.get('diag') else '', g1_probe_starts=r.get('g1_probe_starts'), g1_defer_s=max(r['g1_defer_used_s']) if r.get('g1_defer_used_s') else '',
        g3_off_longest_s=g3[0], g3_off_rise_c=g3[1], trip_guard=t.get('guard', ''), trip_h=t.get('h', ''), trip_text=t.get('text', '')[:70], wzr=r.get('wzr', {}).get('reason', ''), finshort=r.get('finshort', '')[:60]))
def rnd(x): return round(x, 3) if isinstance(x, float) else x
with open(os.path.join(out, 'runs.csv'), 'w', newline='') as f:
    w = csv.DictWriter(f, cols); w.writeheader()
    for r in rows: w.writerow({k: rnd(v) for k, v in r.items()})
# ---- cell table
def cell(rs):
    ok = [r for r in rs if r['cone_b'] != '' and r['cone_b'] is not None]
    d = dict(n=len(rs), faults=sum(1 for r in rs if r['outcome'].startswith('FAULT')), unfin=sum(1 for r in rs if r['outcome'].startswith('unfinished')), short=sum(1 for r in rs if r['outcome'] == 'finished short'))
    d['guards'] = sorted(set('g%s@%.1fh' % (r['trip_guard'], r['trip_h']) for r in rs if r['trip_guard'] != ''))
    good = [r for r in ok if r['outcome'].startswith('done') or r['outcome'] == 'finished short']
    if good:
        c = np.array([[r['cone_b'], r['cone_m'], r['cone_t']] for r in good], float)
        d['cone'] = c[np.abs(c).argmax(0), [0, 1, 2]]
        d['h'] = (min(r['total_h'] for r in good), max(r['total_h'] for r in good))
        d['pk'] = max(r['peak_true_c'] for r in good)
        for k in ('peak_minus_prog_c', 'over_hold_c', 'spread_max_c', 'maxlag_c', 'read_spread_max_c'):
            v = [r[k] for r in good if r[k] != '']; d[k] = max(v) if v else None
        v = [r['spread_mean_c'] for r in good if r['spread_mean_c'] != '']; d['spread_mean_c'] = float(np.mean(v)) if v else None
    return d
G = collections.defaultdict(list)
for r in rows: G[(r['kind'], r['set'], r['bracket'], r['cone'], r['witness'])].append(r)
def fmtc(c): return '%+.2f / %+.2f / %+.2f' % tuple(c)
def fmt(d):
    s = []
    s.append(fmtc(d['cone']) if 'cone' in d else '-')
    s.append('%.1f to %.1f' % d['h'] if 'h' in d else '-')
    s.append('%.0f' % d['pk'] if 'pk' in d else '-')
    oe = d.get('peak_minus_prog_c'); oh = d.get('over_hold_c')
    s.append(('%+.1f' % oe if oe is not None else '-') + ' / ' + ('%+.1f' % oh if oh is not None else '-'))
    s.append(('%.1f / %.0f' % (d['spread_mean_c'], d['spread_max_c'])) if d.get('spread_max_c') is not None else '-')
    o = []
    if d['faults']: o.append('%d of %d FAULT %s' % (d['faults'], d['n'], ' '.join(d['guards'][:3])))
    if d['unfin']: o.append('%d unfinished at 60 h' % d['unfin'])
    if d['short']: o.append('%d of %d finished short' % (d['short'], d['n']))
    if not o: o.append('all %d done, no trip' % d['n'])
    s.append('; '.join(o))
    return ' | '.join(s)
hdr = '| set | bracket | cone | runs | worst cone error bottom / mid / top | hours (end of run) | highest face temperature C | highest reading minus programmed peak / worst overshoot at the lower holds C | zone spread in climb mean / max C | outcome |\n|---|---|---|---|---|---|---|---|---|---|\n'
def table(kind, sets, wit='0', brackets=('nom', 'low', 'high', 'asrun'), cones=('04', '6', '10')):
    s = hdr
    for st in sets:
        for br in brackets:
            for cn in cones:
                rs = G.get((kind, st, br, cn, wit))
                if not rs: continue
                d = cell(rs); s += '| %s | %s | %s | %d | %s |\n' % (st, br, cn, d['n'], fmt(d))
    return s
with open(os.path.join(out, 'tables.md'), 'w') as f:
    for kind in ('clean', 'noise_fall', 'noise_const5'):
        f.write('## %s (witness off)\n\n' % kind + table(kind, ['L', 'W', 'Ln', 'Lk', 'B']) + '\n')
    f.write('## clean, witness on\n\n' + table('clean', ['L'], wit='1') + '\n')
    f.write('## one zone nominal\n\n' + table('onezone', ['L', 'Ln', 'B', 'Lz3'], brackets=('nom',)) + '\n')
    f.write('## noise_fall witness on\n\n' + table('noise_fall', ['L'], wit='1') + '\n')
# ---- Q4
qrows = []
for r in Q:
    k, st, br, pi, w, v = r['tag'].split('|')
    if k == 'fp':
        continue
    p = P[pi]; c = cone(r) or [None] * 3
    qrows.append(dict(bracket=br, knee_c=p['K'], final_rate_c_h=p['r'], peak_c=p['P'], hold_s=p['H'], var=v[1:], outcome=outcome(r), cone_b=c[0], cone_m=c[1], cone_t=c[2], hours=r.get('total_h'), peak_true_c=r.get('peak_true_any'), wzr=r.get('wzr', {}).get('reason', ''), trips=len(r.get('trip_list', []))))
with open(os.path.join(out, 'q4_schedules.csv'), 'w', newline='') as f:
    w = csv.DictWriter(f, list(qrows[0].keys())); w.writeheader()
    for r in qrows: w.writerow({k: rnd(v) for k, v in r.items()})
# ---- Q5 full power
fp = collections.defaultdict(list)
for r in Q:
    if r['tag'].startswith('fp|'): fp[r['tag'].split('|')[2]].append(r)
with open(os.path.join(out, 'q5_fullpower.md'), 'w') as f:
    f.write('| bracket | runs | h to 1000 C | h to 1100 | h to 1150 | rate at 1000 C C/min | at 1050 | at 1100 | at 1150 | duty at 1100 | highest reading after 40 h |\n|---|---|---|---|---|---|---|---|---|---|---|\n')
    for br in ('low', 'nom', 'asrun', 'high'):
        rs = fp[br]
        def rg(k, nd=2):
            v = [r[k] for r in rs if r.get(k) is not None]
            return ('%.*f to %.*f' % (nd, min(v), nd, max(v))) if v else '-'
        f.write('| %s | %d | %s | %s | %s | %s | %s | %s | %s | %s | %s |\n' % (br, len(rs), rg('t_1000_h'), rg('t_1100_h'), rg('t_1150_h'), rg('rate_1000_cpm'), rg('rate_1050_cpm'), rg('rate_1100_cpm'), rg('rate_1150_cpm'), rg('duty_1100'), rg('peak_read_any', 0)))
print('rows', len(rows), 'q4', len(qrows))
