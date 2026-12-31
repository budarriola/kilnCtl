"""cmp.py base.csv new.csv [out.csv]: rows side by side (sag_run output): fault / finished short / ends, trip second, worst true cone. Prints counts and the rows that differ."""
import sys, csv
def load(f): return {r['tag']: r for r in csv.DictReader(open(f))}
def kind(r):
    if r['flt'] == '1': return 'fault'
    if r['fin'] == '1': return 'fin'
    return 'other:' + r['fin']
def worst(r):
    try: v = [float(x) for x in r['cone_true'].split('/')]; return max(v, key=abs)
    except Exception: return float('nan')
def trip(r):
    t = r['trip']; return int(t.split('@')[-1]) if '@' in t else ''
b, n = load(sys.argv[1]), load(sys.argv[2]); rows = []
for k in b:
    if k not in n: continue
    x, y = b[k], n[k]
    rows.append(dict(tag=k, base=kind(x), new=kind(y), base_trip=x['trip'], new_trip=y['trip'], base_end_h=x['end_h'], new_end_h=y['end_h'], base_cone=worst(x), new_cone=worst(y), same=(kind(x) == kind(y) and x['end_h'] == y['end_h'] and x['trip'] == y['trip'])))
nb = sum(r['base'] == 'fault' for r in rows); nn = sum(r['new'] == 'fault' for r in rows)
print('rows', len(rows), 'faults base', nb, 'new', nn, 'identical', sum(r['same'] for r in rows))
for r in rows:
    if not r['same']: print(r['tag'], r['base'], r['base_trip'], r['base_end_h'], '%+.2f' % r['base_cone'], '->', r['new'], r['new_trip'], r['new_end_h'], '%+.2f' % r['new_cone'])
if len(sys.argv) > 3:
    with open(sys.argv[3], 'w', newline='') as f: w = csv.DictWriter(f, list(rows[0])); w.writeheader(); w.writerows(rows)
