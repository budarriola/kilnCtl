#!/usr/bin/env python3
"""res/*.json (runner output) -> the committed CSV tables. usage: stallend_csv.py <res dir> <out dir>
before_<set>: the tip rule (duty 0.95, limit 270 h, need 0 never); obs_<set>: the rule-off observation run (the baseline); now_<set>: the final rule (duty 0.90, limit 100 h, need 0 ends)."""
import json, os, sys
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from stallend_replay import CANDS, first
res, out = sys.argv[1], sys.argv[2]
def load(n): return {x['tag']: x for x in json.load(open(f'{res}/{n}.json'))}
def cell(x): return [str(x.get('end_h', '')), str(x.get('finished', '')), str(x.get('faulted', '')), str(x.get('wzr', '')), '/'.join(x.get('cone') or [])]
def flat_max(d, D=0.90):
    m = None
    for t, n, pk, lastd, mind, rise, gap, need, kn, inst0, frac in d['obs']:
        if n >= 19 and kn and mind >= D and rise < 2.0 and gap > 15.0 and (m is None or need > m): m = need
    return m
H = 'row,{0}_end_h,{0}_finished,{0}_faulted,{0}_wzr,{0}_cone'
for s in ('healthy', 'dead', 'weak', 'h1', 'sweep'):
    O, N = load(f'obs_{s}'), load(f'now_{s}')
    B = load(f'before_{s}') if os.path.exists(f'{res}/before_{s}.json') else O
    with open(f'{out}/{s}_rows.csv', 'w') as f:
        f.write(','.join(['row'] + [c for p in ('rule_off', 'tip', 'now') for c in H.format(p).split(',')[1:]] + ['max_need_h_while_flat']) + '\n')
        for t in N:
            fm = flat_max(O[t])
            f.write(','.join([t.replace(',', ';')] + cell(O[t]) + cell(B[t]) + cell(N[t]) + ['' if fm is None else ('%.1f' % fm if fm < 99999 else 'never')]) + '\n')
    with open(f'{out}/{s}_replay.csv', 'w') as f:
        f.write('row,rule_off_end_h,' + ','.join(CANDS) + '\n')
        for t in N:
            r = [first(O[t]['obs'], c) for c in CANDS.values()]
            f.write(','.join([t.replace(',', ';'), str(O[t].get('end_h'))] + ['' if v is None else '%.3f' % v for v in r]) + '\n')
print('ok')
