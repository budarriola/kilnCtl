"""Copy only the columns the TCNOISE study needs from the (read only) real log into data/tcnoise/readings_cols.csv. usage: tcnoise_extract.py <path to readings.csv>"""
import csv, sys, os
rows = list(csv.DictReader(open(sys.argv[1], newline='')))
cols = ['time_iso', 'elapsed_s'] + ['z%d_%s' % (i, k) for i in range(3) for k in ('temp_c', 'setpoint_c', 'duty', 'relay_on', 'zone_amps')] + ['safety_tc_c', 'run_state', 'at_state', 'at_phase']
out = os.path.join(os.path.dirname(os.path.abspath(__file__)), 'data', 'tcnoise', 'readings_cols.csv')
w = csv.writer(open(out, 'w', newline=''))
w.writerow(cols)
for r in rows:
    if r['z0_temp_c'] != '': w.writerow([r[c] for c in cols])
print('rows', len(rows), 'last', rows[-1]['time_iso'], rows[-1]['at_phase'])
