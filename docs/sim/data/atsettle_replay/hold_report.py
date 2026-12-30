from hold import *
y=Y[:,1:]; N=y.shape[1]; names=['top','mid','bot']
est=np.full((3,N+1),np.nan); tau=np.full((3,N+1),np.nan); dev=np.full((3,N+1),np.nan)
for n in range(60,N+1,6):
    for z in range(3):
        F=exp_fit(y[z,:n],10.0)
        if F: est[z,n]=F['u']; tau[z,n]=F['tau']
        if n>=100:
            A=exp_fit(y[z,:n-60],10.0)
            if A and F: dev[z,n]=abs(A['u']-F['u'])
fin=np.array([est[z,N-(N%6)] for z in range(3)])
print('N',N,'last check n',N-(N%6),'final u_inf (fit, whole hold)',np.round(fin,4),'tau',np.round([tau[z,N-(N%6)] for z in range(3)]))
tail=y[:,-60:].mean(axis=1); print('mean last 10 min',np.round(tail,4),'  mean first 10 min',np.round(y[:,:60].mean(axis=1),4))
ns=list(range(60,N+1,6))
for tolrel in (0.01,0.02,0.05):
    row=[]
    for z in range(3):
        ok=[abs(est[z,n]/fin[z]-1)<=tolrel for n in ns]
        t=None
        for i in range(len(ns)-1,-1,-1):
            if not ok[i]: t=ns[i+1] if i+1<len(ns) else None; break
        else: t=ns[0]
        row.append('%.0f min'%(t/6) if t else 'not by end')
    print('u_inf(n) within %d %% of the final fit value from:'%(tolrel*100),row)
for tol in (0.005,0.01,0.02):
    row=[]
    for z in range(3):
        ok=[abs(est[z,n]-fin[z])<=tol for n in ns]
        t=None
        for i in range(len(ns)-1,-1,-1):
            if not ok[i]: t=ns[i+1] if i+1<len(ns) else None; break
        else: t=ns[0]
        row.append('%.0f min'%(t/6) if t else 'not by end')
    print('u_inf(n) within %.3f absolute of the final fit value from:'%tol,row)
print('u_inf(n) error vs final at selected minutes (abs):')
for m in (10,15,20,25,30,35,40,45,50):
    n=m*6; print(m,[round(est[z,n]-fin[z],4) for z in range(3)],[round(100*(est[z,n]/fin[z]-1),1) for z in range(3)],'tau',[round(tau[z,n]) for z in range(3)])
# trailing 10-min mean vs final tail mean
print('trailing 10-min mean of s_d (no fit) minus last-10-min mean, at minutes:')
for m in (15,20,25,30,35,40,45,50):
    n=m*6; print(m,[round(y[z,n-60:n].mean()-tail[z],4) for z in range(3)],[round(100*(y[z,n-60:n].mean()/tail[z]-1),1) for z in range(3)])
# lag test devs
print('lag-60 dev (abs) and tol 2% of u at minutes:')
for m in (20,25,30,35,40,45,50):
    n=m*6; print(m,[ (round(dev[z,n],4),round(0.02*est[z,n],4)) for z in range(3)])
# candidate rules
def first(rule):
    for n in range(120,N+1,6):
        if all(rule(z,n) for z in range(3)): return n
    return None
rules={
 'today: 2% lag test + 2 tau':lambda z,n: dev[z,n]<=0.02*est[z,n] and n*10>=2*tau[z,n],
 '2% lag test only (no two-tau)':lambda z,n: dev[z,n]<=0.02*est[z,n],
 'abs: lag dev <= max(2% u, 0.01) + 2 tau':lambda z,n: dev[z,n]<=max(0.02*est[z,n],0.01) and n*10>=2*tau[z,n],
 'abs 0.02 lag dev + 2 tau':lambda z,n: dev[z,n]<=0.02 and n*10>=2*tau[z,n],
 'abs 0.02 lag dev, no two-tau':lambda z,n: dev[z,n]<=0.02,
 '5% lag test + 2 tau':lambda z,n: dev[z,n]<=0.05*est[z,n] and n*10>=2*tau[z,n],
}
for k,r in rules.items():
    n=first(r)
    if n is None: print(k,': no stop within the hold'); continue
    print('%-42s stop at %.0f min; u_inf %s; error vs final %s ; %% %s'%(k,n/6,np.round(est[:,n],4),np.round(est[:,n]-fin,4),np.round(100*(est[:,n]/fin-1),1)))
