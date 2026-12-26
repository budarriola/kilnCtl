import csv
R='C:/Users/budar/OneDrive/Desktop/kilnCtl/logs/kiln_runs/autotune_2026-12-25/readings.csv'
rows=list(csv.DictReader(open(R)))
t=[];c=[];r=[]
for x in rows:
    try: tt=float(x['elapsed_s']); cc=float(x['z1_duty']); rr=1.0 if x['z1_relay_on'] in('True','true','1') else 0.0
    except: continue
    t.append(tt);c.append(cc);r.append(rr)
def binmean(t0,t1,arr): 
    v=[a for tt,a in zip(t,arr) if t0<=tt<t1]; return sum(v)/len(v) if v else float('nan')
def slope(t0,t1,arr):
    xs=[(tt-t0)/3600 for tt in t if t0<=tt<t1]; ys=[a for tt,a in zip(t,arr) if t0<=tt<t1]
    n=len(xs); mx=sum(xs)/n; my=sum(ys)/n
    return sum((a-mx)*(b-my) for a,b in zip(xs,ys))/sum((a-mx)**2 for a in xs)
T0=38300
print('mid zone, 20-min bins from dwell start 38300 s: minute, commanded, relay-on fraction (10.8 s polls)')
for k in range(0,16):
    a=T0+k*1200; print(k*20, '%.4f %.4f'%(binmean(a,a+1200,c),binmean(a,a+1200,r)))
print('per-2h trend in %% of level (LS slope x2h / mean), window = last 60 min ending at m minutes')
for m in (100,120,150,170,190,210,240):
    e=T0+m*60; s=e-3600
    sc=slope(s,e,c)*2/binmean(s,e,c)*100; sr=slope(s,e,r)*2/binmean(s,e,r)*100
    print(m,'commanded %+.1f%%/2h  relay-on %+.1f%%/2h  (mean cmd %.3f, on %.3f)'%(sc,sr,binmean(s,e,c),binmean(s,e,r)))
