#!/usr/bin/env python3
"""LOGTUNE2 Q4 extra: reachable-target plans (final ramp 60 C/h to P below the kiln's reach, long hold). usage: python q4b_table.py q4b.json q4b_profs.json"""
import json, sys, collections
import numpy as np
R = json.load(open(sys.argv[1])); P = json.load(open(sys.argv[2]))
g = collections.defaultdict(list)
for r in R:
    _, st, br, pi, w, v = r['tag'].split('|'); g[(br, pi)].append(r)
print('| bracket | peak C | hold h | worst cone error bottom / mid / top | hours | highest reading C | outcomes |\n|---|---|---|---|---|---|---|')
for br in ('nom', 'high', 'low', 'asrun'):
    for pi, p in P.items():
        rs = g[(br, pi)]; ok = [r for r in rs if r.get('cone')]
        if not ok: print('| %s | %g | %.1f | - | - | - | %s |' % (br, p['P'], p['H'] / 3600, 'no result')); continue
        c = np.array([r['cone'] for r in ok]); w = c[np.abs(c).argmax(0), [0, 1, 2]]
        oc = sorted(set(('FAULT' if r.get('faulted') else ('done' if r.get('finished') else 'unfinished')) for r in rs))
        print('| %s | %g | %.1f | %+.2f / %+.2f / %+.2f | %.1f to %.1f | %.0f | %s |' % (br, p['P'], p['H'] / 3600, w[0], w[1], w[2], min(r['total_h'] for r in ok), max(r['total_h'] for r in ok), max(r['peak_read_any'] for r in ok), ', '.join(oc)))
