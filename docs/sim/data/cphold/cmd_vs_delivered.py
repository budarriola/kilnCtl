"""Real hold of the owner's 3-zone kiln run of 2026-12-25: commanded duty (log column zN_duty) against the fraction of log rows with the relay on (zN_relay_on, ~10.5 s sampling, one sample per row),
over the whole hold and over the last 10 min. usage: cmd_vs_delivered.py readings.csv"""
import csv, sys
r = [x for x in csv.DictReader(open(sys.argv[1])) if x['at_phase'] == 'checkpoint']
for z, nm in ((2, 'bottom'), (1, 'mid'), (0, 'top')):
    d = [float(x['z%d_duty' % z]) for x in r]; o = [1.0 if x['z%d_relay_on' % z] == 'True' else 0.0 for x in r]
    n = len(r); k = int(600 / 10.6)
    print('%s: all %d rows commanded mean %.4f relay-on fraction %.4f (gap %+.4f); last 10 min commanded %.4f on %.4f (gap %+.4f)' % (nm, n, sum(d) / n, sum(o) / n, sum(o) / n - sum(d) / n, sum(d[-k:]) / k, sum(o[-k:]) / k, sum(o[-k:]) / k - sum(d[-k:]) / k))
