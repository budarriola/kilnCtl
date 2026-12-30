import sys, json
from ev import *
exe=sys.argv[1]; name=sys.argv[2]; base=json.loads(sys.argv[3]); levels=sys.argv[4].split(','); brs=sys.argv[5].split(',') if len(sys.argv)>5 else ['nom']
vars_=['v0','p98','p102']
jobs=[(b,t,v) for b in brs for t in levels for v in vars_]
def f(j):
    b,t,v=j; ex=dict(base); ex["KILN_TUBE_TTEST"]=t
    d=evaluate(exe,b,'default',v,ex,"%s_T%s"%(name,t)); d["req"]=t; return d
res=pmap(f,jobs)
json.dump(res,open('../data/lvl_%s.json'%name,'w'))
for d in res: print(d["req"], fmt(d))
