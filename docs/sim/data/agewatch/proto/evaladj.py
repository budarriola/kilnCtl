import sys,glob,os; sys.path.insert(0,r'C:\wt\agewatch_s')
import aw, numpy as np
OUT=r'C:\wt\agewatch_s\out'
CASES=["heal","age8","age24","zone","newel","kp30","km30","ladder"]
PL=["ok2","ok5","large","small","oz22","oz44"]
def stats(fs,k0=4):
    """per-firing worst |cone error| over zones; summary over firings >=k0 (the adjustment needs 5 firings to act: 2 reference + 3 agreeing)"""
    w=[max(abs(c) for c in f['cone']) for f in fs]
    late=[x for f,x in zip(fs,w) if f['k']>=k0]
    over=max(max(f['cone']) for f in fs); under=min(min(f['cone']) for f in fs)
    return dict(n=len(fs),late_mean=float(np.mean(late)) if late else None,last=w[-1],over=over,under=under,faults=sum(1 for f in fs if f['fault'] or f['trips']>0),unfin=sum(1 for f in fs if not f['fin']),hours=float(np.mean([f['hours'] for f in fs])),final=fs[-1]['cone'],applied=fs[-1]['applied'])
def verdict(a,b,tol=0.1):
    if a is None or b is None: return 'n/a'
    if b['faults']>a['faults'] or b['unfin']>a['unfin']: return 'worse'
    if b['faults']<a['faults'] or b['unfin']<a['unfin']: return 'better'
    d=a['late_mean']-b['late_mean']      # positive: ON has smaller error
    return 'better' if d>=tol else ('worse' if d<=-tol else 'same')
def table():
    rows=[]
    for c in CASES:
        for pl in PL:
            try:
                f0=aw.load_fires(os.path.join(OUT,f'ADJ_{c}_{pl}_0.txt')); f1=aw.load_fires(os.path.join(OUT,f'ADJ_{c}_{pl}_1.txt'))
            except Exception: continue
            if not f0 or len(f0)!=len(f1) or not os.path.exists(os.path.join(OUT,f'ADJ_{c}_{pl}_1.done')) or not os.path.exists(os.path.join(OUT,f'ADJ_{c}_{pl}_0.done')): continue
            a=stats(f0); b=stats(f1); rows.append((c,pl,a,b,verdict(a,b)))
    return rows
if __name__=='__main__':
    for c,pl,a,b,v in table():
        print('%-7s %-6s OFF late %.2f over %+.2f under %+.2f flt %d unf %d h %.1f | ON late %.2f over %+.2f under %+.2f flt %d unf %d h %.1f applied %s -> %s'%(c,pl,a['late_mean'],a['over'],a['under'],a['faults'],a['unfin'],a['hours'],b['late_mean'],b['over'],b['under'],b['faults'],b['unfin'],b['hours'],[round(x,2) for x in b['applied']],v))
