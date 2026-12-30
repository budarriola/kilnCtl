from prep import *
g=grid(ts(D,8,24),ts(D,12,26,26))
B=60  # 10 min
n=len(g)//B
top=np.array([zs('z0_on',g)[i*B:(i+1)*B].mean() for i in range(n)])
mid=np.array([zs('z1_on',g)[i*B:(i+1)*B].mean() for i in range(n)])
bot=np.array([zs('z2_on',g)[i*B:(i+1)*B].mean() for i in range(n)])
topct=np.array([np.clip(zs('z0_ct',g)[i*B:(i+1)*B]/13.4,0,1).mean() for i in range(n)])
midct=np.array([np.clip(zs('z1_ct',g)[i*B:(i+1)*B]/13.9,0,1).mean() for i in range(n)])
tt=np.arange(n)/6.0
for nm,x,y in (('on',top,mid),('ct',topct,midct)):
    A=np.c_[np.ones(n),tt,x]
    coef,res,rk,sv=np.linalg.lstsq(A,y,rcond=None)
    r=y-A@coef; s2=r@r/(n-3); cov=s2*np.linalg.inv(A.T@A)
    print(nm,'mid = a + b*t[h] + c*top: c=%.3f +- %.3f, b=%.4f/h'%(coef[2],np.sqrt(cov[2,2]),coef[1]))
    A=np.c_[np.ones(n),x]; coef=np.linalg.lstsq(A,y,rcond=None)[0]; print('   no trend: c=%.3f'%coef[1])
# bottom
A=np.c_[np.ones(n),tt,top]; c=np.linalg.lstsq(A,bot,rcond=None)[0]; print('bot on top c=%.3f'%c[2])
