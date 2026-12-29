import numpy as np, re, glob, os
def load_trace(p):
    with open(p) as f:
        h=f.readline().strip().split(',')
    a=np.genfromtxt(p,delimiter=',',skip_header=1)
    return {k:a[:,i] for i,k in enumerate(h)}
def load_fires(path):
    out=[]
    for l in open(path):
        if l.startswith('AWFIRE') and 'REFUSED' not in l:
            m=re.search(r'tag (\S+) series (\d+) k (\d+) prof "([^"]*)" ctotx ([\d.]+) supply ([\d.]+) loss ([\d.]+) lossz (-?\d+) ev_bias ([\d.-]+) ev_drop (\d) ev_lid ([\d.]+) ev_stop (\d+) hours ([\d.]+) finished (\d) faulted (\d) trips (\d+) cone (.*?) K_before (.*?)(?: applied (.*))?$',l.rstrip())
            g=m.groups()
            out.append(dict(tag=g[0],series=int(g[1]),k=int(g[2]),prof=g[3],ctotx=float(g[4]),supply=float(g[5]),loss=float(g[6]),lossz=int(g[7]),bias=float(g[8]),drop=int(g[9]),lid=float(g[10]),stop=int(g[11]),hours=float(g[12]),fin=int(g[13]),fault=int(g[14]),trips=int(g[15]),cone=[float(x) for x in g[16].split()],kb=[float(x) for x in g[17].split()],applied=[float(x) for x in (g[18] or '').split()]))
    return out

