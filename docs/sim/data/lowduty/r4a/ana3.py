import pandas as pd,numpy as np,glob,re,sys
from ana2 import ROWS,load,zones
def stat(d):
    nz=zones(d); a=1/300.0
    # hold start = first tick with |sp0-1105|<0.01 (as e3q)
    t0=d.t[(abs(d.sp0-1105.0)<0.01)].iloc[0]
    out={}
    ema={}
    m=d[[f'meas{z}' for z in nz]].values; sp=d[[f'sp{z}' for z in nz]].values
    e=np.zeros_like(m); e[0]=m[0]
    for i in range(1,len(m)): e[i]=e[i-1]+a*(m[i]-e[i-1])
    err=e-sp
    h=(d.t>=t0).values
    tin=d.t.values-t0
    over=err[h].max(); k=np.unravel_index(np.argmax(np.where(h[:,None],err,-1e9)),err.shape)
    bad=(np.abs(err)>2.0).any(axis=1)&h
    lb=tin[bad].max() if bad.any() else -1
    # excursion intervals
    iv=0; prev=False
    for b in bad:
        if b and not prev: iv+=1
        prev=b
    return dict(hold_t0=t0,over=over,t_over=tin[k[0]],zone_over=k[1],last_bad=lb,hold_len=tin[-1],n_iv=iv, p2p_late=[float(m[:,j][tin>=0.5*7200].max()-m[:,j][tin>=0.5*7200].min()) for j in range(len(nz))])
if __name__=='__main__':
    for name,pr,tag,seed,rM,rO in ROWS:
        for who,run in (('M1',rM),('ORC',rO)):
            for m in 'cn':
                s=stat(load(pr,m,run))
                print(f'{name:28s} {who:3s} {"carry" if m=="c" else "nocarry":7s} over {s["over"]:.3f} at hold+{s["t_over"]:.0f}s (z{s["zone_over"]}) last_bad {s["last_bad"]:.0f}s of {s["hold_len"]:.0f}s, {s["n_iv"]} out-of-band intervals, hold start t={s["hold_t0"]}, late p2p {["%.2f"%x for x in s["p2p_late"]]}')
