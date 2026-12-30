"""Compact tables for the study: python tab.py <outdir> small|full|owner tag1 tag2 ..."""
import sys, json, statistics as st
d, g, *tags = sys.argv[1:]
rows = {t: json.load(open(f'{d}/{g}_{t}.json')) for t in tags}
names = []
for r in rows[tags[0]]:
    if r['name'] not in names: names.append(r['name'])
print('preset'.ljust(22), *[t.rjust(12) for t in tags])
for n in names + ['ALL']:
    out = []
    for t in tags:
        rs = [r for r in rows[t] if n == 'ALL' or r['name'] == n]
        ab = sum(1 for r in rs if r['state'] == 6)
        ov = [r['over'] for r in rs if r['over'] is not None]
        hs = [r['hours'] for r in rs if r['state'] != 6]
        out.append(f"{ab}/{len(rs)} {st.median(ov):4.1f}/{max(ov):4.1f}" + (f" {st.mean(hs):4.1f}h" if hs and g != 'small' else ''))
    print(n.ljust(22), *[o.rjust(12 if g == 'small' else 20) for o in out])
