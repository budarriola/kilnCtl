#!/usr/bin/env python3
"""TIMELIMIT (2026-12-31): would a STALLEND bound of "what is left of a 36 h firing limit" (instead of the fixed 100 h) end a healthy firing that finishes inside 36 h?
Reads the study's own measured rows (results/healthy_rows.csv: rule_off_end_h = the end hour with the rule off, max_need_h_while_flat = the largest need the rule saw while its flat
window held, hours at the window's rate of heat work). The rule fires at a bucket when need > left, left = 36 h - the hour of that bucket (at least 3 h, the window), so a row with
max_need_h_while_flat > 36 - 3 = 33 h WOULD have been ended for sure, and one with a smaller figure may be. usage: stallend_limit_check.py [limit_h]"""
import csv, os, sys
L = float(sys.argv[1]) if len(sys.argv) > 1 else 36.0
here = os.path.dirname(os.path.abspath(__file__))
rows = list(csv.DictReader(open(os.path.join(here, '..', 'results', 'healthy_rows.csv'))))
bad = []
for r in rows:
    need = r['max_need_h_while_flat']
    end = r['rule_off_end_h']
    if need in ('', 'nan') or end == '' or float(end) >= L: continue
    if float(need) > L - 3.0: bad.append((r['row'], float(end), float(need), r['now_end_h']))
print('healthy rows: %d, finishing inside %.0f h with the rule off: %d' % (len(rows), L, sum(1 for r in rows if r['rule_off_end_h'] and float(r['rule_off_end_h']) < L)))
print('rows a "what is left of %.0f h" bound ends for sure although they finish inside the limit (need while flat > %.0f h):' % (L, L - 3.0))
for b in sorted(bad, key=lambda x: x[2]): print('  %-28s finishes at %6.1f h, need while flat %6.1f h, ended today at %s h' % b)
print('count:', len(bad))
sys.exit(1 if bad else 0)
