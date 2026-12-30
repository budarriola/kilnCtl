"""Extract the checkpoint hold of the owner's 3-zone kiln run of 2026-12-25 (readings.csv, read only) onto a uniform 10 s grid
(linear interpolation of the ~10.5 s log rows). usage: make_hold_csv.py readings.csv out.csv. Sim zone order bottom = log z2, mid = z1, top = z0."""
import csv, sys
from datetime import datetime
def T(s): return datetime.strptime(s, '%Y-%m-%dT%H:%M:%SZ').timestamp()
r = list(csv.DictReader(open(sys.argv[1])))
h = [x for x in r if x['at_phase'] == 'checkpoint']
t0 = T(h[0]['time_iso'])
ts = [float(x['elapsed_s']) for x in h]
ts = [t - ts[0] for t in ts]
cols = ['z2_duty', 'z1_duty', 'z0_duty', 'z2_temp_c', 'z1_temp_c', 'z0_temp_c', 'z2_setpoint_c', 'z1_setpoint_c', 'z0_setpoint_c']
V = {c: [float(x[c]) for x in h] for c in cols}
out = open(sys.argv[2], 'w')
out.write('t_s,u_bottom,u_mid,u_top,temp_bottom,temp_mid,temp_top,sp_bottom,sp_mid,sp_top\n')
j = 0; t = 0.0
while t <= ts[-1]:
    while j + 2 < len(ts) and ts[j + 1] < t: j += 1
    a = (t - ts[j]) / (ts[j + 1] - ts[j])
    out.write('%d,' % t + ','.join('%.4f' % (V[c][j] * (1 - a) + V[c][j + 1] * a) for c in cols) + '\n')
    t += 10.0
print(len(h), 'rows', ts[-1], 's')
