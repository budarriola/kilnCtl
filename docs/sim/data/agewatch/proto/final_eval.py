import sys,glob,os,json,csv; sys.path.insert(0,r'C:\wt\agewatch_s')
import aw, variants as V, evalmeas as E, agewatch, warnlib as W, fullmeas as F, numpy as np
from collections import defaultdict
DATA=r'C:\wt\agewatch_ahl8pa\docs\sim\data\agewatch'
os.makedirs(DATA,exist_ok=True)
def plant(t):
    for p in ['large','ok2','ok5','oz22','oz44','small']:
        if t.endswith('_'+p) or ('_'+p+'_') in t: return p
    return '?'
def healthy_tags():
    ts=[]
    for pat in ['H_*','EV*','NOCT_*','TUBE_*']: ts+=F.tags(pat)
    return sorted(set(ts))
def false_alarms():
    out=defaultdict(lambda: dict(series=0,firings=0,fa_kiln=0,fa_zone=0,nomeas=0,worst=9.0))
    rows_csv=[]
    for t in healthy_tags():
        try: rows=E.series(t)
        except Exception: continue
        if len(rows)<3: continue
        kind='events' if t.startswith('EV') else ('noCT+tube60' if t.startswith('NOCT') else ('tube60' if t.startswith('TUBE') else 'mix'))
        outs,w=E.run_watch(rows,'cons'); d=out[kind]; d['series']+=1; fa=False
        for o in outs:
            if o['p'] is None: continue
            d['firings']+=1; ke=F.kiln_err(o)
            if ke is None: d['nomeas']+=1; continue
            d['worst']=min(d['worst'],ke[0]); pz=[x[0] for x in o['p'] if x]
            rows_csv.append((t,o['k'],round(ke[0],3),round(min(pz),3)))
            if ke[0]<0.90: d['fa_kiln']+=1; fa=True
            if min(pz)<0.85: d['fa_zone']+=1
        d.setdefault('fa_series',0); d['fa_series']+=int(fa)
    with open(os.path.join(DATA,'healthy_kiln_power.csv'),'w',newline='') as f:
        cw=csv.writer(f); cw.writerow(['series','firing','kiln_power_shown','worst_zone_shown']); cw.writerows(rows_csv)
    return out
def aging():
    rows_csv=[]; stats=defaultdict(list)
    for pat,label in [('AR15_*','15% over 3 (after 2 healthy)'),('AR10_*','10% over 3'),('AR30_*','30% over 3'),('A30_8_*','30% over 8 (series from firing 0)'),('A15_3_*','15% over 3 (series from firing 0)')]:
        for t in F.tags(pat):
            try: rows=E.series(t)
            except Exception: continue
            if len(rows)<4: continue
            outs,w=E.run_watch(rows,'cons')
            post=0
            for o in outs:
                if w.xref is None or o['p'] is None: continue
                ke=F.kiln_err(o)
                if ke is None: continue
                post+=1
                err=ke[0]-ke[1]
                rows_csv.append((t,label,o['k'],post,round(ke[0],3),round(ke[1],3),round(err,3),len(ke[2])))
                stats[(label,min(post,6))].append((err,ke[0],ke[1]))
    with open(os.path.join(DATA,'aging_estimates.csv'),'w',newline='') as f:
        cw=csv.writer(f); cw.writerow(['series','scenario','firing','post_ref_index','p_shown_kiln','truth_rel','error','zones_measured']); cw.writerows(rows_csv)
    return stats
def zone_alone():
    out=[]
    for t in F.tags('Z30_*'):
        try: rows=E.series(t)
        except Exception: continue
        outs,w=E.run_watch(rows,'cons')
        for o in outs[2:]:
            if o['p'] is None or o['f']['k']<4: continue
            out.append((t,o['f']['k'],[None if x is None else round(x[0],2) for x in o['p']],[round(float(x),2) for x in o['truth_rel']]))
    return out
def warnings():
    res=[]
    for pat in ['A30_8_*','A15_3_*','AR*','NEW_*','Z30_*','H_*','EV*','TUBE_*','NOCT_*','NOISE8_*']:
        for t in F.tags(pat):
            try: rows=E.series(t)
            except Exception: continue
            if len(rows)<4: continue
            w=agewatch.Watch(rows[0]['nz'])
            for k,r in enumerate(rows):
                f=r['f']
                if k>=3 and w.xref is not None and w.post():
                    try: tp=float(np.max(aw.load_trace(os.path.join(E.TR,f"{t}_s{f['series']}_f{k}.csv"))['sp']))
                    except Exception: tp=None
                    if tp:
                        short=(min(f['cone'])<=-0.35) or (not f['fin'] and not f['stop'])
                        pr={m:W.predict_short(w,tp,m) for m in ('best2','last','trend')}
                        res.append((t,k,{m:(None if v is None else round(v,1)) for m,v in pr.items()},short,round(min(f['cone']),2),f['ev_lid'] if 'ev_lid' in f else f.get('lid',0),f['stop']))
                w.add(r['zd'],r['flags'])
    return res
if __name__=='__main__':
    which=sys.argv[1]
    if which=='fa':
        for k,v in false_alarms().items(): print(k,dict(v))
    if which=='aging':
        for k,v in sorted(aging().items()):
            e=np.array([x[0] for x in v]); print(k,'n',len(e),'mean err %+.3f  mean|err| %.3f  p90|err| %.3f  mean shown %.3f truth %.3f'%(e.mean(),np.abs(e).mean(),np.percentile(np.abs(e),90),np.mean([x[1] for x in v]),np.mean([x[2] for x in v])))
    if which=='zone':
        for r in zone_alone(): print(r)
    if which=='warn':
        r=warnings()
        for m in ('best2','last','trend'):
          for thr in (0.0,30.0):
            g=lambda x: (x[2][m] or 0.0)
            tp=sum(1 for x in r if g(x)>thr and x[3]); fp=sum(1 for x in r if g(x)>thr and not x[3]); fn=sum(1 for x in r if g(x)<=thr and x[3]); tn=sum(1 for x in r if g(x)<=thr and not x[3])
            print('%s: warn if predicted short >%g C: hits %d false alarms %d misses %d quiet-and-fine %d  (n=%d)'%(m,thr,tp,fp,fn,tn,len(r)))
        json.dump(r,open(os.path.join(DATA,'warning_cases.json'),'w'))
