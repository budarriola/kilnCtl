import csv,sys
def key(r): return (r['extra'].split('-A')[0], r['start'])
def load(f): return {key(r):r for r in csv.DictReader(open(f))}
def mx(r):
    try: return [float(x) for x in r['cone'].split('/')]
    except: return None
def cmp(base,f):
    b=load(base); d=load(f); out=[]; fl=0; over=0
    for k,r in d.items():
        bb=b.get(k)
        if bb is None: continue
        if r['flt']=='1': fl+=1
        c=mx(r)
        if c and max(c)>0.35: over+=1
        cb=mx(bb)
        if bb['fin']=='1' and r['fin']=='1' and c and cb and (max(abs(x) for x in c)>max(abs(x) for x in cb)+0.1): out.append((k,cb,c))
        if bb['fin']=='1' and r['fin']!='1': out.append((k,'base ok','fault'))
    print(f,len(d),'faults',fl,'over>0.35',over,'worse',out)
base=sys.argv[1]
for f in sys.argv[2:]: cmp(base,f)
