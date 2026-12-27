import sys,os,re,subprocess,tempfile,shutil
sys.path.insert(0,'C:/wt/g3pulse_ua8p7s/docs/sim/data/g3early')
os.environ['G3E_WORK']='C:/wt/g3pulse_out/work_fx'; os.makedirs('C:/wt/g3pulse_out/work_fx',exist_ok=True)
import g3early_grid as G
from concurrent.futures import ThreadPoolExecutor
exes=sys.argv[1:3]; outp=sys.argv[3]
rows=[]
for p,(env,gs) in G.PLANTS.items():
    for g in gs:
        for cone in ("04","6"):
            for ct in (1,0):
                rows.append((p,g,18,cone,ct))
def run(a):
    p,g,st,cone,ct,exe=a
    env=dict(os.environ,RX_MAX_H="60",RX_FILE=G.gfile(g),RX_PROF=str(G.CONE_PROF[cone]),RX_START_C=str(st),RX_NOISE_C="0",RX_SEED="11")
    env.pop("RX_QUIET",None); env.pop("RX_NOCT",None); env.update(G.PLANTS[p][0])
    if not ct: env["RX_NOCT"]="1"
    cwd=tempfile.mkdtemp(prefix="fx_")
    try: pr=subprocess.run([exe],env=env,cwd=cwd,capture_output=True,text=True,errors='replace',timeout=3000)
    finally: shutil.rmtree(cwd,ignore_errors=True)
    t=pr.stdout+pr.stderr
    S={}
    for m in re.finditer(r"^\s+t=\s*(\d+) s seg \d+ sp ([\d.-]+) \| S ([\d. -]+) \|",t,re.M):
        S[int(m.group(1))]=(float(m.group(2)),[float(x) for x in m.group(3).split()])
    r=re.search(r"^RESULT \S+ hours ([\d.]+) cone_bot_mid_top ([-\d.+]+) ([-\d.+]+) ([-\d.+]+)",t,re.M)
    tr=re.search(r"^TRIP .*?t=(\d+) s",t,re.M)
    return S,(r.groups() if r else None),(tr.group(1) if tr else None)
jobs=[(p,g,st,cone,ct,e) for (p,g,st,cone,ct) in rows for e in exes]
with ThreadPoolExecutor(6) as ex: res=list(ex.map(run,jobs))
out=open(outp,'w')
worst=0
for i,(p,g,st,cone,ct) in enumerate(rows):
    a=res[2*i]; b=res[2*i+1]
    d=[]
    for tt in (600,1200,1800,2400,3000,3600):
        if tt in a[0] and tt in b[0]:
            d.append(max(abs(x-y) for x,y in zip(a[0][tt][1],b[0][tt][1])))
    dm=max(d) if d else None
    if dm: worst=max(worst,dm)
    line="%s|%s|%d|%s|ct%d  firsthour max|dS| %s  base %s trip %s  new %s trip %s"%(p,g,st,cone,ct,('%.2f'%dm if dm is not None else 'na'),a[1],a[2],b[1],b[2])
    print(line); out.write(line+"\n")
print('worst first-hour |dS|',worst)
