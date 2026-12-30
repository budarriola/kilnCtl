from ld import *
D=load(); t=D['t']
def grid(t0,t1):
    return np.arange(t0,t1,10.0)
def zs(key,g):
    i=np.searchsorted(t,g,side='right')-1; i=np.clip(i,0,len(t)-1)
    return D[key][i]
def series(g,z,mode='on'):
    on=zs(f'z{z}_on',g)
    if mode=='on': x=on
    elif mode=='ct':
        ct=zs(f'z{z}_ct',g); ref={0:13.4,1:13.9,2:14.5}[z]; x=np.clip(ct/ref,0,1.0)
    # trailing 6-sample mean
    c=np.cumsum(np.insert(x,0,0)); n=np.arange(1,len(x)+1); k=np.minimum(n,6)
    return (c[n]-c[n-k])/k
def reading(g,z): return zs(f'z{z}_act',g)
