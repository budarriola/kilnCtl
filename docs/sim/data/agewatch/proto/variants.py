import sys,glob,os; sys.path.insert(0,r'C:\wt\agewatch_s')
import aw, numpy as np
from scipy.optimize import nnls
_R=os.environ.get('AW1C_ROOT',r'C:\wt\agewatch_s'); TR=os.path.join(_R,'tr'); OUT=os.path.join(_R,'out')
_cache={}
def zdata(tag,f,tmin=300.0):
    key=(tag,f['k'],tmin)
    if key not in _cache:
        d=aw.load_trace(os.path.join(TR,f"{tag}_s{f['series']}_f{f['k']}.csv")); _cache[key]=aw.zone_data(d,len(f['cone']),tmin=tmin)
    return _cache[key]
def fit_lin(zd,tmax=1e9,sdmax=None,tmin=300.0):
    m=(zd['T']<=tmax)&(zd['T']>=tmin)
    if sdmax: m&=(np.abs(zd['Td'])<=sdmax)
    if m.sum()<15 or zd['T'][m].max()<800: return None
    A=np.column_stack([(zd['T'][m]-20)/1000.0, zd['Td'][m]*1000.0]); y=zd['u'][m]
    w=np.ones(len(y))
    for it in range(6):
        x,_=nnls(A*w[:,None],y*w); r=y-A@x; s=1.4826*np.median(np.abs(r))+1e-3; w=np.sqrt(np.minimum(1.0,1.5*s/np.maximum(np.abs(r),1e-9)))
    return x[0]
def fit_table_ref(zds,robust=False):
    T=np.concatenate([z['T'] for z in zds]); Td=np.concatenate([z['Td'] for z in zds]); u=np.concatenate([z['u'] for z in zds])
    Tw=np.concatenate([z['Tw'] for z in zds])
    cols=[aw.hat(T), Td*1000.0]
    if aw.USE_WALL: cols.append(((T-Tw)/1000.0)[:,None])
    A=np.column_stack(cols)
    n=len(aw.KN); D=np.zeros((n-2,A.shape[1]))
    for i in range(n-2): D[i,i]=1;D[i,i+1]=-2;D[i,i+2]=1
    w=np.ones(len(u))
    for it in range(6 if robust else 1):
        AA=np.vstack([A*w[:,None],0.3*D]); yy=np.concatenate([u*w,np.zeros(n-2)])
        x,_=nnls(AA,yy)
        r=u-A@x; sg=1.4826*np.median(np.abs(r))+1e-3; w=np.sqrt(np.minimum(1.0,1.5*sg/np.maximum(np.abs(r),1e-9)))
    return np.concatenate([x,aw.hat(T).sum(0)])   # knots, b[, c], then the support (sum of hat weights) per knot
SE_MAX=0.06
SUP_MIN=3.0
def fit_table(zd,xref,tmin=300.0,with_se=False):
    sup=xref[-len(aw.KN):]
    wsup=aw.hat(zd['T'])@sup                # reference support at each window's temperature
    m=(zd['T']>=tmin)&(wsup>=SUP_MIN)      # windows at temperatures the reference never saw are not used
    if m.sum()<15 or zd['T'][m].max()<800: return (None,None) if with_se else None
    l=aw.hat(zd['T'][m])@xref[:len(aw.KN)]
    cols=[l, zd['Td'][m]*1000.0]
    if aw.USE_WALL: cols.append((zd['T'][m]-zd['Tw'][m])/1000.0)
    A=np.column_stack(cols); y=zd['u'][m]
    w=np.ones(len(y))
    for it in range(6):
        x,_=nnls(A*w[:,None],y*w); r=y-A@x; sg=1.4826*np.median(np.abs(r))+1e-3; w=np.sqrt(np.minimum(1.0,1.5*sg/np.maximum(np.abs(r),1e-9)))
    # standard error of s (relative) from the weighted normal equations: a zone that sat at full duty while climbing cannot separate s from the load term
    Aw=A*w[:,None]; rw=(y-A@x)*w; dof=max(1,len(y)-A.shape[1]); s2=float(rw@rw)/dof
    try: cov=s2*np.linalg.inv(Aw.T@Aw+1e-9*np.eye(A.shape[1])); se=float(np.sqrt(max(cov[0,0],0.0)))/max(x[0],1e-6)
    except Exception: se=9.0
    if with_se: return x[0],se
    return x[0] if se<=SE_MAX else None
