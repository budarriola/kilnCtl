from entries import *
for name,mn in (('engine all3',44),('top window',55),('raw top',69),('mid+bot',43),('real',None)):
    T_E=38300.0 if mn is None else round((arr_abs+mn*60)/10)*10
    m0=SD.m_of(int(T_E)-290); n=1440
    if m0+n>SDALL.shape[1]: print(name,'beyond data'); continue
    Y=SDALL[:,m0:m0+n]; zs=[zfit(Y[z,:n]) for z in range(3)]
    acc=all(z['ok'] and z['st'] and (z['conv'] or abs(z['wm']-z['u'])<=0.03*z['wm']) for z in zs)
    print(name,'store full at',clock(T_E-290+10*n),'acceptable',acc,[(int(z['st']),int(z['conv']),round(z['u'],4),round(z['wm'],4) if z['wm']==z['wm'] else None) for z in zs])
