from pipe import *
import json, sys
KMAX=1355.0
def today_c(y,floor=1000.0,hold_tau=0.0):
    """port of the engine's per-zone dwell acceptance on real C fits: returns dict"""
    y=np.asarray(y,float); n=len(y)
    if n<8: return None
    ok,f=fit_exp(y)
    if not ok or not f.u_inf>0: return None
    fl=max(floor,hold_tau,1000.0)
    a,p=arr(y)
    st=bool(L.aaz_stationary(p,n,10.0,f.tau_s,fl))
    lag=conv_lag(f.tau_s,n,60,0.1)
    cv=bool(L.aaz_exp_fit_converged_with(p,n,lag,10.0,0.02,C.byref(f)))
    t=max(fl,f.tau_s); w=int(np.ceil(.3*t/10.0)); wm=float(y[n-w:].mean()) if 2*w<=n else float('nan')
    acc=False; uh=f.u_inf
    if st and cv: acc=True
    elif st and abs(wm-f.u_inf)<=0.03*wm: acc=True; uh=0.5*(wm+f.u_inf)
    return dict(acc=acc,u=uh,fit=f.u_inf,tau=f.tau_s,edge=bool(f.at_edge),st=st,conv=cv,wm=wm)
def build(start,end,smooth=30,mode='on',z=0):
    g=grid(start-10.0*smooth,end)
    return ser(g,z,smooth,mode)[smooth:][:1440]
CPC={}
def cp(smooth,mode):
    k=(smooth,mode)
    if k not in CPC: CPC[k]=checkpoint(smooth,mode)
    return CPC[k]
TAN=[600.,655.,630.]  # mid of tangent range (575-593,651-660,623-638)
def result(us,smooth=30,mode='on',tan=TAN,label=''):
    c=cp(smooth,mode); out=[]; mean=np.mean(us)
    span=max(T_TEST,0.85*KMAX)-TAMB
    for z in range(3):
        u=us[z]; K=(T_TEST-TAMB)/u; w=u/mean
        kp_=c[z]['kprime']; tau=K/kp_
        lm=Loss(); okl=L.aaz_loss_two_point(TAMB,T_CP,c[z]['u_cp'],T_TEST,u,C.byref(lm))
        Lp=max(0.25*tan[z],90.0); tc=max(Lp,0.034*tau); kp=tau/(K*(tc+Lp)); Ti=max(8*Lp,0.3*tau)
        out.append(dict(zone=z,u=u,K=K,w=w,kprime=kp_,tau=tau,alpha=lm.alpha if okl else None,beta=lm.beta if okl else None,two_point=bool(okl),L_tan=tan[z],L_use=Lp,Kp=kp,Ti=Ti,Ki=kp/Ti,loop=kp*K,kp_span=kp*span,ff_L=0.25*tan[z]+60.0,u_cp=c[z]['u_cp']))
    return out
def run(start,end,smooth=30,mode='on',window=None,label=''):
    cpr=cp(smooth,mode); htau=max(r['tau_cp'] for r in cpr)
    res=[]
    for z in range(3):
        u=build(start,end,smooth,mode,z)
        r=today_c(u,1000.0,htau); r['n']=len(u)
        if window:
            r['win']=today_c(u[-window*6:],1000.0,htau)
        res.append(r)
    return res
if __name__=='__main__':
    U=lambda h,m,d=26: ts(D,h,m,d)
    scen={
     'A_full_0824_1226':(U(8,24),U(12,26)),
     'B_0824_1041':(U(8,24),U(10,41)),
     'C_0824_1124':(U(8,24),U(11,24)),
     'D_1000_1150':(U(10,0),U(11,50)),
     'E_0824_1150':(U(8,24),U(11,50)),
     'F_1000_1124':(U(10,0),U(11,24)),
    }
    for sm in (6,30,60):
      for nm,(a,b) in scen.items():
        r=run(a,b,sm,'on',window=60 if nm.startswith(('B','C')) else None)
        print(sm,nm,[ (round(x['u'],3),round(x['fit'],3),int(x['tau']),x['acc'],x['st'],x['conv']) for x in r], [ (round(x['win']['u'],3),x['win']['acc']) if x.get('win') else None for x in r])
