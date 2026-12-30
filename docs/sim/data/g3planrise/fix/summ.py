import csv,sys
from collections import defaultdict
names=sys.argv[2].split(',') ; pre=sys.argv[1]
data={n:list(csv.DictReader(open(f'{pre}_{n}.csv'))) for n in names}
keys=[(r['plant'],r['point'],r['zone'],r['seed']) for r in data[names[0]]]
idx={n:{(r['plant'],r['point'],r['zone'],r['seed']):r for r in data[n]} for n in names}
def f(r):
    if not r['trip_s']: return 'no trip fin%s peak%s'%(r['fin'],r['peakS'])
    inj=int(r['inj_s']) if r['inj_s'] else 0
    return '%ds %s ov%+.0f'%(int(r['trip_s'])-inj, r['who'].replace('guard ','g').replace('Pico ',''), float(r['true_over']) if r['true_over'] else float('nan'))
for k in keys: print(' '.join(k).ljust(34),' | '.join(f(idx[n][k]).ljust(26) for n in names))
for n in names:
    rs=data[n]; g3=[r for r in rs if r['who']=='guard 3']
    ov=[float(r['true_over']) for r in rs if r['true_over']]
    print(n,'rows',len(rs),'g3',len(g3),'notrip',sum(1 for r in rs if not r['trip_s']),'max over',max(ov) if ov else None, 'g3 over range',(min(float(r['true_over']) for r in g3),max(float(r['true_over']) for r in g3)) if g3 else None)
