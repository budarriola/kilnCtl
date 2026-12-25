"""Predict relay-on fraction from commanded duty under heater_output.c rule (on_ms=trunc(duty*60000); <10000 -> 0)."""
import sys, pandas as pd, numpy as np
df=pd.read_csv(sys.argv[1]); out=[]
df['min']=df.elapsed_s/60
for z in range(3):
    d=df[[f'z{z}_duty',f'z{z}_relay_on','min']].dropna(); d.columns=['duty','on','min']
    d['on']=d.on.astype(str).str.lower().isin(['true','1'])
    d['pred']=np.where(np.floor(d.duty*60000)>=10000,d.duty,0.0)
    d['pred_naive']=d.duty
    for lo,hi in [(0,70),(90,150),(160,600)]:
        g=d[(d['min']>=lo)&(d['min']<hi)]
        out.append(dict(zone=z,min_from=lo,min_to=hi,n=len(g),mean_duty=round(g.duty.mean(),3),pred_rule=round(g.pred.mean(),3),obs_on=round(g.on.mean(),3),frac_polls_duty_ge_1_6=round((g.duty>=1/6).mean(),3)))
r=pd.DataFrame(out); r.to_csv(sys.argv[2]+'/predicted_vs_observed.csv',index=False); print(r.to_string())
