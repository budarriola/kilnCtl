import csv,re
def load(p): return list(csv.DictReader(open(p)))
def key(r): return (r['v'],r['ctot'],r['top'],r['T_stated'])
def nums(s): return [float(x) for x in re.findall(r'[+-]\d+\.\d+',s or '')]
for grid in ('main','real'):
    B=load(f'atrelayl2_before_{grid}.csv');A=load(f'atrelayl2_after_{grid}.csv');b={key(r):r for r in B}
    print('==',grid,'rows',len(A),'accepted',sum(r['start']=='accepted' for r in A))
    print(' max autotune end_h before/after:',max(float(r['end_h']) for r in B if r.get('end_h')),max(float(r['end_h']) for r in A if r.get('end_h')))
    fb=[float(r[c]) for r in B for c in r if re.match(r'c\d+h\d+_h$',c) and r[c]];fa=[float(r[c]) for r in A for c in r if re.match(r'c\d+h\d+_h$',c) and r[c]]
    print(' firing rows >16h before/after:',sum(x>16 for x in fb),sum(x>16 for x in fa))
    tb=sum(1 for r in B for c in r if (c.endswith('_trips')) and r[c] not in ('','0'));ta=sum(1 for r in A for c in r if (c.endswith('_trips')) and r[c] not in ('','0'))
    print(' firings with trips before/after:',tb,ta,' autotune trips nonzero before/after:',sum(r['autotune_trips'] not in('','0') for r in B),sum(r['autotune_trips'] not in('','0') for r in A))
    big=[];out_b=0;out_a=0;chg=0
    for r in A:
        o=b[key(r)]
        for c in r:
            if c.endswith('_cone'):
                x=nums(o[c]);y=nums(r[c])
                for i,(p,q) in enumerate(zip(x,y)):
                    if abs(p)>0.35: pass
                    if abs(q-p)>0.1: big.append((key(r),c,i,p,q))
        # rows outside .35 cone at c6h10 / c10h10
    print(' cone values changed by more than 0.1:',len(big))
    rows=sorted(set(k for k,_,_,_,_ in big))
    for k in rows: print('   ',k,[(c,i,p,q) for kk,c,i,p,q in big if kk==k])
    for arm in ('c6h10_cone','c10h10_cone'):
        ob=sum(any(abs(v)>0.35 for v in nums(b[key(r)][arm])) for r in A);oa=sum(any(abs(v)>0.35 for v in nums(r[arm])) for r in A)
        print(' rows outside 0.35 cone at',arm,'before',ob,'after',oa)
