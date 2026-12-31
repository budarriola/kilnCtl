import csv, sys, collections
f = sys.argv[1]; rows = list(csv.DictReader(open(f)))
def fl(x):
    try: return float(x)
    except: return None
out = []
for r in rows:
    zs = [z for z in range(3) if 'z%d_max_node' % z in r and r['z%d_max_node' % z] != '']
    def mx(q): return max(fl(r['z%d_max_%s' % (z, q)]) for z in zs)
    def ab(q): return max(int(r['z%d_ab100_%s' % (z, q)]) for z in zs)
    un = [fl(r['z%d_under' % z]) for z in zs if fl(r['z%d_under' % z]) is not None]
    ar = [fl(r['z%d_arr' % z]) for z in zs if fl(r['z%d_arr' % z]) is not None]
    out.append((r['plant'], r['gains'], r['rate'], r['H'], r['mins'], r['start'], r['trip'], mx('reading'), mx('node'), mx('elem'), mx('ware'), ab('node'), ab('ware'), min(un) if un else None, max(ar) if ar else None))
if len(sys.argv) > 2 and sys.argv[2] == 'all':
    for o in out: print(*o, sep=',')
else:
    # worst per plant/gains/H
    g = collections.defaultdict(list)
    for o in out: g[(o[0], o[1], o[3])].append(o)
    print('plant gains H | worst(rate,start): reading node elem ware | above100 node/ware s | under | arr')
    for k, v in g.items():
        w = max(v, key=lambda o: o[8])
        print(k, '| r%s s%s' % (w[2], w[5]), w[7:11], w[11], w[12], w[13], w[14], w[6])
