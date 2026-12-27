import csv, collections, sys
R=list(csv.DictReader(open(sys.argv[1])))
tab=collections.defaultdict(lambda:[0,0,0,0])
for r in R:
    k=(r['plant'],r['gains'],'ct' if r['ct']=='1' else 'noct')
    t=tab[k]; t[0]+=1
    if r['trip_guard']:
        t[1]+=1
        if float(r['trip_h'])<3: t[2]+=1
        if r['trip_guard']=='guard 3': t[3]+=1
print('plant gains ct: n, trips, trips<3h, g3')
for k,v in sorted(tab.items()): print(k,v)
