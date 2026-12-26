import csv, sys
R='C:/Users/budar/OneDrive/Desktop/kilnCtl/logs/kiln_runs/autotune_2026-12-25/readings.csv'
rows=list(csv.DictReader(open(R)))
T0=38300
def col(z,name):
    t=[];v=[]
    for x in rows:
        try:
            tt=float(x['elapsed_s'])
            if name=='cmd': vv=float(x['z%d_duty'%z])
            else: vv=1.0 if x['z%d_relay_on'%z] in('True','true','1') else 0.0
        except: continue
        t.append(tt);v.append(vv)
    return t,v
def resample(t,v,step=10.0):
    # nearest-sample to a 10 s grid
    out=[];i=0
    g=T0
    while g<t[-1]:
        while i+1<len(t) and t[i+1]<=g: i+=1
        out.append(v[i]); g+=step
    return out
def box(v,n): # trailing boxcar of n samples (firmware's 60 s on-tick mean)
    o=[]
    for i in range(len(v)):
        a=v[max(0,i-n+1):i+1]; o.append(sum(a)/len(a))
    return o
def lsq(y):
    n=len(y); c=(n-1)/2; m=sum(y)/n
    var=sum((j-c)**2 for j in range(n)); s=sum((j-c)*(y[j]) for j in range(n))/var
    return m, s*720.0  # per 2h in 10 s samples (720 samples)
for z in (0,1,2):
    t,c=col(z,'cmd'); t2,r=col(z,'on')
    cs=resample(t,c); rs=box(resample(t2,r),6)
    print('zone',z)
    for m in (100,120,130,140,150,160,170,180,190,200,210,230):
        e=m*6; y1=cs[e-360:e]; y2=rs[e-360:e]
        if len(y1)<360: continue
        m1,s1=lsq(y1); m2,s2=lsq(y2)
        print(' min %3d  cmd mean %.3f trend %+5.1f%%/2h | on(60s boxcar) mean %.3f trend %+5.1f%%/2h'%(m,m1,100*s1/m1,m2,100*s2/m2))
