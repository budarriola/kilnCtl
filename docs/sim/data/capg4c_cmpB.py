import sys
B='C:/wt/capg4b_out/B_dev.csv'
def rd(f):
    d={}
    for l in open(f).read().splitlines()[1:]:
        p=l.split(','); d[p[0].replace('_v0_','_0_').replace('_v1_','_1_').replace('_v2_','_2_')]=p
    return d
dev=rd(B)
for m in sys.argv[1:]:
    c=rd(f'B_m{m}.csv'); n=0; out=[]
    for k,p in c.items():
        d=dev[k]
        ce=[float(x) for x in p[4:7]]; cd=[float(x) for x in d[4:7]]
        mv=max(abs(a-b) for a,b in zip(ce,cd))
        inb=all(abs(x)<=0.35 for x in ce); inbd=all(abs(x)<=0.35 for x in cd)
        if mv>0.02 or p[2]!=d[2] or p[10]!=d[10]:
            out.append(f'   {k}: dev {d[2]} {d[3]}h {cd} trips {d[10]} | m {p[2]} {p[3]}h {ce} trips {p[10]} move {mv:.2f} inband {inbd}->{inb}')
    outb=sum(1 for p in c.values() if not all(abs(float(x))<=0.35 for x in p[4:7])); outd=sum(1 for p in dev.values() if not all(abs(float(x))<=0.35 for x in p[4:7]))
    flt=sum(1 for p in c.values() if p[2]=='fault'); fd=sum(1 for p in dev.values() if p[2]=='fault')
    print(f'mode {m}: rows {len(c)}, outside band {outb} (dev {outd}), faults {flt} (dev {fd}), rows moved >0.02 or end/trip changed {len(out)}')
    for o in out: print(o)
