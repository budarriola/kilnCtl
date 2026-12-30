import csv, sys, collections
b, c = sys.argv[1:3]; LIM = 1500
def key(r): return (r['plant'], r['gains'], r['rate'], r['H'], r['mins'], r['start'])
def fl(x):
    try: return float(x)
    except: return None
B = {key(r): r for r in csv.DictReader(open(b))}; n = 0; bad = collections.Counter(); tot = collections.Counter()
for r in csv.DictReader(open(c)):
    o = B[key(r)]; zs = [z for z in range(3) if r.get('z%d_arr' % z) is not None and o.get('z%d_max_node' % z, '') != '']
    for z in zs:
        a, ob = fl(r['z%d_arr' % z]), fl(o['z%d_arr' % z]); k = (r['plant'], r['gains']); tot[k] += 1
        late = (99999 if a is None else a) - (99999 if ob is None else ob) if ob is not None else None
        if ob is None: continue
        if a is None or late > LIM: bad[k] += 1
        if a is None and len(sys.argv) > 3: print('never', key(r), z, 'base', ob)
print('rows(zone) later than base by >20 min or never:')
for k in tot: print(k, bad[k], '/', tot[k])
