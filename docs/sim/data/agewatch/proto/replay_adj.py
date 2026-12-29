import sys,glob,os; sys.path.insert(0,r'C:\wt\agewatch_s')
import evalmeas as E, fullmeas as F, agewatch, numpy as np
def replay(tag, **kw):
    rows=E.series(tag)
    A=agewatch.Adjuster(rows[0]['nz'])
    for k,v in kw.items(): setattr(A,k,v)
    hist=[]
    for r in rows:
        sc=A.after_firing(r['zd'],r['flags']); hist.append(list(sc))
    return rows,A,hist
if __name__=='__main__':
    import json
    res={}
    for label,kw in [('default',{}),('eager (3 firings agree within 10 points, dead band 3 points, step 5)',dict(AGREE=0.10,BAND=0.03,NEED=2))]:
        print(label)
        for grp,pats in [('healthy mixed',['H_*']),('persistent +5C reading',['BRK_tcbias_*_0']),('persistent 10% leak',['BRK_leak10_*_0']),('drop every firing',['BRK_tcdrop_*_0']),('ageing 30% over 8',['ADJ_age8_*_0']),('new elements',['ADJ_newel_*_0']),('one zone alone',['ADJ_zone_*_0'])]:
            fin=[]; steps=0; back=0; n=0
            for pat in pats:
                for t in F.tags(pat):
                    try: rows,A,h=replay(t,**kw)
                    except Exception as e: continue
                    n+=1; fin.append(min(h[-1])); steps+=A.log.count('step'); back+=A.log.count('stepback')
            if n: print('  %-28s series %3d lowest applied scale at end: min %.2f mean %.3f | steps %d, steps back %d'%(grp,n,min(fin),np.mean(fin),steps,back))
