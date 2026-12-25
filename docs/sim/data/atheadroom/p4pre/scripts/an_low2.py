import sys
sys.path.insert(0,'C:/wt/atp4pre_scratch')
from an_low import *
rows=tl(sys.argv[1]); t=np.array([r[0] for r in rows]); rd=np.array([r[3] for r in rows]); du=np.array([r[4] for r in rows])
for end in (float(sys.argv[2]),):
    for span in (1800,3600,7200):
        w=(t>=end-span)&(t<=end)
        print("window ending %s span %d s: " % (hm(end),span), " ".join("z%d u %.3f du/dt %.4f/h rd %.3f C/min" % (k, du[w,k].mean(), slope(t[w],du[w,k])*3600, slope(t[w],rd[w,k])*60) for k in range(3)))
