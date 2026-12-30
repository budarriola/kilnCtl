from load import *; from fit import *
import sys
R=load(); S=[r for r in R if r['at']=='dwell']
tl=lambda r:(r['t']-dt.timedelta(hours=8))
T=np.array([r['T'] for r in S]); D=np.array([r['D'] for r in S]); raw0=np.array([r['raw'][0] for r in S])
N=len(S); i_dw=[i for i,r in enumerate(S) if r['t']>=dt.datetime(2026,12,26,8,24,0)][0]
# disturbance mask for top (zone 0): 5 min mean |step| > 1.4 C -> flagged, plus 2 min margin
st=np.abs(np.diff(raw0,prepend=raw0[0]))
ma=np.convolve(st,np.ones(30)/30,'same')
bad=ma>1.4
bad=np.convolve(bad,np.ones(25),'same')>0
mask=np.ones((N,3),bool); mask[:,0]=~bad
KP=np.array([2.5,1.9,0.73])/60.0  # C/s per duty (regressed on this dwell, see q2 text)
def slope_s(y,m):
    x=np.arange(len(y))*10.0
    if m.sum()<10: return np.nan
    return np.polyfit(x[m],y[m],1)[0]
def hb(z,a,b,kp=None,off=True):
    kp=KP[z] if kp is None else kp
    m=mask[a:b,z]
    if m.sum()<0.5*(b-a): return np.nan
    u=D[a:b,z][m].mean(); sl=slope_s(T[a:b,z],m); tm=T[a:b,z][m].mean()
    dudt=1.4*u/(948.5-23.0)
    return u-sl/kp+(dudt*(948.5-tm) if off else 0)
def mean_last(z,b,w,robust=False):
    a=max(0,b-w); m=mask[a:b,z] if robust else np.ones(b-a,bool)
    return D[a:b,z][m].mean() if m.sum()>3 else np.nan
# reference: heat balance over last 40 min with robust mask, k' +-50 %
ref={}
for z in range(3):
    vals=[hb(z,N-240,N,KP[z]*f) for f in (.5,1,1.5)]
    ref[z]=(vals[1],min(vals),max(vals),mean_last(z,N,120,True),mean_last(z,N,180,True))
    print('ref z%d hb40 %.4f (k 0.5x..1.5x: %.4f..%.4f)  mean20 %.4f mean30 %.4f'%(z,vals[1],min(vals),max(vals),mean_last(z,N,120,True),mean_last(z,N,180,True)))
import json
json.dump({str(k):v for k,v in ref.items()},open('ref.json','w'))

def exp_lsq_m(y,m,dt_,tau):
    n=len(y); idx=np.arange(n)[m]; v=y[m]; ym=v.mean(); v=v-ym
    r=np.exp(-dt_/tau); e=r**idx
    se=e.sum();see=(e*e).sum();sey=(e*v).sum();sy=v.sum();syy=(v*v).sum();k=len(v)
    det=k*see-se*se
    if not det>1e-12*k*see: return np.inf,0
    u=(see*sy-se*sey)/det; b=(k*sey-se*sy)/det
    return max(syy-u*sy-b*sey,0),u+ym
def fit_m(y,m):
    n=len(y); lo=5.;hi=4*n*10.;g=48
    taus=lo*(hi/lo)**(np.arange(g)/(g-1))
    ss=[exp_lsq_m(y,m,10.,t)[0] for t in taus]; b=int(np.argmin(ss))
    return exp_lsq_m(y,m,10.,taus[b])[1],taus[b]
refv={z:0.5*(ref[z][3+0]+ref[z][0]) for z in range(3)}
ref_lo={z:min(ref[z][1],ref[z][3],ref[z][4]) for z in range(3)}; ref_hi={z:max(ref[z][2],ref[z][3],ref[z][4]) for z in range(3)}
print('reference used (mid of mean20-robust and hb40):',{z:round(refv[z],4) for z in range(3)},' range',{z:(round(ref_lo[z],4),round(ref_hi[z],4)) for z in range(3)})
rows=[]
for tmin in range(30,int(N/6)+1,10):
    b=tmin*6
    if b>N: break
    r=dict(t=tmin,clock=tl(S[b-1]).strftime('%H:%M'))
    for z in range(3):
        r['mean20_%d'%z]=mean_last(z,b,120); r['mean30_%d'%z]=mean_last(z,b,180)
        r['rmean20_%d'%z]=mean_last(z,b,120,True); r['rmean30_%d'%z]=mean_last(z,b,180,True)
        r['hb20_%d'%z]=hb(z,max(0,b-120),b); r['hb30_%d'%z]=hb(z,max(0,b-180),b)
        a=max(i_dw,0)
        if b-a>=60:
            F=today(D[a:b,z]); r['today_%d'%z]=F['u'] if F else np.nan; r['acc_%d'%z]=bool(F and F['acc'])
        if b>=60:
            F=today(D[:b,z]); r['todayA_%d'%z]=F['u'] if F else np.nan
            u,tau=fit_m(D[:b,z],mask[:b,z]); r['rfit_%d'%z]=u
    rows.append(r)
import csv
keys=sorted({k for r in rows for k in r},key=lambda k:(k not in('t','clock'),k))
with open('q2_series.csv','w',newline='') as f:
    w=csv.DictWriter(f,keys); w.writeheader(); [w.writerow(r) for r in rows]
est=['today','todayA','mean20','mean30','rmean20','rmean30','hb20','hb30','rfit']
print('first time (min since arrival 10:24 PM; clock) after which estimator stays within tol of reference to end of log')
for z,nm in enumerate(['top','middle','bottom']):
    for e in est:
        out=[]
        for tol in (.02,.05,.10):
            ok=[(abs(r.get('%s_%d'%(e,z),np.nan)/refv[z]-1)<=tol) for r in rows]
            # last index failing
            k=None
            for i in range(len(rows)-1,-1,-1):
                if not ok[i]: k=i;break
            if k is None: out.append('%d'%rows[0]['t'])
            elif k==len(rows)-1: out.append('never')
            else: out.append('%d(%s)'%(rows[k+1]['t'],rows[k+1]['clock']))
        print(nm,e,out)
# acceptance by today's rule from actual dwell start
for z in range(3):
    a=[r['t'] for r in rows if r.get('acc_%d'%z)]
    print('today acc zone',z,'first acc at',a[:1], 'accepted at last row' , rows[-1].get('acc_%d'%z))
