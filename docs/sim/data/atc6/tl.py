import re,sys
import numpy as np
def load(fn):
    rows=[]
    for l in open(fn,errors='replace'):
        m=re.match(r'\s+TL t=(\d+) ph (-?\d+) sp ([-\d.]+) \| rd ([-\d.]+) ([-\d.]+) ([-\d.]+) \| raw ([-\d.]+) ([-\d.]+) ([-\d.]+) \| duty ([-\d.]+) ([-\d.]+) ([-\d.]+) \| S (\S+) (\S+) (\S+)',l)
        if m:
            v=[float(x) if x!='nan' else np.nan for x in m.groups()]
            rows.append(v)
    return np.array(rows)
def hm(s):
    m=int(round(s/60));return "%dh%02d"%(m//60,m%60)
def phases(a):
    out=[];p=None
    for r in a:
        if r[1]!=p:
            out.append((hm(r[0]),int(r[1])));p=r[1]
    return out
def win(a,i,n=20):
    w=a[max(0,i-n+1):i+1]
    t=w[:,0]
    res=[]
    for z in range(3):
        y=w[:,3+z];d=w[:,9+z]
        s=np.polyfit(t,y,1)[0]*60 if len(w)>2 else np.nan
        res.append((y.mean(),d.mean(),s))
    return res
if __name__=="__main__":
    a=load(sys.argv[1])
    print(len(a),phases(a))
