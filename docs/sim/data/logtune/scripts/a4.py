from ld import *
D=load(); t=D['t']
def runs(on,tt):
    out=[];i=0;n=len(on)
    while i<n:
        j=i
        while j<n and on[j]==on[i]: j+=1
        out.append((on[i],tt[i],tt[min(j,n-1)]-tt[i])); i=j
    return out
for name,(h0,m0,h1,m1) in {'clean':(10,0,11,50),'late':(11,57,12,26)}.items():
    m=(t>=ts(D,h0,m0))&(t<ts(D,h1,m1)); on=D['z0_on'][m]; tt=t[m]; du=D['z0_duty'][m]
    r=runs(on,tt)
    onr=[x[2] for x in r if x[0]==1][1:-1]; offr=[x[2] for x in r if x[0]==0][1:-1]
    print(name,'on-runs s: mean %.1f pct'%np.mean(onr),np.percentile(onr,[10,50,90]),' off-runs mean %.1f'%np.mean(offr),np.percentile(offr,[10,50,90]))
    # duty at start of each off-run end (next on edge), i.e. window boundary candidate
    es=[]
    for k in range(len(r)-1):
        if r[k][0]==0:
            i=np.searchsorted(tt,r[k][1]+r[k][2]); es.append(du[min(i,len(du)-1)])
    print('  commanded duty at off->on edge mean %.3f; overall mean %.3f'%(np.mean(es),np.nanmean(du)))
