import re,sys
import os
KP=[float(x) for x in os.environ.get("KP","0.093,0.088,0.090").split(",")]
def load(fn):
    rows=[]
    for line in open(fn):
        m=re.search(r"t=(\d+) ph (\d) sp ([\d.\-]+) \| rd ([\d.\-na ]+) \| raw [\d.\-na ]+ \| duty ([\d.\-na ]+)",line)
        if not m: continue
        t=int(m.group(1)); ph=int(m.group(2)); sp=float(m.group(3))
        rd=[float(x) for x in m.group(4).split()]; du=[float(x) for x in m.group(5).split()]
        rows.append((t,ph,sp,rd,du))
    rows.sort(); 
    out=[];seen=set()
    for r in rows:
        if r[0] in seen: continue
        seen.add(r[0]); out.append(r)
    return out
def run(fn,ucp,W=4,step=1):
    rows=load(fn)
    mcp=sum(ucp)/3; w=[u/mcp for u in ucp]
    print("==",fn," w",["%.2f"%x for x in w])
    for i in range(W,len(rows),step):
        a=rows[i-W]; b=rows[i]
        dt=b[0]-a[0]
        r=[(b[3][k]-a[3][k])/dt for k in range(3)]
        u=[sum(rows[j][4][k] for j in range(i-W+1,i+1))/W for k in range(3)]
        un=[u[k]-r[k]/KP[k] for k in range(3)]
        U=sum(un)/3
        pred=[w[k]*U for k in range(3)]
        if b[1] in (0,1,2,3) and b[3][0]>600:
            print("t %5.0f min=%4dh%02d ph %d T %6.1f %6.1f %6.1f u %.2f %.2f %.2f r(C/min) %.2f %.2f %.2f unow %.2f %.2f %.2f U %.3f pred %.2f %.2f %.2f"%(b[0],b[0]//3600,(b[0]%3600)//60,b[1],*b[3],*u,*[x*60 for x in r],*un,U,*pred))
cfg={'nom_r':[0.750,0.281,0.791],'low_r':[0.736,0.263,0.750],'high_r':[0.777,0.300,0.851],'asrun_r':[0.750,0.281,0.791]}
for k in sys.argv[1:]:
    run(os.path.join(os.path.dirname(os.path.abspath(__file__)),"..","atc6","%s_tl300s.txt"%k),cfg[k],W=4,step=2)
