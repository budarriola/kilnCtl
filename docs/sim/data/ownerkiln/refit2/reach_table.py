"""Full-duty reach table of the four brackets: python reach_table.py [final_params2.json] > reach_table.txt  (PYTHONPATH = ../fit and this folder).
All relays on from cold at 240 V, I(T) = i0 - slope x T, 60 s steps, 60 h. Hours to a level are for the hottest-zone-minimum reading. Rates are the mean climb rate over the band."""
import json, sys
import numpy as np
import reach2
p = json.load(open(sys.argv[1] if len(sys.argv) > 1 else 'final_params2.json'))
LV = (600, 800, 948, 1000, 1100, 1150, 1200, 1250, 1300)
print('bracket | reach after 60 h bottom/mid/top C | hours to ' + ' / '.join(str(x) for x in LV) + ' C | mean rate C/min 948-1000, 1000-1100, 1100-1150, 1150-1200 | slowest 10 h of the climb after 1100 C: rate at the end')
for nm in ('low', 'nom', 'high', 'asrun'):
    b = p['brackets'][nm]
    t, out = reach2.full_power(b.get('names', p['names']), b.get('values', p['values']), b.get('pins'), hours=60)
    mn = out.min(axis=0)
    h = []
    for lv in LV:
        i = np.argmax(mn >= lv); h.append('%.1f' % (t[i] / 3600) if mn[i] >= lv else 'never')
    def rate(lo, hi):
        a, c = np.argmax(mn >= lo), np.argmax(mn >= hi)
        return '%.2f' % ((hi - lo) / ((t[c] - t[a]) / 60.0)) if mn[a] >= lo and mn[c] >= hi and c > a else '-'
    k = len(t) - 1; k0 = k - 60  # last hour
    end = (out[:, k] - out[:, k0]).mean() / 60.0
    print('%s | %s | %s | %s | last-hour rate %.3f C/min' % (nm, ' / '.join('%.0f' % x for x in out[:, -1]), ' / '.join(h), ', '.join(rate(a, c) for a, c in ((948, 1000), (1000, 1100), (1100, 1150), (1150, 1200))), end))
