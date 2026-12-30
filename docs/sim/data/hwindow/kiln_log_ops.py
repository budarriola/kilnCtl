"""Relay operations per hour per zone from the live autotune log (read only).
usage: python kiln_log_ops.py <kiln_run_dir> [out.txt]
Source 1: poll.jsonl status.relay_cycles (cumulative contact cycles, the firmware's own counter).
Source 2: readings.csv zN_relay_on / zN_duty sampled every ~10.6 s: on-fraction and the lengths of
runs of consecutive on samples (a coarse lower bound on pulse length: a 10 s pulse is one sample)."""
import json, sys, csv, collections
d = sys.argv[1]
rows = []
for l in open(d + '/poll.jsonl'):
    try:
        j = json.loads(l)
        rc = j['status']['relay_cycles']; rows.append((j['t'], rc[:4], j.get('exec', {}), j.get('autotune', {})))
    except Exception:
        pass
t0, c0 = rows[0][0], rows[0][1]
print('polls', len(rows), 'span h %.3f' % ((rows[-1][0] - t0) / 3600))
# the run started 18:02:21Z; find first poll where any cycle count moved
run_i = next((i for i in range(1, len(rows)) if rows[i][1] != rows[0][1]), 0)
tr, cr = rows[run_i - 1][0], rows[run_i - 1][1]
tl, cl = rows[-1][0], rows[-1][1]
hrs = (tl - tr) / 3600
print('window since first cycle change: %.3f h' % hrs)
for z in range(4):
    dc = cl[z] - cr[z]
    print('relay %d: cycles %d -> %d, +%d in %.3f h = %.1f per hour' % (z, cr[z], cl[z], dc, hrs, dc / hrs if hrs > 0 else 0))
# 10 min buckets
print('per 10 min cycle increments (zones 0..2):')
b = collections.OrderedDict()
for t, c, _, _ in rows:
    k = int((t - tr) // 600)
    if k < 0: continue
    b.setdefault(k, []).append(c)
prev = None
for k, v in b.items():
    last = v[-1]
    if prev is not None: print(k * 10, 'min', [last[z] - prev[z] for z in range(3)])
    prev = last
# readings.csv on-run lengths (NOTE: the logger writes readings_N.csv after a restart with a changed CSV header; this reads readings.csv only)
rd = list(csv.DictReader(open(d + '/readings.csv')))
print('readings rows', len(rd))
for z in range(3):
    on = [r['z%d_relay_on' % z] == 'True' for r in rd if r.get('z%d_relay_on' % z) not in (None, '')]
    runs = []; n = 0
    for x in on:
        if x: n += 1
        elif n: runs.append(n); n = 0
    if n: runs.append(n)
    dist = collections.Counter(min(r, 12) for r in runs)
    print('zone %d: samples %d on-fraction %.3f runs %d  run-length histogram (samples of ~10.6 s, 12 = 12 or more): %s' % (z, len(on), sum(on) / max(1, len(on)), len(runs), dict(sorted(dist.items()))))
