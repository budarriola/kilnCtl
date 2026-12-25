import sys, os
sys.path.insert(0,'.')
from hr import load, KP
cfg={'nom_r':[0.750,0.281,0.791],'low_r':[0.736,0.263,0.750],'high_r':[0.777,0.300,0.851],'asrun_r':None}
def hm(t): return "%d h %02d min"%(t//3600,(t%3600)//60)
for name,ucp in cfg.items():
    rows=load(os.path.join(os.path.dirname(os.path.abspath(__file__)),"..","atc6","%s_tl300s.txt"%name))
    tcp=918.8; amb=8.5
    climb_start=None
    for thr in (0.80,0.85):
        sus=0; fired=None; sus1=0; fired1=None
        for i in range(2,len(rows)):
            a=rows[i-2]; b=rows[i]; dt=b[0]-a[0]
            r=[(b[3][k]-a[3][k])/dt for k in range(3)]
            u=[(rows[i-1][4][k]+rows[i][4][k])/2 for k in range(3)]
            un=[u[k]-r[k]/KP[k] for k in range(3)]
            rail=max(u)>=0.95
            if b[1]==2 and climb_start is None: climb_start=b[0]
            if b[1]==2 and ucp and b[0]-climb_start>=1200 and fired is None:
                mcp=sum(ucp)/3; U=sum(un)/3; pred=max(ucp[k]/mcp*U for k in range(3))
                sus = sus+1 if (rail and pred>=thr) else 0
                if sus>=2: fired=(b[0],b[3],pred)
            if b[1]==0 and fired1 is None and min(b[3])>=amb+0.6*(tcp-amb):
                m=max(un[k] for k in range(3) if u[k]>=0.95) if rail else 0
                sus1 = sus1+1 if (rail and m>=thr) else 0
                if sus1>=2: fired1=(b[0],b[3],m)
        print(name,"thr",thr,"ramp1:", (hm(fired1[0]),["%.1f"%x for x in fired1[1]],"%.2f"%fired1[2]) if fired1 else None, " climb:",(hm(fired[0]),["%.1f"%x for x in fired[1]],"%.2f"%fired[2]) if fired else None)
