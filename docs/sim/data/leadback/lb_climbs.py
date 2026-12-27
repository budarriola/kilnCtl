#!/usr/bin/env python3
"""lb_climbs.py <trace csv> <end h> : the four 10 minute climbs (C per 10 min, 5 minute means, index 3 = last) of each zone's reading ending at <end h>, as the plateau shape test sees them (profile_executor_plateau.h), and the peers' mean for the top zone."""
import csv, sys
R = list(csv.DictReader(open(sys.argv[1]))); te = float(sys.argv[2]) * 3600
def mean(z, a, b):
    v = [float(r['m%d' % z]) for r in R if a <= float(r['t']) < b]
    return sum(v) / len(v) if v else float('nan')
cl = {}
for z in range(3):
    c = []
    for k in (3, 2, 1, 0):  # k=3 last window
        e = te - 600 * (3 - k); c.append(mean(z, e - 300, e) - mean(z, e - 900, e - 600))
    cl[z] = c
    print('zone %d climbs [oldest..last]: %s' % (z, ' '.join('%+.2f' % x for x in c)))
for z in range(3):
    pe = [sum(cl[p][k] for p in range(3) if p != z) / 2 for k in range(4)]
    print('zone %d own - peers mean: %s' % (z, ' '.join('%+.2f' % (cl[z][k] - pe[k]) for k in range(4))))
