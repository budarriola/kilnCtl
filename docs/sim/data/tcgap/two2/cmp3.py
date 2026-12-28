import csv, sys, collections
def load(f): return {r['key']: r for r in csv.DictReader(open(f))}
def cones(r):
    try: return [float(x) for x in r['cones'].split('/')]
    except Exception: return None
def delay(r):
    try: return int(r['end_s']) - int(r['inj_t'])
    except Exception: return None
S = sys.argv[1]; NEWSUF = sys.argv[2] if len(sys.argv) > 2 and not sys.argv[2].startswith('-') else 'new'
d, n = load('res/%s_dev.csv' % S), load('res/%s_%s.csv' % (S, NEWSUF))
ks = [k for k in d if k in n]
cnt = lambda X: collections.Counter(x['state'] for x in X)
print(S, 'rows', len(ks), 'dev', dict(cnt([d[k] for k in ks])), 'new', dict(cnt([n[k] for k in ks])))
def over(X, lim=0.35):
    c = 0
    for r in X:
        cs = cones(r)
        if cs and r['state'] in ('FINISHED', 'FINSHORT') and max(cs) > lim: c += 1
    return c
def low1(X):
    c = 0
    for r in X:
        cs = cones(r)
        if cs and r['state'] in ('FINISHED', 'FINSHORT') and max(cs) < -1.0: c += 1
    return c
print(' over +0.35: dev', over([d[k] for k in ks]), 'new', over([n[k] for k in ks]), '| all zones > 1 cone low: dev', low1([d[k] for k in ks]), 'new', low1([n[k] for k in ks]))
same = sum(1 for k in ks if d[k]['state'] == n[k]['state'] and d[k]['cones'] == n[k]['cones'] and d[k]['end_s'] == n[k]['end_s'])
print(' bit-identical (state, end s, cones):', same)
fx = [k for k in ks if d[k]['state'] == 'FAULT' and n[k]['state'] != 'FAULT']
rg = [k for k in ks if d[k]['state'] != 'FAULT' and n[k]['state'] == 'FAULT']
print(' dev fault -> new not:', len(fx), '| new fault, dev not:', len(rg))
for k in rg: print('   REGRESS', k, d[k]['state'], '->', n[k]['state'], n[k].get('detail'))
both = [k for k in ks if d[k]['state'] == 'FAULT' and n[k]['state'] == 'FAULT']
late = [(k, delay(d[k]), delay(n[k])) for k in both if delay(d[k]) is not None and delay(n[k]) is not None and delay(n[k]) > delay(d[k]) + 1]
print(' both fault:', len(both), 'new later than dev:', len(late))
for k, a, b in late[:40]: print('   LATE', k, 'dev +%ds new +%ds' % (a, b))
if '-v' in sys.argv:
    for k in ks: print('%-46s dev %-10s %-22s new %-10s %-22s' % (k, d[k]['state'], d[k]['cones'], n[k]['state'], n[k]['cones']))
