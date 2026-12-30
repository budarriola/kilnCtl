import sys, json, statistics as st
from drive import run, parse
def summarize(env, only, seeds=10, set_=None, fire=0):
    out=run(env, only=only, seeds=seeds, set_=set_, fire=fire)
    runs=parse(out,seeds)
    by={}
    for r in runs: by.setdefault(r['name'],[]).append(r)
    res={}
    for n,l in by.items():
        ab=[r for r in l if r['state']==6]
        ov=[r['over'] for r in l if r['over'] is not None]
        g={}
        for r in ab: g[r['abort'][0] if r['abort'] else '?']=g.get(r['abort'][0] if r['abort'] else '?',0)+1
        res[n]=dict(n=len(l),aborts=len(ab),g=g,over_max=max(ov) if ov else None,over_med=st.median(ov) if ov else None,hours=st.mean(r['hours'] for r in l if r['state']!=6) if any(r['state']!=6 for r in l) else None)
    return res,out
if __name__=='__main__':
    env=json.loads(sys.argv[2]) if len(sys.argv)>2 else {}
    res,_=summarize(env, sys.argv[1] if len(sys.argv)>1 else 'small_')
    tot=sum(v['aborts'] for v in res.values()); n=sum(v['n'] for v in res.values())
    for k,v in res.items(): print(k,v)
    print('TOTAL aborts',tot,'of',n)
