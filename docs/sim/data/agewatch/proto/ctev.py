import sys,os; sys.path.insert(0,r'C:\wt\agewatch_s')
import aw, evalmeas as E, fullmeas as F, numpy as np
def cur(d,nz):
    o=[]
    for z in range(nz):
        u=d['on%d'%z]; c=d['ct%d'%z]; m=(u>0.9)&(d['state']==1)&(d['r%d'%z]>300)
        o.append(float(np.median(c[m]/u[m])) if m.sum()>10 else None)
    return o
for pat in sys.argv[1:]:
    err=[]
    for t in F.tags(pat):
        try: rows=E.series(t)
        except Exception: continue
        nz=rows[0]['nz']; cs=[]
        for r in rows:
            f=r['f']; cs.append(cur(aw.load_trace(os.path.join(E.TR,f"{t}_s{f['series']}_f{f['k']}.csv")),nz))
        for k in range(2,len(rows)):
            for z in range(nz):
                a=[c[z] for c in cs[:2] if c[z]]; b=cs[k][z]
                if a and b:
                    tr=rows[k]['truth'][z]/np.mean([rows[j]['truth'][z] for j in range(2)])
                    err.append((b/np.mean(a),tr))
    e=np.array(err) if err else np.zeros((1,2))
    print(pat,len(err),'cur ratio mean %.3f sd %.3f; truth mean %.3f; corr %.2f'%(e[:,0].mean(),e[:,0].std(),e[:,1].mean(),np.corrcoef(e.T)[0,1] if len(e)>2 else 0))
