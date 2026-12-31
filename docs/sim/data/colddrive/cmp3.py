import csv,collections,sys
sh=sys.argv[1]; modes=sys.argv[2:]
def load(f): return {(r['plant'],r['gains'],r['rate'],r['start']):r for r in csv.DictReader(open(f))}
m={k:load('v_s%s_m%s.csv'%(sh,k)) for k in modes}
agg=collections.defaultdict(dict)
for md,rows in m.items():
    for k,r in rows.items():
        if r['trip']: continue
        g=(k[0],k[1],k[2]); v=float(r['read_c200']) if r.get('read_c200') else -99
        agg[g][md]=max(agg[g].get(md,-99),v)
print('sheath',sh,'plant gains rate | worst reading-over-plan while reading<200C, modes',modes)
for g in sorted(agg,key=lambda g:(g[0],g[1],int(g[2]))):
    a=agg[g]
    if all(x in a for x in modes) and int(g[2]) in (60,150,250): print('%-9s %-11s %4s | '%g+' '.join('%6.1f'%a[x] for x in modes))
tr=collections.Counter((md,r['trip']) for md,rows in m.items() for r in rows.values() if r['trip']); print(tr)
