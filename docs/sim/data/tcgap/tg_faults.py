#!/usr/bin/env python3
"""TCGAP fault table: real faults that begin as a gap. usage: tg_faults.py today.csv variant.csv. Per fault kind and plant: end reason, time from injection to the end of the run (detection), true peak (max over zones, C) after injection, today versus variant."""
import sys, csv, collections
a = {r['key']: r for r in csv.DictReader(open(sys.argv[1]))}; b = {r['key']: r for r in csv.DictReader(open(sys.argv[2]))}
def desc(r):
    if not r or r['inj'] != '1': return 'no injection'
    dt = int(r['end_s']) - int(r['inj_t']); pk = max(float(x) for x in r['peak'].split('/'))
    why = r['detail'] if r['state'] in ('FAULT', 'FINSHORT') else r['state']
    return '%s %ds peak %.0f' % (why.replace(' (finished short, no trip)', '').replace('plateau end, guard 4 or 1', 'finshort')[:34], dt, pk)
print('| fault | plant cone | zone/phase | today | variant |'); print('|---|---|---|---|---|')
for k in sorted(a):
    r = a[k]
    if r['phase'] == 'none': continue
    print('| %s | %s %s | z%s %s | %s | %s |' % (r['dur'], r['plant'], r['cone'], r['zone'], r['phase'], desc(r), desc(b.get(k))))
