"""Write cool18_temps_5min.csv: the extended cool-down of the 2026-12-24 run at 5 min spacing (mean of the raw readings in each 5 min bin), elapsed seconds and the three
raw thermocouple readings only (bottom = ch1, mid = safety thermocouple, top = ch2; the top reading is 2.45 C low, see OWNERKILN_MODEL.md).
    python make_cool18_csv.py <readings.csv copy> <out csv>"""
import sys, os
import numpy as np
sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 'fit'))
from load import load
d = load(sys.argv[1]); t = d['t']
st = d['state']; run = st == 'running'; i1 = len(run) - np.argmax(run[::-1]) - 1; t_stop = t[i1 + 1]
with open(sys.argv[2], 'w', newline='') as f:
    f.write('elapsed_s,bottom_c,mid_c,top_c\n')
    for b in range(int(t_stop // 300), int(t[-1] // 300)):
        m = (t >= b * 300) & (t < (b + 1) * 300)
        v = [np.nanmean(d[k][m]) for k in ('ch1_temp_c', 'safety_tc_c', 'ch2_temp_c')]
        f.write('%d,%.2f,%.2f,%.2f\n' % (b * 300 + 150, *v))
print('t_stop', t_stop, 'last', t[-1])
