import csv,sys
def load(p): return {r['plant']:r for r in csv.DictReader(open(p))}
a=load(sys.argv[1]); b=load(sys.argv[2])
def out(r):
    if r['end']!='done': return True
    return any(abs(float(r[k]))>0.35 for k in('tail_bot','tail_mid','tail_top') if r[k] not in('',))
na=sum(out(r) for r in a.values()); nb=sum(out(r) for r in b.values())
print("rows",len(a),len(b),"out/fault A",na,"B",nb)
nd=0
for k in sorted(a):
    if k not in b: print("missing",k); continue
    x,y=a[k],b[k]
    ch=[c for c in('end','hours','tail_bot','tail_mid','tail_top','first_trip') if x[c]!=y[c]]
    if ch: nd+=1; print(k,"|",x['end'],x['hours'],x['tail_bot'],x['tail_mid'],x['tail_top'],x['first_trip'],"->",y['end'],y['hours'],y['tail_bot'],y['tail_mid'],y['tail_top'],y['first_trip'])
print("changed rows",nd)
