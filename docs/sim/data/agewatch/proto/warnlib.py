import numpy as np, sys; sys.path.insert(0,r'C:\wt\agewatch_s')
import aw
U_AV=0.90   # duty the kiln can sustain with supply 5 percent low (power -10 percent) and a margin
def ell(x,T):
    """reference duty table at T, linear continuation beyond the knots with the slope of the top three knots (clipped at the knot range for the low end)"""
    T=float(T); k=aw.KN; v=x[:len(aw.KN)]
    if T<=k[-1]: return float(aw.hat(np.array([T]))[0]@v)
    sl=max(1e-6,(v[-1]-v[-3])/(k[-1]-k[-3])); return float(v[-1]+sl*(T-k[-1]))
def reach(x,s,u_av=U_AV):
    """highest temperature the zone can hold with duty u_av: s*ell(T)=u_av"""
    lo,hi=300.0,2000.0
    if s*ell(x,hi)<u_av: return hi
    for _ in range(40):
        m=0.5*(lo+hi)
        if s*ell(x,m)<u_av: lo=m
        else: hi=m
    return 0.5*(lo+hi)
def predict_short(w, Tp, mode='best2', u_av=U_AV):
    """before a start: from the reference table and the last valid firings, how many C short of the plan peak Tp the weakest measurable zone would be at
    u_av. 0 = not short. None = no prediction (no reference, or no zone measured).
    mode best2: the better duty need of the last two firings (the power display's rule); last: the last firing; trend: the last firing plus its rise over the one before."""
    vh=w.post()
    if w.xref is None or not vh: return None
    out=[]
    for z in range(w.nz):
        if w.xref[z] is None: continue
        ss=[h['s'][z] for h in vh if h['s'][z] is not None][-2:]
        if not ss: continue
        if mode=='best2': s_=min(ss)
        elif mode=='last': s_=ss[-1]
        else: s_=ss[-1]+(max(0.0,ss[-1]-ss[0]) if len(ss)>1 else 0.0)
        out.append(max(0.0,Tp-reach(w.xref[z],s_,u_av)))
    return max(out) if out else None
