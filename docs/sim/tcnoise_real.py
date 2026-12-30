"""TCNOISE: characterise the top thermocouple's relay-correlated steps in the real log copy (data/tcnoise/readings_cols.csv, written by tcnoise_extract.py). Prints the tables of the study."""
import csv, os, statistics as st, collections
HERE = os.path.dirname(os.path.abspath(__file__))
R = list(csv.DictReader(open(os.path.join(HERE, 'data', 'tcnoise', 'readings_cols.csv'))))
ts = [r['time_iso'] for r in R]
def col(z, k): return [float(r['z%d_%s' % (z, k)]) if r['z%d_%s' % (z, k)] != '' else None for r in R]
T = [col(z, 'temp_c') for z in range(3)]; A = [col(z, 'zone_amps') for z in range(3)]
ON = [[(a or 0) > 5 for a in A[z]] for z in range(3)]
print('rows', len(R), ts[0], '->', ts[-1])
print('\n1. step of the reading at an own relay edge (sample after minus sample before), by temperature of the sample before; mean / largest / sd, n')
for z in range(3):
    print(' zone', z, '(0 top, 1 middle, 2 bottom)')
    for lo, hi in [(0, 600), (600, 846), (846, 940), (940, 2000)]:
        for want, nm in ((False, 'opens '), (True, 'closes')):
            xs = [T[z][i] - T[z][i-1] for i in range(1, len(R)) if T[z][i] is not None and T[z][i-1] is not None and ON[z][i] != ON[z][i-1] and ON[z][i] == want and lo <= T[z][i-1] < hi]
            if xs: print('   %4d-%4d C relay %s n %3d mean %+6.2f largest %+6.2f sd %5.2f' % (lo, hi, nm, len(xs), st.mean(xs), max(xs, key=abs), st.pstdev(xs)))
print('\n2. top zone off runs above 930 C (value in the off sample minus the last on sample, then the next samples)')
i = 0; offs = []
while i < len(R):
    if T[0][i] and not ON[0][i] and T[0][i] > 930 and ON[0][i-1]:
        j = i
        while j < len(R) and not ON[0][j]: j += 1
        offs.append((i, j - i)); i = j
    else: i += 1
d1 = [T[0][i] - T[0][i-1] for i, l in offs if l == 1]
print(' off runs', len(offs), 'lengths', dict(collections.Counter(l for _, l in offs)), '| one-sample runs: mean %.1f sd %.1f min %.1f max %.1f' % (st.mean(d1), st.pstdev(d1), min(d1), max(d1)))
import numpy as np  # noqa: E402  (only for the regression)
x = np.array([T[0][i-1] for i, l in offs if l == 1]); y = np.array(d1)
print(' off step against temperature: slope %.3f C/C over %.0f..%.0f C (no dependence inside this range), against time %.3f C/min' % (np.polyfit(x, y, 1)[0], x.min(), x.max(), np.polyfit(np.array([k for k, (i, l) in enumerate(offs) if l == 1]), y, 1)[0]))
prof = collections.defaultdict(list)
for i, l in offs:
    if l == 1 and i + 5 < len(R):
        for k in range(1, 5): prof[k].append(T[0][i+k] - T[0][i-1])
print(' samples after the off sample (10 s apart), reading minus the last on reading: median', [round(st.median(prof[k]), 1) for k in range(1, 5)], 'mean', [round(st.mean(prof[k]), 1) for k in range(1, 5)])
print('\n3. on-level of the top reading against the middle one (on samples with 4 earlier on samples), mean of top minus middle')
for lo, hi in [('05:00', '06:00'), ('06:00', '06:29'), ('06:29', '06:50'), ('06:50', '07:30')]:
    ii = [i for i in range(5, len(R)) if ts[i][:10] == '2026-12-26' and lo <= ts[i][11:16] < hi and all(ON[0][i-k] for k in range(5))]
    print('  %s-%s n %d top-middle %+.2f' % (lo, hi, len(ii), st.mean(T[0][i] - T[1][i] for i in ii)))
print('\n4. duty of the zone (the PID output the executor logs) from 06:30Z: sd / peak-to-peak / mean, relay edges per hour, reading minus its rolling median (9 samples): sd / min / max')
ii = [i for i in range(len(R)) if ts[i] >= '2026-12-26T06:30:00Z']
for z in range(3):
    du = [float(R[i]['z%d_duty' % z]) for i in ii]
    e = sum(1 for k in range(1, len(ii)) if ON[z][ii[k]] != ON[z][ii[k]-1]) / ((ii[-1] - ii[0]) * 10.6 / 3600)
    dv = []
    for i in ii:
        w = sorted(T[z][i-4:i+5]); dv.append(T[z][i] - w[4])
    print('  zone %d duty sd %.3f p2p %.3f mean %.3f | edges/h %.0f | reading dev sd %.2f min %.1f max %.1f' % (z, st.pstdev(du), max(du) - min(du), st.mean(du), e, st.pstdev(dv), min(dv), max(dv)))
print('\n5. largest 10 s reading change anywhere in the log, by zone (healthy zones; the top zone before 06:29Z)')
for z in range(3):
    xs = [(abs(T[z][i] - T[z][i-1]), ts[i]) for i in range(1, len(R)) if T[z][i] is not None and T[z][i-1] is not None and (z > 0 or ts[i] < '2026-12-26T06:29:00Z')]
    print('  zone %d %.2f C at %s' % (z, *max(xs)))
