import csv,sys
def load(f):
    d={}
    for r in csv.DictReader(open(f)): d[r['job']]=r
    return d
a=load(sys.argv[1]); b=load(sys.argv[2]) if len(sys.argv)>2 else None
def cones(r):
    try: return [float(x) for x in r['cones'].split('/')]
    except: return None
n=0
for j,r in a.items():
    if b is not None and j not in b: continue
    s=r['state']; t=''
    if b is not None:
        q=b[j]; ca,cb=cones(r),cones(q)
        diff=(r['state']!=q['state']) or (r['end_h']!=q['end_h']) or (r['cones']!=q['cones'])
        if diff: print(j,'|',r['state'],r['detail'][:40],r['end_h'],r['cones'],'->',q['state'],q['detail'][:40],q['end_h'],q['cones']); n+=1
print('changed',n)
