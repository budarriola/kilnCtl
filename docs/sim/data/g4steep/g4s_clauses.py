#!/usr/bin/env python3
"""G4WORN-STEEP: per trace + trip second, the plateau numbers per zone (5 min means, 10 min climbs k=0..3) and the worn-kiln clause bounds. usage: g4s_clauses.py r.csv tracedir"""
import sys, csv, os
rows = list(csv.DictReader(open(sys.argv[1]))); td = sys.argv[2]
def clim(R, T, z):
    b = []
    for i in range(9):
        a, e = T - 300 * (9 - i), T - 300 * (8 - i)
        v = [float(x['m%d' % z]) for x in R if a <= int(x['t']) < e]; b.append(sum(v) / len(v))
    return [b[8 - 2 * (3 - k)] - b[6 - 2 * (3 - k)] for k in range(4)]
for x in rows:
    if x['guard'] != 'guard 4': continue
    R = list(csv.DictReader(open(os.path.join(td, x['tag'] + '.csv')))); T = int(x['trip_s'])
    C = [clim(R, T, z) for z in range(3)]
    print(x['tag'], 'trip', T, 'zone', x['trip_zone'], x['cone_err'])
    for z in range(3):
        pe = [q for q in range(3) if q != z]
        pm3 = sum(C[q][3] for q in pe) / 2; best = max(C[q][3] for q in pe)
        c = C[z]; w = [v for v in R if T - 600 <= int(v['t']) <= T]
        d = sum(float(v['d%d' % z]) for v in w) / len(w)
        print('  z%d duty %.2f climbs %s worse %.2f better_than_best %.2f floor_ok %s own2<=1.25 %s' % (z, d, [round(v, 1) for v in c], c[3] - pm3, c[3] - best, c[3] >= -5, c[2] <= 1.25))
