import numpy as np
def exp_lsq(y,dt,tau):
    n=len(y); ym=y.mean(); v=y-ym
    r=np.exp(-dt/tau); e=r**np.arange(n)
    se=e.sum(); see=(e*e).sum(); sey=(e*v).sum(); sy=v.sum(); syy=(v*v).sum()
    det=n*see-se*se
    if not det>1e-12*n*see: return np.inf,0,0
    u=(see*sy-se*sey)/det; b=(n*sey-se*sy)/det
    sse=max(syy-u*sy-b*sey,0)
    return sse,u+ym,b
def exp_fit(y,dt=10.0):
    y=np.asarray(y,float); n=len(y)
    if n<8: return None
    lo=.5*dt; hi=4*n*dt; g=64; ratio=(hi/lo)**(1/(g-1))
    taus=lo*ratio**np.arange(g)
    ss=[exp_lsq(y,dt,t)[0] for t in taus]; bi=int(np.argmin(ss))
    a=np.log(lo*ratio**max(bi-1,0)); c=np.log(lo*ratio**min(bi+1,g-1))
    gr=.6180339887498949
    x1=c-gr*(c-a); x2=a+gr*(c-a)
    f=lambda x:exp_lsq(y,dt,np.exp(x))[0]
    f1,f2=f(x1),f(x2)
    for _ in range(30):
        if f1<f2: c=x2;x2=x1;f2=f1;x1=c-gr*(c-a);f1=f(x1)
        else: a=x1;x1=x2;f1=f2;x2=a+gr*(c-a);f2=f(x2)
    tau=np.exp(x1 if f1<f2 else x2)
    if ss[bi]<=min(f1,f2): tau=taus[bi]
    s,u,b=exp_lsq(y,dt,tau)
    return dict(u=u,b=b,tau=tau,edge=(bi==g-1))
def stationary(y,dt,tau,floor):
    t=max(floor,tau); w=int(np.ceil(.3*t/dt)); n=len(y)
    if w<6 or 2*w>n: return False
    m1=y[n-2*w:n-w].mean(); m2=y[n-w:].mean()
    return abs(m2-m1)<.02*abs(m2)
def today(y,dt=10.0,floor=1000.0):
    """returns (ok, accepted, u_hold, info)"""
    y=np.asarray(y,float); n=len(y)
    F=exp_fit(y,dt)
    if F is None or not F['u']>0: return None
    st=stationary(y,dt,F['tau'],max(floor,1000.0))
    lag=max(60,int(np.ceil(.1*F['tau']/dt))); lag=min(lag,n//2) if lag>60 else lag
    conv=False
    if n-lag>=8:
        A=exp_fit(y[:n-lag],dt)
        conv=(A is not None) and not A['edge'] and not F['edge'] and abs(A['u']-F['u'])<=.02*abs(F['u'])
    t=max(max(floor,1000.0),F['tau']); w=int(np.ceil(.3*t/dt))
    wm=y[n-w:].mean() if 2*w<=n else np.nan
    uh=F['u']; acc=False
    if st and conv: acc=True
    elif st and abs(wm-F['u'])<=.03*wm: acc=True; uh=.5*(wm+F['u'])
    return dict(acc=acc,u=uh,fit=F['u'],tau=F['tau'],edge=F['edge'],st=st,conv=conv)
