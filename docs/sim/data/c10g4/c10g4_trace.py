#!/usr/bin/env python3
"""Last hour before a fault, per zone, from a sim_realexec run: usage c10g4_trace.py <stdout file of the run with RX_G4DBG=t0,t1 (and C10G4_DBG=1 if patched)> <RX_TRACE csv> [step_s=600] [hours_back=1.0]
Prints markdown tables: the shared setpoint, per zone reading, own commanded setpoint, duty, current, lag (ramp lock) mask, g4 relief flag and clock, 10 minute climb of the 5 minute bucket means (the plateau shape's own measure)."""
import sys, csv, re
out, tr = sys.argv[1], sys.argv[2]; step = int(sys.argv[3]) if len(sys.argv) > 3 else 600; back = float(sys.argv[4]) if len(sys.argv) > 4 else 1.0
rows = list(csv.DictReader(open(tr))); T = {int(float(r['t'])): r for r in rows}; tend = max(T)
dbg = {}
for l in open(out, errors='replace'):
    m = re.match(r"G4DBG t=(\d+) z(\d) meas (\S+) sp (\S+) err (\S+) act (\S+) settled (\d) inband (\d) elapsed (\d+) relief (\d) prev_rail (\d) cool_el (\d+) since (\d+) judged (\d) cur (\d) duty (\S+) ct (\S+) lagmask (\d+) dwell (\d) lead_bo (\S+)", l)
    if m: dbg[(int(m.group(1)), int(m.group(2)))] = m.groups()
ts = sorted(T)
def bucket_means(z, t):  # nine 5 minute means ending at t
    res = []
    for b in range(9, 0, -1):
        a, e = t - b * 300, t - (b - 1) * 300
        v = [float(T[x]['m%d' % z]) for x in ts if a < x <= e]
        res.append(sum(v) / len(v) if v else float('nan'))
    return res
def climbs(z, t):
    m = bucket_means(z, t)
    return [m[8 - 2 * (3 - k)] - m[6 - 2 * (3 - k)] for k in range(4)]
print("| t (h) | sp | zone | reading C | own sp | duty | A | lag mask | g4 relief | g4 clock s | climbs per 10 min (30-40, 20-30, 10-20, 0-10 min ago) |")
print("|---|---|---|---|---|---|---|---|---|---|---|")
t = tend - int(back * 3600)
t -= t % 10
for tt in list(range(t, tend, step)) + [tend - tend % 10]:
    if tt not in T: continue
    r = T[tt]
    for z in range(3):
        d = dbg.get((tt, z))
        c = climbs(z, tt)
        print("| %.3f | %s | %d | %s | %s | %s | %s | %s | %s | %s | %s |" % (tt / 3600.0, r['sp'], z, r['m%d' % z], d[3] if d else '', r['d%d' % z], r['ct%d' % z], d[17] if d else r['lock'], d[9] if d else '', d[8] if d else '', ' '.join('%+.2f' % x for x in c)))
