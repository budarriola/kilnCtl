from ld import *
D=load(); t=D['t']
for name,(h0,m0,h1,m1) in {'clean':(10,0,11,50),'dist1':(9,34,9,52),'late':(11,57,12,26),'early_dwell':(8,30,9,30)}.items():
    m=(t>=ts(D,h0,m0))&(t<ts(D,h1,m1))
    print('==',name)
    for z in range(3):
        on=D[f'z{z}_on'][m]; du=D[f'z{z}_duty'][m]; ct=D[f'z{z}_ct'][m]; act=D[f'z{z}_act'][m]
        ok=~np.isnan(on)
        print(z,'cmd mean %.3f | cmd|on %.3f cmd|off %.3f | onfrac %.3f | ct/13.9 %.3f'%(np.nanmean(du),np.nanmean(du[on==1]),np.nanmean(du[on==0]),np.nanmean(on),np.nanmean(ct)/ (np.nanpercentile(ct,95))))
        # rising edges
        idx=np.where((on[1:]==1)&(on[:-1]==0))[0]+1
        runs=[]; 
        for i in idx:
            j=i
            while j<len(on) and on[j]==1: j+=1
            if j<len(on): runs.append((du[i-1],du[i],(j-i)*10.5/60.0))
        r=np.array(runs)
        if len(r): print('   edges %d: cmd before edge %.3f at edge %.3f ; implied on-fraction of window %.3f'%(len(r),r[:,0].mean(),r[:,1].mean(),r[:,2].mean()))
