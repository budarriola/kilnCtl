import csv, numpy as np, sys
sys.path.insert(0,'.')
from fitport import exp_fit
H=[r for r in csv.reader(open('real_sd60_hold.csv')) if r[0]=='hold']
Y=np.array([[int(r[2]),int(r[3]),int(r[4])] for r in H],float).T/60.0   # top, mid, bottom
def conv_test(y,lag=60,tol=0.02):
    n=len(y); F=exp_fit(y,10.0)
    if F is None: return None
    A=exp_fit(y[:n-lag],10.0) if n-lag>=8 else None
    ok_lag=(A is not None) and not A['edge'] and not F['edge'] and abs(A['u']-F['u'])<=tol*abs(F['u'])
    ok_tau= n*10.0>=2*F['tau']
    return dict(u=F['u'],tau=F['tau'],edge=F['edge'],lag=bool(ok_lag),two_tau=bool(ok_tau),dev=(abs(A['u']-F['u']) if A else np.nan),uA=A['u'] if A else np.nan)
if __name__=='__main__':
    for off in (0,1,2,3):
        y=Y[:,off:]
        first=None
        for n in range(120,len(y[0])+1,6):
            r=[conv_test(y[z,:n]) for z in range(3)]
            if all(x and x['lag'] and x['two_tau'] for x in r): first=n; break
        print('alignment',off*10,'s: first converged check at n =',first, '(min %.1f)'%(first/6 if first else 0), 'total samples',len(y[0]))
