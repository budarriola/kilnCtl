from entries import *
for name,mn in (('engine all3',44),('raw top',69),('real',None)):
    T_E=38300.0 if mn is None else round((arr_abs+mn*60)/10)*10
    m0=SD.m_of(int(T_E)-290); Y=SDALL[:,m0:m0+1440]
    print(name,clock(T_E))
    for n in range(720,1441,60):
        if m0+n>SD.SDALL.shape[1] if False else False: break
        r=check(Y,n,second=True)
        print('  %3d min (%s) today %s; per-zone st/conv %s; mid whole-fit u %.3f; trends %s second %s u2 %s'%(n//6,clock(T_E-290+10*n),r['today'],[(int(z['st']),int(z['conv'])) for z in r['zs']],r['u'][1],r['tr'],r['second'],None if r['u2'] is None else np.round(r['u2'],4)))
        if r['second']: break
