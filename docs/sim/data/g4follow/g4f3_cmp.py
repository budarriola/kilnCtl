import csv, sys
# usage: cmp.py new.csv ref.csv  -> rows changed (end,end_s,peaks,cones,hours,guard,fault_t), list them
def load(p):
    r = list(csv.reader(open(p)))
    return r[0], {x[0]: x for x in r[1:] if x}
h, a = load(sys.argv[1]); _, b = load(sys.argv[2])
cols = [h.index(c) for c in ['end','end_s','peak_bot','peak_mid','peak_top','cone_bot','cone_mid','cone_top','hours']]
ch = []; missing = [k for k in b if k not in a]
for k in b:
    if k in a and any(a[k][i] != b[k][i] for i in cols): ch.append(k)
hand = [k for k in a if a[k][-1] not in ('0','') ]
print("%s vs %s: rows %d (ref %d), missing %d, changed %d, hand-offs in new %d" % (sys.argv[1].split('/')[-1], sys.argv[2].split('/')[-1], len(a), len(b), len(missing), len(ch), len(hand)))
for k in ch: print("  CHANGED", k, "| new", ','.join(a[k][1:3]), a[k][9:12], "| ref", ','.join(b[k][1:3]), b[k][9:12], "| enter", a[k][-2])
