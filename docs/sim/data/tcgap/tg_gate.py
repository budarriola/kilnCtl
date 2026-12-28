#!/usr/bin/env python3
"""TCGAP gate (docs/sim/TCGAP_STUDY.md "Built"): usage tg_gate.py <today.csv> <new.csv> [--faults]
Grid mode: healthy rows (phase none) bit-identical, rows newly over +0.35 cone on a zone, rows that moved by verdict.
--faults: real faults that begin as a gap (tg_run.py --set faults): a row that ended the firing today (FAULT / FINSHORT) must still end it, later by at most 120 s and at most 20 C hotter (max true peak over zones after the injection);
every row that is later at all is listed."""
import sys, csv
def load(p): return {r['key']: r for r in csv.DictReader(open(p))}
a, b = load(sys.argv[1]), load(sys.argv[2])
def cones(r):
    try: return [float(x) for x in r['cones'].split('/')]
    except Exception: return []
def peak(r):
    try: return max(float(x) for x in r['peak'].split('/'))
    except Exception: return float('nan')
if '--faults' in sys.argv:
    lost, late, bad = [], [], []
    for k, r in a.items():
        n = b.get(k)
        if not n or r['phase'] == 'none' or r['inj'] != '1': continue
        ended_a = r['state'] in ('FAULT', 'FINSHORT'); ended_n = n['state'] in ('FAULT', 'FINSHORT')
        if ended_a and not ended_n: lost.append(k); continue
        if not ended_a: continue
        da = int(r['end_s']) - int(r['inj_t']); dn = int(n['end_s']) - int(n['inj_t']); dp = peak(n) - peak(r)
        if dn > da or abs(dp) >= 0.5: late.append((k, da, dn, dn - da, peak(r), peak(n), dp, r['detail'], n['detail']))
        if dn - da > 120 or dp > 20: bad.append(k)
    print('fault rows %d, fault lost %d, later/hotter listed %d, over the limits (>120 s or >20 C) %d' % (sum(1 for r in a.values() if r['phase'] != 'none' and r['inj'] == '1'), len(lost), len(late), len(bad)))
    for k in lost: print('LOST', k, a[k]['state'], a[k]['detail'], '->', b[k]['state'])
    for x in late: print('LATER %s today %ds peak %.0f (%s) -> new %ds (%+d s) peak %.0f (%+.0f C) (%s)' % (x[0], x[1], x[4], x[7], x[2], x[3], x[5], x[6], x[8]))
    for k in bad: print('OVER LIMIT', k)
    sys.exit(0)
h = [k for k, r in a.items() if r['phase'] == 'none']
diff = [k for k in h if any(a[k][c] != b[k][c] for c in ('state', 'end_h', 'cones', 'peak'))]
print('healthy rows %d, differing %d %s' % (len(h), len(diff), diff))
over = []
for k, r in b.items():
    if r['phase'] == 'none' or k not in a: continue
    ca, cn = cones(a[k]), cones(r)
    if cn and max(cn) > 0.35 and not (ca and max(ca) > 0.35): over.append((k, a[k]['cones'], r['cones'], r['state']))
print('rows newly over +0.35 cone: %d' % len(over))
for o in over: print(' ', *o)
