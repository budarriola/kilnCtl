from prep import *; from aaz import *
import math
T_TEST=948.5; T_CP=717.2
TAMB=23.8   # mean of the three first readings (23.1, 25.1, 23.2); engine value not logged
def ser(g,z,smooth=30,mode='on'):
    on=zs(f'z{z}_on',g) if mode=='on' else np.clip(zs(f'z{z}_ct',g)/{0:13.4,1:13.9,2:14.5}[z],0,1)
    c=np.cumsum(np.insert(on,0,0)); n=np.arange(1,len(on)+1); k=np.minimum(n,smooth)
    return (c[n]-c[n-k])/k
def fit_exp(u):
    a,p=arr(u); o=Fit(); ok=L.aaz_exp_fit(p,len(a),10.0,0.0,C.byref(o)) if hasattr(L,'aaz_exp_fit') else False
    return ok,o
L.aaz_exp_fit.argtypes=[dp,C.c_int,C.c_double,C.c_double,C.POINTER(Fit)]; L.aaz_exp_fit.restype=C.c_bool
L.aaz_stationary.argtypes=[dp,C.c_int,C.c_double,C.c_double,C.c_double]
def checkpoint(smooth=30,mode='on'):
    t0=ts(D,3,3,26); t1=ts(D,3,55,26)+40
    g=grid(t0,t1); out=[]
    # ramp window: the 10 min before the hold
    gw=grid(t0-600,t0)
    res=[]
    for z in range(3):
        u=ser(grid(t0-3600,t1),z,smooth,mode)[-len(g):]
        ok,f=fit_exp(u)
        # hold tau floor: edge tau included
        uw=ser(grid(t0-3600,t0),z,smooth,mode)[-60:]
        tw=zs(f'z{z}_act',gw)
        kp=C.c_double(); r=C.c_double()
        a1,p1=arr(tw); a2,p2=arr(uw)
        okk=L.aaz_kprime(p1,p2,60,10.0,f.u_inf,T_CP,0.0,C.byref(r),C.byref(kp),None)
        res.append(dict(z=z,u_cp=f.u_inf,tau_cp=f.tau_s,edge=f.at_edge,ok=bool(ok),kp_ok=bool(okk),kprime=kp.value,rate=r.value,u_win=float(uw.mean()),t_win=float(tw.mean()),last10=float(u[-60:].mean())))
    return res
def tangent_l():
    g=grid(ts(D,21,44,25)+2,ts(D,21,44,25)+2+900)
    L.aaz_tangent_l.argtypes=[dp,C.c_int,C.c_double,C.c_double,C.c_int,dp,dp]; L.aaz_tangent_l.restype=C.c_bool
    out=[]
    for z in range(3):
        x=zs(f'z{z}_act',g)[:90].copy()
        a,p=arr(x); l=C.c_double(); s=C.c_double()
        ok=L.aaz_tangent_l(p,90,10.0,float(a[0]),6,C.byref(l),C.byref(s))
        out.append((bool(ok),l.value,s.value))
    return out
if __name__=='__main__':
    for sm in (6,30,60):
        print('smooth',sm); 
        for r in checkpoint(sm): print('  ',{k:(round(v,4) if isinstance(v,float) else v) for k,v in r.items()})
    print('tangent',tangent_l())
