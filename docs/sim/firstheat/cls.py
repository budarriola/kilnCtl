import re,sys,json
from drive import run, parse
from summ import summarize
ZB={'133.07':1,'134.04':1,'54.19':1,'73.48':2,'51.54':2,'109.87':2,'73.52':2}
def classify(out,seeds):
    ls=out.splitlines()
    a=next(i for i,l in enumerate(ls) if 'E3Q set ' in l)
    b=next((i for i,l in enumerate(ls) if i>a and 'E3Q acceptance coverage' in l),len(ls))
    nz={};cl={}
    for l in ls[a:b]:
        m=re.match(r'\s+FH rate ([\d.]+) C/min \((\d) zones\)',l)
        if m: nz[m.group(1)]=int(m.group(2))
        m=re.match(r'\s+FH CLS ([\d.]+) (\S+) (fast|slow) t (\d+)',l)
        if m: cl.setdefault(m.group(1),[]).append((m.group(2),m.group(3),int(m.group(4))))
    res={}
    for r,l in cl.items():
        l=l[:seeds*ZB.get(r,3)]
        ptrs=sorted(set(p for p,_,_ in l))
        res[r]=(len(l),sum(1 for x in l if x[1]=='fast'),sum(1 for x in l if x[1]=='slow'),nz.get(r))
    return res
if __name__=='__main__':
    only=sys.argv[1]; env=json.loads(sys.argv[2]); seeds=int(sys.argv[3]) if len(sys.argv)>3 else 10
    res,out=summarize(env,only,seeds)
    for k,v in res.items(): print(k,v)
    print('CLS (rate: n,fast,slow,zones)',classify(out,seeds))
