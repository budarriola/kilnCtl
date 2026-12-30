import sys; sys.path.insert(0,r'C:\wt\agewatch_s')
import aw, agewatch, final_eval as FE, numpy as np, variants as V
aw.UMAX=1.01; agewatch.SAT_MAX=2.0
mode=sys.argv[1]
if mode=='fa':
    for k,v in FE.false_alarms().items(): print(k,dict(v))
else:
    for k,v in sorted(FE.aging().items()):
        e=np.array([x[0] for x in v]); print(k,'n',len(e),'mean err %+.3f mean|err| %.3f'%(e.mean(),np.abs(e).mean()))
