from dwell import *
import datetime as dt
E0=dt.datetime(2026,12,26,6,24,15); ABS0=dt.datetime(2026,12,25,21,44,52)
arr_abs=(E0-ABS0).total_seconds()
REFA=np.array([0.7988,0.3384,0.8390])   # prompt reference
ents={'engine reading, all 3 zones':44,'top as window means (engine), all 3':55,'top raw ch2, all 3 (and window mean raw)':69,'middle+bottom only':43,'real (today, 1.5 C band)':None}
def clock(abs_s): return (ABS0+dt.timedelta(seconds=abs_s)).strftime('%H:%MZ')
def run_entry(T_E, roll=False, second=False, nmax=None, fl=0.03, D2=720, W=360):
    m0=SD.m_of(int(T_E)-290)
    Y=SDALL[:,m0:m0+1440+ (2000 if roll else 0)]
    nlim=min(Y.shape[1], 1440 if not roll else 2880)
    off=0
    n_tot=30
    out=None
    # sample counting from entry; check when store n%60==0 and n>=540 (store = pre-loaded 30 + later)
    if not roll:
        for n in range(540, nlim+1, 60):
            if m0+n>SDALL.shape[1]: break
            r=check(Y,n,second=second,D2=D2,W=W,fl=fl)
            if r['today'] or r['second']:
                u=r['u'] if r['today'] else r['u2']; return n, ('today' if r['today'] else 'second'), np.array(u), r
        return None, 'none', None, None
    else:
        # rolling 90 min window: check every 10 min; window = last 540 samples
        for n in range(540, nlim+1, 60):
            if m0+n>SDALL.shape[1]: break
            Yw=Y[:,n-540:n]
            r=check(Yw,540,second=False)
            if r['today']: return n,'roll',np.array(r['u']),r
        return None,'none',None,None
if __name__=='__main__':
    print('arrival abs',arr_abs,clock(arr_abs))
    for name,mn in ents.items():
        T_E=38300.0 if mn is None else arr_abs+mn*60
        T_E=round(T_E/10)*10
        print('\n==',name,'entry',clock(T_E),'(%d min after arrival)'%((T_E-arr_abs)/60))
        for lab,kw in (('today',dict()),('roll90',dict(roll=True)),('second 120/60',dict(second=True))):
            n,how,u,r=run_entry(T_E,**kw)
            if n is None: print('  %-14s no acceptance within the data/limits'%lab); continue
            t_acc=T_E-290+10*n
            K=(TT-25.0)/u
            print('  %-14s accepts at store %3d min -> %s, %.1f h after arrival; u %s  vs ref %s %%  K %s  end clock %s'%(lab,n//6,clock(t_acc),(t_acc-arr_abs)/3600,np.round(u,4),np.round(100*(u/REFA-1),1),np.round(K,0),how))
