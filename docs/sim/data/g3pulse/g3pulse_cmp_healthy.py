import csv,sys
from collections import Counter
def load(p): return {r['key']:r for r in csv.DictReader(open(p))}
b=load(sys.argv[1]); n=load(sys.argv[2])
def ft(r): return r['trip_guard'] if r['faulted']=='1' else ''
print(len(b),len(n))
print('base faulted',sum(1 for r in b.values() if r['faulted']=='1'),'new faulted',sum(1 for k,r in n.items() if r['faulted']=='1'))
print(Counter((ft(b[k]),ft(n[k])) for k in n if k in b))
for k in n:
    if k in b and ft(b[k])=='' and ft(n[k])!='': print('NEW',k,n[k]['trip_guard'],n[k]['trip_h'])
