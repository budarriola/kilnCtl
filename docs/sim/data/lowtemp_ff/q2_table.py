import re,sys
plants=['3z_nom','3z_high','1z_nom','stock','small_fast','big_slow']
def load(fn,v):
    cur=None; tab={}
    for l in open(fn):
        if l.startswith('=='): cur=l.split()[1]; continue
        m=re.match(r'(\d+) (\d+) base 10000 : ([-\d.]+)/([-\d.]+)\s+([-\d.]+)/([-\d.]+)\s+(\d+),(\d+) (\d+),(\d+)',l)
        if m: tab[(cur,int(m[1]),int(m[2]))]=(float(m[3]),float(m[4]))
    return tab
T={v:load(f'q2_{v}.out',v) for v in ('base','B250','A250')}
for lv in (90,120):
    print(f'level {lv} C: reading peak over the level in the first 20 min, mean of 2 (worst)')
    print('plant        rate  base          A250          B250')
    for p in plants:
        for r in (60,100,150):
            f=lambda v: (f'{T[v][(p,lv,r)][0]:+6.1f}({T[v][(p,lv,r)][1]:+5.1f})' if (p,lv,r) in T[v] else '   NA      ')
            print(f'{p:12s} {r:4d}  {f("base")}  {f("A250")}  {f("B250")}')
