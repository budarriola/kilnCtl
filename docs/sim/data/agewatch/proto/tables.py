import sys,os,json; sys.path.insert(0,r'C:\wt\agewatch_s')
import final_eval as FE, fullmeas as F, evalmeas as E, numpy as np
out=[]
def P(s=''): out.append(s); print(s)
# 1 false alarms
fa=FE.false_alarms()
P('| Healthy series | series | firings with a figure | shown loss above 10% (kiln) | any zone below 85% | worst kiln figure |')
P('|---|---|---|---|---|---|')
tot=[0,0,0,0]
for k,v in sorted(fa.items()):
    P('| %s | %d | %d | %d (in %d series) | %d | %.3f |'%(k,v['series'],v['firings'],v['fa_kiln'],v['fa_series'],v['fa_zone'],v['worst']))
    tot[0]+=v['series'];tot[1]+=v['firings'];tot[2]+=v['fa_kiln'];tot[3]+=v['fa_zone']
P('| all | %d | %d | %d | %d | |'%tuple(tot))
P()
# 2 ageing accuracy/detection
P('| scenario (mixed cones, loads, supply) | firings after the reference | n | mean error (points of power, + = loss under-stated) | mean abs error | within 7 points | recognised (shown loss >= 10%) |')
P('|---|---|---|---|---|---|---|')
for pat,label,thr in [('AR15_*','15% over 3 firings, 2 healthy before',0.90),('AR10_*','10% over 3',0.95),('AR30_*','30% over 3',0.85),('A30_8_*','30% over 8 from firing 0',0.90),('A15_3_*','15% over 3 from firing 0',0.90)]:
  for mode in ('cons',):
    st={}
    for t in F.tags(pat):
        try: rows=E.series(t)
        except Exception: continue
        if len(rows)<4: continue
        outs,w=E.run_watch(rows,mode); post=0
        for o in outs:
            if w.xref is None or o['p'] is None: continue
            ke=F.kiln_err(o)
            if ke is None: continue
            post+=1; st.setdefault(min(post,4),[]).append((ke[0]-ke[1],ke[0]<=thr,ke[1]))
    for kpost,v in sorted(st.items()):
        e=np.array([x[0] for x in v])*100
        P('| %s | %s | %d | %+.1f | %.1f | %.0f%% | %.0f%% |'%(label,('4 or more' if kpost==4 else str(kpost)),len(v),e.mean(),np.abs(e).mean(),100*np.mean(np.abs(e)<=7),100*np.mean([x[1] for x in v])))
open(r'C:\wt\agewatch_s\tables_out.md','w').write('\n'.join(out))
