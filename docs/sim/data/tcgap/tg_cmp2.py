import csv,sys,collections
f=sys.argv[1]
rows=collections.defaultdict(dict)
for r in csv.DictReader(open(f)): rows[r['key']][r['exe']]=r
def d(r): return '%s %s%s %sh %s pk%s'%(r['state'],r['trip'][:14],(' +'+r['trip_dt']) if r['trip_dt'] else '',r['end_h'],r['cones'],r['peak'])
nd=same=0
for k,v in rows.items():
    if 'dev' not in v or 'fixed' not in v: print('INCOMPLETE',k); continue
    a,b=d(v['dev']),d(v['fixed'])
    if a==b: same+=1
    else: nd+=1; print(k,'\n   dev  ',a,'\n   fixed',b)
print('same',same,'differ',nd)
