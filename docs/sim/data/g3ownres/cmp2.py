import csv,sys
def key(r): return (r['plant'],r['cone'],r['pct'],r['start'],r['ct'],r['seed'],r['noise'],r['extra'].split('G3O_C')[0].rstrip(';'))
def L(f): return {key(r):r for r in csv.DictReader(open(f))}
b=L(sys.argv[1]); c=L(sys.argv[2]); thr=int(sys.argv[3]) if len(sys.argv)>3 else 200
same=0
for k,rb in b.items():
    rc=c[k]
    if (rb['state'],rb['guard'],rb['trip_s'],rb['cones'])==(rc['state'],rc['guard'],rc['trip_s'],rc['cones']): same+=1; continue
    print(k[:4],k[4:7],k[7][-22:],rb['state'],rb['guard'],rb['trip_s'],rb['cones'],'->',rc['state'],rc['guard'],rc['trip_s'],rc['cones'])
print('same',same,'of',len(b))
