import sys, json
from atlib import *
exe=sys.argv[1]
levels=[880,920,948.5,965,981,1000,1030]
def f(t):
    ex={"KILN_ATOK_BAND":"3.0","KILN_TUBE_TTEST":str(t)}
    o=run(exe,'nom','default','v0',ex); rows=tl_rows(o); p=parse(o)
    d=[r for r in rows if r[1] in (4,3)]
    last=d[-1][0]; x=[r for r in d if r[0]>last-1800]
    du=[sum(r[5][z] for r in x)/len(x) for z in range(3)]
    return t,p.get('ttest'),p.get('hours'),p.get('dwell_s'),"".join(z[2] for z in p.get('zones',[])),du
for r in pmap(f,levels): print(r[0],'T',r[1],'%.1fh'%r[2],'dwell',r[3],'kinds',r[4],'last30 duty %.3f %.3f %.3f'%tuple(r[5]),'room(1-max)=%.3f'%(1-max(r[5])))
