#!/usr/bin/env python3
"""usage: g4s_cmp.py base.csv new.csv : rows whose end state / guard / trip second / cone error differ (cone figures: worst zone, '+0.35 over' flagged)"""
import sys, csv
a = {x['tag']: x for x in csv.DictReader(open(sys.argv[1]))}; b = {x['tag']: x for x in csv.DictReader(open(sys.argv[2]))}
def mx(s):
    try: return max(float(v) for v in s.split('/') if v not in ('-inf',))
    except Exception: return 0.0
n = 0
for t, x in a.items():
    y = b.get(t)
    if y is None: continue
    same = x['state'] == y['state'] and x['guard'] == y['guard'] and abs((int(x['trip_s'] or 0)) - int(y['trip_s'] or 0)) <= 60 and abs(float(x['hours'] or 0) - float(y['hours'] or 0)) < 0.05
    over = mx(y['cone_err']) > 0.35 and mx(y['cone_err']) > mx(x['cone_err']) + 0.05
    if not same or over:
        n += 1; print('%-52s %-6s %-8s %6s h -> %-6s %-8s %6s h %s%s' % (t, x['state'], x['guard'], x['hours'], y['state'], y['guard'], y['hours'], y['cone_err'], '  OVER' if over else ''))
print(n, 'differ of', len(a))
