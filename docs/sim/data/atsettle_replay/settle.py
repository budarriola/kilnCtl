import sys; sys.path.insert(0,'.')
from load import *
TT=948.5
R=load()
ARR=dt.datetime(2026,12,26,6,24,15); END=dt.datetime(2026,12,26,12,26,17)
S=[r for r in R if ARR<=r['t']<=END and r['ph']=='dwell']
t=np.array([(r['t']-ARR).total_seconds() for r in S])
Teng=np.array([r['T'] for r in S]); Raw=np.array([r['raw'] for r in S]); U=np.array([r['U'] for r in S]); ON=np.array([r['ON'] for r in S])
def edges(on):
    e=[0]
    for i in range(1,len(on)):
        if on[i]==1 and on[i-1]==0: e.append(i)
    return e
def window_means(x,k=0):
    """block mean of x between consecutive rising edges of zone k relay -> (time mid, mean)"""
    e=edges(ON[:,k]); out_t=[];out_x=[]
    for a,b in zip(e[:-1],e[1:]):
        if t[b-1]-t[a]>200: continue
        out_t.append(t[a:b].mean()); out_x.append(x[a:b].mean())
    return np.array(out_t),np.array(out_x)
def series(var):
    """returns per zone (time array, value array) for z0 top, z1 middle, z2 bottom"""
    Z=[]
    for z in range(3):
        if var=='eng': Z.append((t,Teng[:,z]))
        elif var=='raw': Z.append((t,Raw[:,z]))
        elif var=='eng_win' and z==0: Z.append(window_means(Teng[:,0],0))
        elif var=='raw_win' and z==0: Z.append(window_means(Raw[:,0],0))
        elif var in('eng_win','raw_win'): Z.append((t,(Teng if var=='eng_win' else Raw)[:,z]))
    return Z
def mean5(tt,x,now):
    m=(tt>now-300)&(tt<=now); return x[m].mean() if m.sum()>=3 else np.nan
def slope10(tt,x,now):
    m=(tt>now-600)&(tt<=now)
    if m.sum()<6: return np.nan
    p=np.polyfit(tt[m]-now,x[m],1); return p[0]*3600
def run(var,zones,off=10.0,sl=3.0,minmin=20):
    Z=series(var); grid=np.arange(minmin*60,t[-1],10.0); ok=[];info=[]
    for now in grid:
        o=True; row=[]
        for z in zones:
            m=mean5(*Z[z],now); s=slope10(*Z[z],now); row.append((m-TT,s))
            o&= (abs(m-TT)<=off) and (abs(s)<=sl)
        ok.append(o); info.append(row)
    ok=np.array(ok); 
    first=grid[ok.argmax()] if ok.any() else None
    # stays satisfied from
    stay=None
    for i in range(len(ok)-1,-1,-1):
        if not ok[i]: stay=grid[i+1] if i+1<len(grid) else None; break
    else: stay=grid[0]
    return grid,ok,info,first,stay
if __name__=='__main__':
    names=['top','mid','bot']
    for var in ['eng','raw','eng_win','raw_win']:
        for zones,zn in (([0,1,2],'all3'),([1,2],'mid+bot')):
            grid,ok,info,first,stay=run(var,zones)
            if first is None: print(var,zn,'never'); continue
            i=int(np.where(grid==first)[0][0])
            lv=' '.join('%s %+.1f C %+.1f C/h'%(names[z],*info[i][k]) for k,z in enumerate(zones))
            j=int(np.where(grid==stay)[0][0]) if stay is not None else None
            lv2=' '.join('%s %+.1f %+.1f'%(names[z],*info[j][k]) for k,z in enumerate(zones)) if j is not None else ''
            print('%-8s %-8s first %5.0f min (%s) | %s || stays from %s min (%s)'%(var,zn,first/60,(ARR+dt.timedelta(seconds=first)).strftime('%H:%MZ'),lv,'%.0f'%(stay/60) if stay else None,lv2))
