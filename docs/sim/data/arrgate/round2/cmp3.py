import csv, sys, os, glob
D = sys.argv[1]; names = sys.argv[2].split(',')  # e.g. dev,b3,proto,final
sets = ['core2', 'events', 'rev']
def load(v):
    d = {}
    for s in sets:
        f = os.path.join(D, '%s_%s.csv' % (v, s))
        if os.path.exists(f):
            for r in csv.DictReader(open(f)): d[(r['plant'], r['cone'], int(r['hold']), r['pwr'], r['event'])] = r
    return d
V = {v: load(v) for v in names}
def st(r):
    if r['refused']: return 'REF'
    if r['flt'] == '1': return 'FAULT'
    if r['fin'] == '1': return 'ok'
    return 'UNFIN'
def cones(r):
    try: c = [float(r['cone_' + k]) for k in 'bmt']
    except: return None
    nz = int(r['zones'])
    if nz == 1: c = c[:1]
    if r['event'].startswith('lostTC'):  # dead zone's own score is meaningless: drop it (3 zones: top, one zone: the only one)
        c = c[:2] if nz == 3 else []
    return c
keys = sorted(set.intersection(*[set(V[v]) for v in names]))
print('rows in all variants:', len(keys))
for v in names:
    ov = un = ro = ru = flt = unf = 0
    for k in keys:
        r = V[v][k]; s = st(r)
        if s == 'FAULT': flt += 1
        if s == 'UNFIN': unf += 1
        c = cones(r)
        if s == 'ok' and c:
            o = sum(1 for x in c if x > 0.35); u = sum(1 for x in c if x < -0.35)
            ov += o; un += u; ro += 1 if o else 0; ru += 1 if u else 0
    print('%-6s zones over +0.35 %3d (rows %3d)  under -0.35 %3d (rows %3d)  faults %d  unfinished %d' % (v, ov, ro, un, ru, flt, unf))
# new faults vs the first variant
b = names[0]
for v in names[1:]:
    nf = [k for k in keys if st(V[b][k]) == 'ok' and st(V[v][k]) != 'ok']
    print('finished on %s but not on %s: %s' % (b, v, nf))
def same(k):
    return len({tuple(V[v][k][c] for c in ('end_h', 'fin', 'flt', 'cone_b', 'cone_m', 'cone_t')) for v in names}) == 1
ch = [k for k in keys if not same(k)]
print('rows that changed between any two variants:', len(ch))
out = os.path.join(D, 'changed_rows.csv')
with open(out, 'w', newline='') as f:
    w = csv.writer(f); w.writerow(['plant', 'cone', 'hold', 'pwr', 'event'] + sum([[v + '_end_h', v + '_state', v + '_cones'] for v in names], []))
    for k in ch:
        row = list(k)
        for v in names:
            r = V[v][k]; row += [r['end_h'], st(r), '/'.join(r['cone_' + x] for x in 'bmt')]
        w.writerow(row)
print('written', out)