from scipy.optimize import nnls
TA=20.0
def windows(d, z, W=30, ncol=None):
    """W samples of 10 s per window. returns arrays T, dT/dt, u, ct, sp per window"""
    r=d['r%d'%z]; on=d['on%d'%z]; ct=d['ct%d'%z]; t=d['t']; sp=d['sp']
    n=(len(t)//W)
    out=[]
    for i in range(n):
        s=slice(i*W,(i+1)*W)
        dt=t[s][-1]-t[s][0]
        if dt<=0: continue
        out.append((t[s].mean(), r[s].mean(), (r[s][-3:].mean()-r[s][:3].mean())/(dt-20), on[s].mean(), ct[s].mean(), sp[s].mean(), sp[s][-1]-sp[s][0], d['state'][s].min()))
    return np.array(out)
def feats(T):
    return np.stack([(T-TA)/1000.0, (T**4-TA**4)/1e12],axis=-1)
def fit_free(w, tmin=100.0):
    m=(w[:,1]>=tmin)
    A=np.column_stack([feats(w[m,1]), w[m,2]*1000.0]); y=w[m,3]
    x,res=nnls(A,y); return x, np.sqrt(np.mean((A@x-y)**2))

# ---------------- estimator (prototype of the firmware computation) ----------------
W_S=300.0   # window length
def zone_windows(d, nz, W=30):
    """per-window arrays for all zones: t, T[z], Tdot[z], u[z], ct[z], valid(window)"""
    t=d['t']; n=len(t)//W
    R=np.stack([d['r%d'%z] for z in range(nz)],1); U=np.stack([d['on%d'%z] for z in range(nz)],1); C=np.stack([d['ct%d'%z] for z in range(nz)],1)
    sp=d['sp']; st=d['state']
    rows=[]
    for i in range(n):
        s=slice(i*W,(i+1)*W)
        dt=t[s][-1]-t[s][0]
        k=5
        T=R[s].mean(0)
        if SLOPE_LSQ:
            tt=t[s]-t[s].mean(); Td=(tt[:,None]*(R[s]-T)).sum(0)/(tt*tt).sum()
        else: Td=(R[s][-k:].mean(0)-R[s][:k].mean(0))/(dt-(k-1)*10.0)
        spd=abs(sp[s][-1]-sp[s][0])/dt
        # a window with a reading step (tc drop, spike) has a large jump between neighbouring samples
        jump=np.abs(np.diff(R[s],axis=0)).max()
        rows.append(dict(rt=(max(d['rt%d'%z][s].max() for z in range(nz))>0) or d['inj'][s].max()>0,t=t[s].mean(),T=T,Td=Td,u=U[s].mean(0),ct=C[s].mean(0),sp=sp[s].mean(),spd=spd,jump=jump,state=st[s].min(),ustd=U[s].std(0)))
    return rows
def fit_firing(d, nz, tmin=100.0, coupling=False, robust=True, tmax=1e9):
    rows=zone_windows(d,nz)
    out={}
    out['tc_lost']=bool(any(r['rt'] for r in rows))
    for z in range(nz):
        T=np.array([r['T'][z] for r in rows]); Td=np.array([r['Td'][z] for r in rows]); u=np.array([r['u'][z] for r in rows])
        jump=np.array([r['jump'] for r in rows]); state=np.array([r['state'] for r in rows])
        rt=np.array([r['rt'] for r in rows]); rtp=rt.copy(); rtp[1:]|=rt[:-1]; rtp[2:]|=rt[:-2]
        m=(T>=tmin)&(T<=tmax)&(jump<JUMP)&(state==1)&(~rtp)
        cols=[(T-TA)/1000.0, Td*1000.0]
        if coupling and nz>1:
            Tn=np.array([np.mean([r['T'][j] for j in range(nz) if j!=z]) for r in rows]); cols.append((Tn-T)/1000.0)
        A=np.column_stack(cols)[m]; y=u[m]
        if m.sum()<20 or (T[m].max()-T[m].min())<400: out[z]=None; continue
        w=np.ones(len(y))
        for it in range(6 if robust else 1):
            x,_=nnls(A*w[:,None],y*w) if not coupling else (np.linalg.lstsq(A*w[:,None],y*w,rcond=None)[0],0)
            r=y-A@x; s=1.4826*np.median(np.abs(r))+1e-3
            w=np.sqrt(np.minimum(1.0,1.5*s/np.maximum(np.abs(r),1e-9)))
        out[z]=dict(a=x[0],b=x[1],g=(x[2] if coupling else 0.0),rms=float(np.sqrt(np.mean(r**2))),n=int(m.sum()),Tmax=float(T[m].max()))
    return out

# ---- variants ----
KN=np.arange(200.0,1400.0,100.0)
TAU_W=5400.0
USE_WALL=False
SEL="unsat"
JUMP=4.0
TDMAX=0.02
SLOPE_LSQ=True
UMAX=0.97
def hat(T):
    """piecewise-linear basis on knots KN"""
    T=np.clip(T,KN[0],KN[-1]); B=np.zeros((len(T),len(KN)))
    i=np.clip(np.searchsorted(KN,T)-1,0,len(KN)-2); f=(T-KN[i])/(KN[i+1]-KN[i])
    B[np.arange(len(T)),i]=1-f; B[np.arange(len(T)),i+1]=f
    return B
def zone_data(d,nz,tmin=300.0,tmax=1e9,sdmax=None):
    rows=zone_windows(d,nz); 
    rt=np.array([r['rt'] for r in rows]); rtp=rt.copy(); rtp[1:]|=rt[:-1]; rtp[2:]|=rt[:-2]
    jump=np.array([r['jump'] for r in rows]); state=np.array([r['state'] for r in rows])
    out={'tc_lost':bool(rt.any())}
    for z in range(nz):
        T=np.array([r['T'][z] for r in rows]); Td=np.array([r['Td'][z] for r in rows]); u=np.array([r['u'][z] for r in rows])
        m0=(T>=tmin)&(T<=tmax)&(jump<JUMP)&(state==1)&(~rtp)
        m=m0&(u<UMAX) if SEL=='unsat' else m0&(np.abs(Td)<=TDMAX)   # 'slow': windows chosen by their rate only (never by the duty), so the fit is not biased by throwing away the full-power windows
        Tw=np.zeros(len(T)); Tw[0]=T[0]
        for i in range(1,len(T)): Tw[i]=Tw[i-1]+(T[i]-Tw[i-1])*(1.0-np.exp(-300.0/TAU_W))
        out[z]=dict(T=T[m],Td=Td[m],u=u[m],Tw=Tw[m],sat=(float(np.mean(u[m0]>=UMAX)) if m0.any() else 1.0) if SEL=='unsat' else (float(np.mean(u[m]>=UMAX)) if m.any() else 1.0))
    return out
