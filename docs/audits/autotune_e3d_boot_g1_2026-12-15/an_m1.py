import collections,math,sys
def parse(path):
    runs=[]
    for l in open(path):
        if not l.startswith('RUN'): continue
        f=l.strip().split(',')
        r={'preset':f[2],'seed':int(f[3])}
        i=6
        for x in f[6:]:
            if '=' in x:
                k,v=x.split('=',1); r[k]=v; last=k
            else:
                r.setdefault(last+'_x',[]).append(x)  # trailing list entries of g1/g3
        g1=[int(r['g1'])]+[int(x) for x in r['g1_x']]; g3=[int(r['g3'])]+[int(x) for x in r['g3_x']]
        r['g1v']=g1; r['g3v']=g3
        runs.append(r)
    return runs
def fl(r,k):
    try: return float(r[k])
    except: return float('nan')
def mean(v):
    v=[x for x in v if x==x]; return sum(v)/len(v) if v else float('nan')
def pct(v,p):
    v=sorted(x for x in v if x==x)
    return v[int(round(p*(len(v)-1)))] if v else float('nan')
PH=['candle','cand_hold','ramp1','cp_hold','climb','dwell']
def summ(runs):
    n=len(runs)
    s={}
    s['n']=n
    s['tripped']=sum(1 for r in runs if r['trip']!='0')
    s['g1_first']=sum(1 for r in runs if r['trip']=='1'); s['g3_first']=sum(1 for r in runs if r['trip']=='3')
    s['g1_any']=[sum(1 for r in runs if r['g1v'][p]>0) for p in range(6)]
    s['g3_any']=[sum(1 for r in runs if r['g3v'][p]>0) for p in range(6)]
    s['other']=s['tripped']-s['g1_first']-s['g3_first']
    s['rms']=mean([fl(r,'rms') for r in runs])
    s['reach']=mean([fl(r,'reach') for r in runs])
    ov=[fl(r,'over_ema') for r in runs]; un=[fl(r,'dip') for r in runs]
    s['over']=(mean(ov),pct(ov,.9),max([x for x in ov if x==x] or [float('nan')]))
    s['dip']=(mean(un),pct(un,.9),max([x for x in un if x==x] or [float('nan')]))
    eo=[fl(r,'end_over') for r in runs]; eu=[fl(r,'end_under') for r in runs]
    s['end_over']=(mean(eo),pct(eo,.9)); s['end_under']=(mean(eu),pct(eu,.9))
    st=[fl(r,'settle_min') for r in runs]
    s['settled']=sum(1 for x in st if x>=0)
    s['settle_med']=pct([x for x in st if x>=0],.5)
    s['test_stop']=sum(1 for r in runs if r['test_stop']=='1'); s['climb_to']=sum(1 for r in runs if r['climb_to']=='1')
    s['fired']=sum(1 for r in runs if r['fired']=='1')
    s['dwell_min']=mean([fl(r,'dwell_min') for r in runs])
    return s
if __name__=='__main__':
    cands=sys.argv[1:] or ['d','c0','c5','a','b']
    for ra in (0,1):
        print('RA',ra)
        for c in cands:
            runs=parse(f'out/m1_{c}_ra{ra}.txt'); s=summ(runs)
            print(f" {c:4s} n={s['n']} tripped={s['tripped']} (g1 {s['g1_first']} g3 {s['g3_first']} oth {s['other']}) g1/phase {s['g1_any']} g3/phase {s['g3_any']} rms={s['rms']:.2f} reach={s['reach']:.3f} over m/p90/max={s['over'][0]:.2f}/{s['over'][1]:.2f}/{s['over'][2]:.2f} dip={s['dip'][0]:.2f}/{s['dip'][1]:.2f}/{s['dip'][2]:.2f} end_o={s['end_over'][0]:.2f} end_u={s['end_under'][0]:.2f} settled={s['settled']} med={s['settle_med']:.0f} tstop={s['test_stop']} cto={s['climb_to']} fired={s['fired']} dwell={s['dwell_min']:.0f}")
