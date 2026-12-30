from ld import *
D=load(); t=D['t']
print(dt.datetime.fromtimestamp(t[0],dt.timezone.utc),dt.datetime.fromtimestamp(t[-1],dt.timezone.utc))
print(np.percentile(np.diff(t),[1,10,50,90,99]))
ph=D['phase']; ch=np.where(ph[1:]!=ph[:-1])[0]+1
for i in ch: print(dt.datetime.fromtimestamp(t[i],dt.timezone.utc).strftime('%d %H:%M:%S'),repr(ph[i]),int(D['flags'][i]) if D['flags'][i]==D['flags'][i] else None)
m=(t>=ts(D,10))&(t<ts(D,11,50))
for z in range(3):
    on=D[f'z{z}_on'][m]; ct=D[f'z{z}_ct'][m]
    print(z,'cmd %.3f onfrac %.3f ctmean %.2f ctmax %.2f ct|on %.2f ct|off %.2f'%(np.nanmean(D[f'z{z}_duty'][m]),np.nanmean(on),np.nanmean(ct),np.nanmax(ct),np.nanmean(ct[on==1]),np.nanmean(ct[on==0])))
