import sys; sys.path.insert(0,'.')
import numpy as np
from fitport import exp_fit, stationary
import sd as SD
SDALL=SD.build()      # fraction on, sample m ends at abs 10(m+1)-40
TAMB=23.2; TT=948.5
def conv_lag(tau,n):
    lag=60
    want=int(np.ceil(0.1*tau/10.0))
    if want>lag: lag=n//2 if want>n//2 else want
    return lag
def zfit(y,floor=1000.0):
    """port of az_ws_dwell_fit_range: returns dict ok, st, conv, u, wm"""
    y=np.asarray(y,float); n=len(y)
    F=exp_fit(y,10.0)
    if F is None or not F['u']>0: return dict(ok=False,st=False,conv=False,u=np.nan,wm=np.nan)
    st=stationary(y,10.0,F['tau'],max(floor,1000.0))
    lag=conv_lag(F['tau'],n); conv=False
    if n-lag>=8:
        A=exp_fit(y[:n-lag],10.0)
        conv=(A is not None) and (not A['edge']) and (not F['edge']) and abs(A['u']-F['u'])<=0.02*abs(F['u'])
    t=max(max(floor,1000.0),F['tau']); w=int(np.ceil(.3*t/10.0))
    wm=y[n-w:].mean() if (st and w>=6 and 2*w<=n) else np.nan
    return dict(ok=True,st=bool(st),conv=bool(conv),u=F['u'],wm=wm,tau=F['tau'])
def trend_pct(y):
    n=len(y); j=np.arange(n)-0.5*(n-1)
    ex=(j*y).sum()/(j*j).sum()/10.0*7200.0
    return 100*ex/y.mean(), abs(ex)<=0.03*y.mean(), abs(ex)<=0.02*y.mean()
def store(m_start):
    """dwell store samples from sample index m_start (the first of the 30 pre-loaded)"""
    return SDALL[:,m_start:m_start+1440]
def check(Y,n,second=True,D2=720,W=360,fl=0.03):
    """Y: (3,>=n) store. Returns dict(today=bool,u_today,second=bool,u_second,per-zone info)"""
    zs=[zfit(Y[z,:n]) for z in range(3)]
    soaked=[z['ok'] and z['st'] and z['conv'] for z in zs]
    res=dict(n=n,zs=zs,today=all(soaked),u=[z['u'] for z in zs])
    res['second']=False; res['u2']=None; res['tr']=[None]*3
    if not res['today'] and second and n>=D2 and n>=2*W:
        ok=True; u2=[]; tr=[]
        for z in range(3):
            if soaked[z]: u2.append(zs[z]['u']); tr.append(None); continue
            y=Y[z,n-W:n]; zw=zfit(y); t,f3,f2=trend_pct(y)
            tr.append(round(t,1))
            if not (f3 and zw['ok'] and zw['st'] and zw['conv']): ok=False; u2.append(np.nan)
            else: u2.append(zw['u'])
        res['second']=ok; res['u2']=u2; res['tr']=tr
    return res
