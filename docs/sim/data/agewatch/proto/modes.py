import sys,glob; sys.path.insert(0,r'C:\wt\agewatch_s')
import aw, variants as V, evalmeas as E, fullmeas as F, numpy as np
def stats(pats, mode='cons'):
    st={}
    for pat in pats:
        for t in F.tags(pat):
            try: rows=E.series(t)
            except Exception: continue
            if len(rows)<4: continue
            outs,w=E.run_watch(rows,mode); post=0
            for o in outs:
                if w.xref is None or o['p'] is None: continue
                ke=F.kiln_err(o)
                if ke is None: continue
                post+=1; st.setdefault(min(post,4),[]).append(ke[0]-ke[1])
    return st
if __name__=='__main__':
    for wall,tau in [(False,0),(True,5400.0),(True,14400.0)]:
        aw.USE_WALL=wall; 
        if wall: aw.TAU_W=tau
        V._cache.clear()
        st=stats(['AR15_*','AR30_*','A30_8_*'])
        print('wall',wall,tau,{k:(len(v),round(float(np.mean(v)),3),round(float(np.mean(np.abs(v))),3)) for k,v in sorted(st.items())})
