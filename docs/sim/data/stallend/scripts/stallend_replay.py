#!/usr/bin/env python3
"""Replay the observation traces (rule off) for each candidate rule: the first bucket close at which the rule would end the firing. Exact up to that moment.
usage: stallend_replay.py <res.json> [...]   prints per-row first-fire hours for: OLD (tip: duty .95, limit 270 h, need 0 never), NEW(D, L) (need 0 ends too), ALT (peak ramp, last bucket duty >= D, every zone at its goal)"""
import sys, json
INF = 99999.0
def first(obs, f):
    for o in obs:
        if f(*o): return o[0]
    return None
def old(t, n, pk, lastd, mind, rise, gap, need, kn, inst0, frac): return n >= 19 and kn and mind >= 0.95 and rise < 2.0 and gap > 15.0 and need > 270.0
def new(D, L): return lambda t, n, pk, lastd, mind, rise, gap, need, kn, inst0, frac: n >= 19 and kn and mind >= D and rise < 2.0 and gap > 15.0 and (need > L or need == 0.0)
def alt(D, g): return lambda t, n, pk, lastd, mind, rise, gap, need, kn, inst0, frac: pk == 1 and lastd >= D and inst0 == 1 and gap > g
CANDS = {'old': old, 'new90_100': new(0.90, 100.0), 'new95_100': new(0.95, 100.0), 'new90_270': new(0.90, 270.0), 'alt90_gap0': alt(0.90, -1e9), 'alt90_gap15': alt(0.90, 15.0)}
if __name__ == '__main__':
    for p in sys.argv[1:]:
        for d in json.load(open(p)):
            o = d['obs']
            f = {k: first(o, c) for k, c in CANDS.items()}
            print(d['tag'], 'end', d.get('end_h'), 'fin', d.get('finished'), 'flt', d.get('faulted'), d.get('cone'), ' '.join('%s=%s' % (k, ('%.2f' % v) if v is not None else '-') for k, v in f.items()))
