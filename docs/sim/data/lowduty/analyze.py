"""LOWDUTY analysis. usage: python analyze.py <readings.csv> <outdir>. Derived tables only."""
import sys, math, collections
import pandas as pd, numpy as np
src, out = sys.argv[1], sys.argv[2]
df = pd.read_csv(src)
df['t'] = pd.to_datetime(df.time_iso)
df['min'] = (df.t - df.t.iloc[0]).dt.total_seconds()/60
bands=[0,.05,.1,.15,1/6,.2,.3,.5,.8,1.0001]
def wilson(k,n,z=1.96):
    if n==0: return (float('nan'),)*2
    p=k/n; d=1+z*z/n; c=(p+z*z/2/n)/d; h=z*math.sqrt(p*(1-p)/n+z*z/4/n/n)/d
    return c-h,c+h
rows=[];blk=[]
for z in range(3):
    d=df[[f'z{z}_duty',f'z{z}_relay_on','min',f'z{z}_amps','run_state']].copy()
    d.columns=['duty','on','min','amps','rs']
    d=d.dropna(subset=['duty'])
    d['on']=d.on.astype(str).str.lower().isin(['true','1','1.0'])
    d['band']=pd.cut(d.duty,bands,right=False)
    for b,g in d.groupby('band',observed=True):
        n=len(g);k=int(g.on.sum());lo,hi=wilson(k,n)
        rows.append(dict(zone=z,band=str(b),polls=n,mean_duty=round(g.duty.mean(),3),on_frac=round(k/n,3),ci_lo=round(lo,3),ci_hi=round(hi,3)))
    d['blk']=(d['min']//10).astype(int)*10
    for b,g in d.groupby('blk'):
        blk.append(dict(zone=z,min=b,polls=len(g),mean_duty=round(g.duty.mean(),3),on_frac=round(g.on.mean(),3)))
pd.DataFrame(rows).to_csv(out+'/duty_band_on_fraction.csv',index=False)
pd.DataFrame(blk).to_csv(out+'/block10_duty_vs_on.csv',index=False)
# phase drift: poll time mod 60 s
t=((df.t-pd.Timestamp('1970-01-01',tz='UTC'))//pd.Timedelta(seconds=1)).values
ph=t%60
print('poll phase (t mod 60) deciles:',np.percentile(ph,[0,10,25,50,75,90,100]).round(1))
print('phase histogram 6 bins:',np.histogram(ph,bins=6,range=(0,60))[0])
print('poll dt median/p5/p95',np.percentile(np.diff(t),[50,5,95]))
# amps while on, by 100 C band
cr=[]
for z in range(3):
    d=df[[f'z{z}_temp_c',f'z{z}_relay_on',f'z{z}_amps']].copy();d.columns=['T','on','a']
    d=d.dropna();d['on']=d.on.astype(str).str.lower().isin(['true','1'])
    d=d[d.on&(d.a>1)]
    d['band']=(d['T']//100*100).astype(int)
    for b,g in d.groupby('band'):
        cr.append(dict(zone=z,band_c=b,n=len(g),p05=round(g.a.quantile(.05),2),median=round(g.a.median(),2),p95=round(g.a.quantile(.95),2)))
pd.DataFrame(cr).to_csv(out+'/on_current_by_100c.csv',index=False)
print(pd.DataFrame(rows).to_string());print(pd.DataFrame(cr).to_string())

# phase of poll against the 60 s window, relative to elapsed_s
e=df.elapsed_s.values
print('elapsed mod 60 histogram (10 bins):',np.histogram(e%60,bins=10,range=(0,60))[0])
# polls per 60 s window phase drift: consecutive elapsed diffs
print('elapsed dt pctl',np.percentile(np.diff(e),[5,50,95]))
# 90-150 min stretch per zone
for z in range(3):
    m=(df['min']>=90)&(df['min']<150)
    d=df[m]
    print('z',z,'90-150: mean duty %.3f on %.3f n=%d'%(d[f'z{z}_duty'].mean(),d[f'z{z}_relay_on'].astype(str).str.lower().isin(['true','1']).mean(),len(d)),'duty pctl',d[f'z{z}_duty'].quantile([.1,.5,.9]).round(3).tolist())
# energy check: power_w vs relay-on sum
