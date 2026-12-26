from load import *
R=load()
def seg(a,b):
    return [r for r in R if a<=r['t']<b and r['sp']==r['sp']]
for lab,a,b in (('climb1',dt.datetime(2026,12,25,23,42,55),dt.datetime(2026,12,26,3,3,17)),('climb2',dt.datetime(2026,12,26,3,55,41),dt.datetime(2026,12,26,6,24,15))):
    S=seg(a,b); t=np.array([(r['t']-a).total_seconds() for r in S]); sp=np.array([r['sp'] for r in S]); T=np.array([r['T'] for r in S]); U=np.array([r['U'] for r in S])
    dur=(t[-1])/3600
    print(lab,'duration %.2f h'%dur,'sp %.0f->%.0f'%(sp[0],sp[-1]),'mean sp rate %.0f C/h'%((sp[-1]-sp[0])/dur))
    print('  mean duty top/mid/bot',np.round(U.mean(axis=0),2),' frac time duty>=0.98:',np.round((U>=0.98).mean(axis=0),2))
    print('  T-sp mean per zone',np.round((T-sp[:,None]).mean(axis=0),1))
    # hourly sp rate and min duty
    for h in range(0,int(dur)+1):
        m=(t>=h*3600)&(t<(h+1)*3600)
        if m.sum()>10: print('   hour %d: sp rate %.0f C/h, T rate (mean zones) %.0f C/h, duty %s'%(h,(sp[m][-1]-sp[m][0])/((t[m][-1]-t[m][0])/3600),(T[m][-1].mean()-T[m][0].mean())/((t[m][-1]-t[m][0])/3600),np.round(U[m].mean(axis=0),2)))
# candle
S=[r for r in R if dt.datetime(2026,12,25,21,44,56)<=r['t']<dt.datetime(2026,12,25,23,43)]
for r in S[::90]: print(r['t'].strftime('%H:%M'),r['sp'],np.round(r['T'],1),r['U'])
