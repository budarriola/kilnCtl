import sys, json
from h1 import *
exe=sys.argv[1]; tag=sys.argv[2]; base=json.load(open(sys.argv[3]))
jobs=[(d['bracket'], float(d['ttest']), d['onez'], d['stated']) for d in base if d['state']=='DONE' and d['ttest'] and float(d['ttest'])<float(d['stated'])-1 and not d['onez']]
res=pmap(lambda j: rec(exe,'%s_%s_%d_expl'%(tag,j[0],j[3]), j[0], j[1], None, j[2]), jobs, 8)
out=[]
for d in res:
    o=d.pop('out'); open('out_%s.txt'%d['name'],'w').write(o); out.append(d)
    print(d['name'], d['state'], d['hours'], 'T',d['ttest'],'cp',d.get('tcp'),'@',d.get('hold'),'climb',d.get('climb'),'dwell@',d.get('dwell'),'dwell_s',d['dwell_s'],'relay',d['relay'],'kerr',d['kerr'],d['kinds'],d['reason'][:40])
json.dump(out,open('res_%s_expl.json'%tag,'w'),default=str)
