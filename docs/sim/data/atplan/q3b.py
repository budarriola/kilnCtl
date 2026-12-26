import re
from atlib import *
def trend(o, dstart, mins=range(60,241,30)):
    rows=[r for r in tl_rows(o) if r[0]>=dstart]; res=[]
    for m in mins:
        t1=dstart+m*60; win=[r for r in rows if t1-3600<=r[0]<t1]
        if len(win)<50: res.append((m,None)); continue
        out=[]
        for z in range(3):
            xs=[(r[0]-win[0][0])/3600.0 for r in win]; ys=[r[5][z] for r in win]
            n=len(xs); mx=sum(xs)/n; my=sum(ys)/n
            sl=sum((x-mx)*(y-my) for x,y in zip(xs,ys))/sum((x-mx)**2 for x in xs)
            out.append((round(my,3), round(sl*2/my*100,1)))
        res.append((m,out))
    return res
if __name__=='__main__':
    import sys
    for f in sys.argv[1:]:
        o=open(f).read(); d=int(re.search(r'DWELL@(\d+)s',o).group(1)); print(f)
        for m,r in trend(o,d): print('  ',m,r)
