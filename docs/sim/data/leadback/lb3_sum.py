#!/usr/bin/env python3
"""lb3_sum.py <rows dir> <suffix base> <suffix new> : per set, the row classes (lb_tab.cls) of base and new side by side."""
import sys, os, collections, importlib.util
spec = importlib.util.spec_from_file_location('t', __file__.replace('lb3_sum', 'lb_tab')); t = importlib.util.module_from_spec(spec); spec.loader.exec_module(t)
d, sb, sn = sys.argv[1:4]
CL = ['ok', 'ok_short', 'under', 'under_short', 'over', 'fault', 'fault_g3', 'unfinished']
print('| set | rows | variant | ' + ' | '.join(CL) + ' |'); print('|' + '---|' * (3 + len(CL)))
for s in ('width', 'seed1', 'slipz', 'fault', 'new', 'nosensor'):
    for lab, suf in (('today', sb), ('now', sn)):
        f = os.path.join(d, '%s_%s.csv' % (s, suf))
        if not os.path.exists(f): continue
        rows = t.load(f); c = collections.Counter(t.cls(r) for r in rows)
        print('| %s | %d | %s | ' % (s, len(rows), lab) + ' | '.join(str(c.get(k, 0)) for k in CL) + ' |')
