import csv, numpy as np, sys
sys.path.insert(0,'.'); import aw
base="logs/kiln_runs"  # run from the repository root
def load(run):
    rows=list(csv.DictReader(open(base+"/"+run+"/readings.csv")))
    def col(k):
        out=[]
        for r in rows:
            try: out.append(float(r[k]))
            except: out.append(np.nan)
        return np.array(out)
    return rows,col
def wins(run,z,W=300.0):
    rows,col=load(run)
    t=col('elapsed_s'); T=col(f'z{z}_temp_c'); u=col(f'z{z}_duty'); a=col(f'z{z}_amps'); rs=np.array([r['run_state']=='running' for r in rows])
    out=[]; i=0; n=len(t)
    t0=t[0]
    while i<n:
        j=i
        while j<n and t[j]-t[i]<W: j+=1
        if j>=n: break
        s=slice(i,j)
        if rs[s].all() and np.isfinite(T[s]).all() and np.isfinite(u[s]).all():
            dt=t[j-1]-t[i]; k=max(1,(j-i)//6)
            out.append((t[s].mean(),T[s].mean(),(T[s][-k:].mean()-T[s][:k].mean())/(dt*(1-1.0/6.0)),u[s].mean(),np.nanmean(a[s]) if np.isfinite(a[s]).any() else np.nan,0,0,0,np.nanstd(np.diff(T[s]))))
        i=j
    return np.array(out)
if __name__=="__main__":
    for run in ["autotune_2026-12-24","autotune_2026-12-25"]:
        for z in range(3):
            w=wins(run,z)
            if len(w)<10: print(run,z,'few',len(w)); continue
            m=w[:,1]>=100
            A=np.column_stack([aw.feats(w[m,1])[:,0], w[m,2]*1000.0]); y=w[m,3]
            from scipy.optimize import nnls
            x,_=nnls(A,y); r=y-A@x
            print(run,'z',z,'n',m.sum(),'Tmax %.0f'%w[:,1].max(),'a1 %.3f b %.4f rms %.3f'%(x[0],x[1],r.std()), 'noise T step %.2f'%np.nanmedian(w[:,8]))
