import os, re, subprocess, sys, itertools, collections
from concurrent.futures import ThreadPoolExecutor
EXE=sys.argv[1]
ONLY=[int(x) for x in sys.argv[2].split(",")] if len(sys.argv)>2 else None  # inject times to run (default all five)
THREADS=int(sys.argv[3]) if len(sys.argv)>3 else 6
BASE = dict(KILN_TUBE_PART="ownerreal", KILN_G1AT_ATONLY="1", KILN_TUBE_CT="1", KILN_ATHIGH_RELIEF="1", KILN_G1AT_NOISE="0.3", KILN_OWNERREAL_VARIANTS="0", KILN_TUBE_CTOT="22000")
def jobs():
    for (top,T), z, r, a in itertools.product((("stock",1200),("1.0",1220)), (0,1,2), (0.3,-0.3,0.5), (300,900,1200,1500,1800)):
        if ONLY and a not in ONLY: continue
        e=dict(KILN_TUBE_TTEST=T, KILN_G1AT_RLAT=a, KILN_G1AT_RLFAULT="drift:%d:%s"%(z,r))
        if top!="stock": e["KILN_G1AT_TOPRATIO"]=top
        yield (top,T,z,r,a), e
def run(j):
    k,e=j; env=dict(os.environ, **BASE); env.update({x:str(y) for x,y in e.items()})
    if "KILN_G1AT_TOPRATIO" not in e: env.pop("KILN_G1AT_TOPRATIO", None)
    p=subprocess.run([EXE],env=env,capture_output=True,text=True,errors="replace",timeout=3400); return k,p.stdout+p.stderr
res=collections.defaultdict(collections.Counter)
with ThreadPoolExecutor(THREADS) as ex:
    for k,t in ex.map(run, list(jobs())):
        st=re.search(r'autotune: state \d+ \((\w+(?: \w+)?)\)',t); rs=re.search(r'reason "(.*?)"',t)
        state=st.group(1) if st else '?'; reason=rs.group(1)[:40] if rs else ''
        z=k[2]; miss=0; ended=None; ncyc_after=0
        for m in re.finditer(r"ATRESP cyc (\d+) zone (\d) n (\d+) period (\d+) h ([\d.]+) A (-?[\d.]+) start (\d+)", t):
            c,zz,h,a,s=int(m.group(1)),int(m.group(2)),float(m.group(5)),float(m.group(6)),int(m.group(7))
            if zz!=z: continue
            if s>=k[4]: ncyc_after+=1
            if c<=2 or a<0: continue
            if a>=max(0.07*h,0.02): miss=0
            else:
                miss+=1
                if miss>=3 and ended is None: ended=c
        if state=='DONE' and 'relay measured' in reason: verdict='ACCEPTED' if ended is None else 'ended by check'
        else: verdict='other: '+state+' '+reason[:25]
        res[k[4]][verdict]+=1
        print(k,state,reason[:30],'cycles after inject',ncyc_after,'check would end at cyc',ended,flush=True)
for a in sorted(res): print('inject at',a,dict(res[a]))
