import csv, sys, collections
fs = sys.argv[1:]
def fl(x):
    try: return float(x)
    except: return None
def agg(f):
    g = collections.defaultdict(list)
    for r in csv.DictReader(open(f)): g[(r['plant'], r['gains'], r['H'])].append(r)
    o = {}
    for k, rs in g.items():
        zs = [z for z in range(3) if rs[0].get('z%d_max_node' % z, '') != '']
        W = lambda q: max(max(fl(r['z%d_max_%s' % (z, q)]) for z in zs) for r in rs)
        ar = max([fl(r['z%d_arr' % z]) for r in rs for z in zs if fl(r['z%d_arr' % z]) is not None] or [99999])
        o[k] = (W('node'), W('ware'), ar)
    return o
A = [agg(f) for f in fs]
print('kiln H | ' + ' | '.join(f[:-4] + ' node/ware/arr' for f in fs))
for k in A[0]:
    print(k, '|', ' | '.join('%.1f/%.1f/%d' % a[k] for a in A))
