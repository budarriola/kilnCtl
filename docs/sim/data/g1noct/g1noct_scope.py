"""G1NOCT: firing guard trips per row, before vs after. usage: g1noct_scope.py before.csv after.csv
Reports rows where the firing trip text (c*_trips columns) differs, and totals by guard."""
import csv, re, sys
def load(p): return {(r['v'], r['ctot'], r['top'], r['T_stated']): r for r in csv.DictReader(open(p))}
B, A = load(sys.argv[1]), load(sys.argv[2])
def trips(r):
    out = {}
    for c in r:
        if c.endswith('_trips') and re.match(r'c\w+h\d+_trips$', c) and r[c] not in ('', '0'): out[c[:-6]] = r[c]
    return out
nb = na = 0
print("rows", len(A), "accepted", sum(r['start'] == 'accepted' for r in A.values()))
for k in A:
    tb, ta = trips(B[k]), trips(A[k])
    nb += sum(1 for _ in tb); na += sum(1 for _ in ta)
    if tb != ta: print("DIFF", k, "before", tb, "after", ta)
print("firing arms with trips: before", nb, "after", na)
for name, T in (("before", B), ("after", A)):
    g1 = sum(1 for r in T.values() for c, v in trips(r).items() if 'G1' in v)
    print(name, "arms with a G1 trip:", g1, "; all trips by arm:", [(k, trips(r)) for k, r in T.items() if trips(r)][:40])
