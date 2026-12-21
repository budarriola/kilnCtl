import re,statistics as st,sys
from slow import region
def load(f):
    ls=region(open(f,errors='ignore').read())
    runs=[];fires=[];gains=[];names=[]
    for l in ls:
        m=re.match(r'\s+(\S+): ticks=\d+ \(([\d.]+) h\) state=(\d)',l)
        if m: names.append((m.group(1),float(m.group(2)),int(m.group(3))))
        m=re.match(r'\s+E3Q fire (\S+) seed (\d+) T_test \d+: M1 over ([\d.]+) under ([\d.]+)',l)
        if m: fires.append((m.group(1),int(m.group(2)),float(m.group(3))))
        m=re.match(r'\s+FH GAIN z(\d) Kp (\S+) Ti (\S+)',l)
        if m: gains.append((float(m.group(2)),float(m.group(3))))
    return names,fires,gains
def per(names):
    d={}
    for n,h,s in names:
        d.setdefault(n,[]).append((h,s))
    return d
for set_ in ('None','owner'):
    B=load(f'out_base_{set_}.txt')
    for tag in ('p120x2','p120x1'):
        P=load(f'out_{tag}_{set_}.txt')
        print('==',set_,tag,'runs',len(B[0]),len(P[0]),'gains',len(B[2]),len(P[2]))
        bd,pd=per(B[0]),per(P[0])
        # first pass only (5 or 3 seeds) 
        ns=5 if set_=='None' else 3
        for n in bd:
            if n not in pd: continue
            b=bd[n][:ns]; p=pd[n][:ns]
            hb=[x[0] for x in b]; hp=[x[0] for x in p]
            bf={}; pf={}
            for nm,sd,o in B[1]: bf.setdefault(nm,{}).setdefault(sd,o)
            for nm,sd,o in P[1]: pf.setdefault(nm,{}).setdefault(sd,o)
            ob=[bf.get(n,{}).get(s) for s in range(1,ns+1)]; op=[pf.get(n,{}).get(s) for s in range(1,ns+1)]
            same = hb==hp
            print(f"{n:22s} h_base {st.mean(hb):6.2f} h_probe {st.mean(hp):6.2f} d {st.mean(hp)-st.mean(hb):+.2f}h ab {sum(1 for x in b if x[1]==6)}->{sum(1 for x in p if x[1]==6)} over_base {ob} over_probe {op}")
        if len(B[2])==len(P[2]):
            mx=max(max(abs(p[0]/b[0]-1),abs(p[1]/b[1]-1)) for b,p in zip(B[2],P[2]))
            n_ch=sum(1 for b,p in zip(B[2],P[2]) if abs(p[0]/b[0]-1)>0.02 or abs(p[1]/b[1]-1)>0.02)
            print('gain pairs',len(B[2]),'changed >2%:',n_ch,'max dev',round(mx,3))
