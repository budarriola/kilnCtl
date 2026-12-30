from ld import *
D=load(); t=D['t']
for name,(h0,m0,h1,m1) in {'clean':(10,0,11,50),'dist1':(9,34,9,52),'late':(11,57,12,26),'pre':(8,30,9,30)}.items():
    m=(t>=ts(D,h0,m0))&(t<ts(D,h1,m1)); ch2=D['ch2'][m]; on=D['z0_on'][m]; act=D['z0_act'][m]; corr=D['z0_corr'][m]; du=D['z0_duty'][m]
    med=np.nanmedian(ch2)
    dip=(ch2<med-8)
    print(name,'n',m.sum(),'ch2 dips<med-8: %d (on %d off %d)'%(dip.sum(),(dip&(on==1)).sum(),(dip&(on==0)).sum()),' off samples %d'%(on==0).sum(),' |corr|>3: %d'%(np.abs(corr)>3).sum(),' duty>0.95: %d'%(du>0.95).sum(), 'min duty %.2f'%np.nanmin(du))
    # raw = act - corr ; mean raw when on vs off
    raw=act-corr
    print('   raw mean on %.2f off %.2f ; act on %.2f off %.2f; sd raw on %.2f'%(np.nanmean(raw[on==1]),np.nanmean(raw[on==0]),np.nanmean(act[on==1]),np.nanmean(act[on==0]),np.nanstd(raw[on==1])))
