import sys, json
from h1 import *
import fire as F
exe=sys.argv[1]; tag=sys.argv[2]; extra=dict(kv.split('=') for kv in sys.argv[3].split(',') if kv); sel=sys.argv[4] if len(sys.argv)>4 else 'all'
jobs=[]
for onez,brs in ((False,['nom','low','high','asrun']),(True,['nom','low','high'])):
    if sel=='3z' and onez: continue
    for br in brs:
        for st in (1222.2,1285.0): jobs.append((br,st,onez))
def go(j):
    d=rec(exe,'%s_%s_%s_%d'%(tag,'1z' if j[2] else '3z',j[0],j[1]),j[0],j[1],extra,j[2])
    o=d.pop('out'); open('out_%s.txt'%d['name'],'w').write(o)
    if d['kinds'] and set(d['kinds'])<=set('123') and not j[2]:
        d['fire']=F.fire_from_autotune(r'C:\wt\atplan_scratch\b1', o, j[0], d['name'], 'work')
    return d
res=pmap(go,jobs,8)
for d in res:
    f=d.get('fire') or {}
    fr=lambda k:('%s %.1fh %+.2f/%+.2f/%+.2f'%('ok' if f[k].get('fin') else 'unf',f[k]['hours'],*f[k]['cone']) if k in f and 'cone' in f[k] else '-')
    k=[(z[4]) for z in d['zones']]
    print(d['name'],d['state'],d['hours'],'T',d['ttest'],'dwell@',d.get('dwell'),'dw_s',d['dwell_s'],'relay',d['relay'],'kerr',d['kerr'],d['kinds'],'K',k,'|c04',fr('c04'),'|c6',fr('c6'),'|',d['reason'][:38])
json.dump(res,open('res_%s.json'%tag,'w'),default=str)
