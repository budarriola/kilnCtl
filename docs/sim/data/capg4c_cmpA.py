import csv,sys
B='C:/wt/capg4b_out/'
modes=sys.argv[1:] or ['256','512','1024','2048','768']
def rd(f):
    d={}
    for l in open(f).read().splitlines()[1:]:
        p=l.split(','); d[p[0]]=p
    return d
# P1 labels: dev aborts that mode 64 clears
P1=set()
for s in ['pert','bo','alt21']:
    for k,p in rd(f'P1_{s}_m64.csv').items():
        if p[1]=='done': P1.add((s,k))
for s in ['pert','bo','alt21']:
    dev=rd(B+f'A_{s}_dev.csv')
    print(f'== set {s}: rows {len(dev)}; dev aborts {sum(1 for p in dev.values() if p[1]=="fault")}  P1 rows(dev aborts cleared by fall-excuse-only): {sorted(k for (ss,k) in P1 if ss==s)}')
    for m in modes:
        c=rd(f'A_{s}_m{m}.csv')
        ab=[k for k,p in c.items() if p[1]=='fault']
        p1=[k for k in ab if (s,k) in P1]
        cap=[k for k,p in c.items() if p[1]=='capped']
        newab=[k for k in ab if dev[k][1]!='fault']
        chg=[k for k in c if c[k][1:6]!=dev[k][1:6]]
        print(f' mode {m}: aborts {len(ab)} (P1 {len(p1)}, P2/other {len(ab)-len(p1)}; new aborts {newab}); capped {cap}; rows changed {len(chg)}')
        for k in chg:
            if k in newab or k in ab or c[k][1]!=dev[k][1] or abs(float(c[k][2] or 0)-float(dev[k][2] or 0))>0.2: print('    ',k,'dev',','.join(dev[k][1:6]),'| m',','.join(c[k][1:6]))
