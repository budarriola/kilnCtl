import csv, numpy as np, datetime as dt
def load(p='C:/wt/logtune_scratch/series.csv'):
    R=list(csv.DictReader(open(p)))
    def f(x):
        if x in ('',None): return np.nan
        if x=='True': return 1.0
        if x=='False': return 0.0
        try: return float(x)
        except: return np.nan
    cols=['t','flags','seg','target']+[f'z{z}_{k}' for z in range(3) for k in ('act','corr','duty','on','pidi','ct')]+['ch1','ch2','safety','encl','power','lock','kpe']
    D={c:np.array([f(r[c]) for r in R]) for c in cols}
    D['phase']=np.array([r['phase'] for r in R])
    return D
def ts(D,h,m=0,day=26):  # UTC dec day h:m -> epoch
    return dt.datetime(2026,12,day,h,m,tzinfo=dt.timezone.utc).timestamp()
