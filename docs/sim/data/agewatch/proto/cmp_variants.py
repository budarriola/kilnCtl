import sys,glob; sys.path.insert(0,r'C:\wt\agewatch_s')
import variants as V, aw, numpy as np
aw.UMAX=1.01
from collections import defaultdict
res=defaultdict(lambda: defaultdict(list))
for p in sorted(glob.glob(r'out\H_*.done'))[:60]:
    tag=p[4:-5]; pl=tag.split('_')[1]
    fs=aw.load_fires(r'out/%s.txt'%tag)
    if len(fs)<4: continue
    nz=len(fs[0]['cone']); zds=[V.zdata(tag,f) for f in fs]
    for z in range(nz):
        v={}
        v['A free regression u=a*l(T)+b*dT/dt, T<=1060 C']=[(lambda a: None if a is None else 1/a)(V.fit_lin(zd[z],tmax=1060)) for zd in zds]
        v['B same, slow windows only (|dT/dt|<=0.02 C/s)']=[(lambda a: None if a is None else 1/a)(V.fit_lin(zd[z],sdmax=0.02,tmin=400)) for zd in zds]
        xref=V.fit_table_ref([zds[0][z],zds[1][z]])
        v['C table of duty vs temperature from the first two firings (all windows)']=[(lambda s: None if s is None else 1/s)(V.fit_table(zd[z],xref)) for zd in zds]
        for name,vals in v.items():
            if any(x is None for x in vals): continue
            ref=np.mean(vals[:2]); res[name][pl]+=[x/ref for x in vals[2:]]
with open(r'C:\wt\agewatch_ahl8pa\docs\sim\data\agewatch\estimator_comparison_healthy.csv','w') as f:
    f.write('estimator,plant,n_zone_firings,mean,sd,min,max\n')
    for name,d in res.items():
        for pl,l in d.items():
            l=np.array(l); f.write('"%s",%s,%d,%.3f,%.3f,%.3f,%.3f\n'%(name,pl,len(l),l.mean(),l.std(),l.min(),l.max()))
print(open(r'C:\wt\agewatch_ahl8pa\docs\sim\data\agewatch\estimator_comparison_healthy.csv').read())
