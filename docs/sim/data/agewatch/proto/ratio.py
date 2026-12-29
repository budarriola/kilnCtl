import sys,os; sys.path.insert(0,r'C:\wt\agewatch_s')
import aw, evalmeas as E, fullmeas as F, numpy as np
from collections import defaultdict
LC=0.10
def rho(d,nz):
    rows=aw.zone_windows(d,nz); out=[]
    rt=np.array([r['rt'] for r in rows]); rtp=rt.copy(); rtp[1:]|=rt[:-1]; rtp[2:]|=rt[:-2]
    st=np.array([r['state'] for r in rows]); jump=np.array([r['jump'] for r in rows])
    for z in range(nz):
        T=np.array([r['T'][z] for r in rows]); Td=np.array([r['Td'][z] for r in rows]); u=np.array([r['u'][z] for r in rows])
        m=(u>=0.97)&(st==1)&(~rtp)&(jump<12)&(Td>0)
        c=m&(T>=300)&(T<=550)
        h=None
        for tc in range(1100,600,-50):
            mh=m&(T>=tc-50)&(T<tc+50)
            if mh.sum()>=3 and tc-50>=650: h=(tc,mh); break
        if c.sum()<3 or h is None: out.append(None); continue
        out.append(float(np.median(Td[h[1]])/np.median(Td[c])))
    return out
def run(tag):
    rows=E.series(tag); nz=rows[0]['nz']; rs=[]
    for r in rows:
        f=r['f']; d=aw.load_trace(os.path.join(E.TR,f"{tag}_s{f['series']}_f{f['k']}.csv")); rs.append(rho(d,nz))
    ref=[ [x[z] for x in rs[:2] if x[z] is not None] for z in range(nz)]
    res=[]
    for k in range(2,len(rows)):
        ps=[]; trs=[]
        for z in range(nz):
            if not ref[z] or rs[k][z] is None: continue
            r0=np.mean(ref[z]); lh=1-r0*(1-LC); r=rs[k][z]
            p=(lh-r*LC)/(1-r) if r<0.999 else 2.0
            ps.append(p); trs.append(rows[k]['truth'][z]/np.mean([rows[j]['truth'][z] for j in range(2)]))
        if ps: res.append((k,float(np.mean(ps)),float(np.mean(trs)),len(ps)))
    return res
if __name__=='__main__':
    for pat in sys.argv[1:]:
        err=[];
        for t in F.tags(pat):
            try: r=run(t)
            except Exception as e: continue
            for k,p,tr,n in r: err.append((p-tr,p,tr))
        e=np.array([x[0] for x in err]) if err else np.array([0.])
        print(pat,'n',len(err),'mean err %+.3f sd %.3f mean|err| %.3f'%(e.mean(),e.std(),np.abs(e).mean()), 'healthy min p %.3f'%min([x[1] for x in err] or [0]))
