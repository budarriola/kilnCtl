"""G1NOCT: compare option CSVs (14 changed rows, scratch build, env switch) with the base (dev tip) CSV.
usage: g1noct_opts.py base.csv name=opt.csv ...   (also pass before14.csv as name=... to list the pre-change build)"""
import csv, re, sys
def load(p): return {(r['v'], r['ctot'], r['top'], r['T_stated']): r for r in csv.DictReader(open(p))}
def nums(s): return [float(x) for x in re.findall(r'[+-]\d+\.\d+', s or '')]
ARMS = ('c6h0', 'c6h10', 'c10h0', 'c10h10')
def g1(r): return sum(1 for a in ARMS if 'G1' in (r.get(a + '_trips') or ''))
def trips_n(r): return sum(1 for a in ARMS if (r.get(a + '_trips') or '0') not in ('', '0'))
base = load(sys.argv[1])
print("%-8s %6s %6s %8s %8s %8s %s" % ("option", "G1arms", "trips", "maxcone", "n>0.35", "dmax", "rows with trips / cone change > 0.1 vs base"))
for a in sys.argv[1:]:
    name, p = a.split('=') if '=' in a else ('base', a)
    T = load(p); mx = 0.0; n35 = 0; dmax = 0.0; ch = []
    for k, r in T.items():
        if r.get('start') != 'accepted': continue
        for arm in ('c6h10', 'c10h10', 'c6h0', 'c10h0'):
            v = nums(r.get(arm + '_cone')); b = nums(base[k].get(arm + '_cone')) if k in base else []
            if v: mx = max(mx, max(abs(x) for x in v)); n35 += any(abs(x) > 0.35 for x in v)
            for x, y in zip(v, b):
                if abs(x - y) > dmax: dmax = abs(x - y)
                if abs(x - y) > 0.1: ch.append((k, arm))
    tr = [k for k, r in T.items() if trips_n(r)]
    print("%-8s %6d %6d %8.2f %8d %8.2f trips@%s changed@%s" % (name, sum(g1(r) for r in T.values()), sum(trips_n(r) for r in T.values()), mx, n35, dmax, tr, sorted(set(ch))))
