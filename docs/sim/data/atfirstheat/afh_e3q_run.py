import os,re,subprocess,sys,csv,tempfile,shutil
from concurrent.futures import ThreadPoolExecutor
EXE=sys.argv[1]; OUT=sys.argv[2]
PRESETS=["small_tau15","small_tau15_b20","small_tau30_b50","small_tau30_pwr0p7","small_tau30_pwr1p5","small_tau60_pwr1p5","size_20min_1z"]
CANDS=[("dev",0,0),("a",1,0),("b",2,0),("c",3,0),("d150",0,150)]
def run(j):
    pre,(cn,c,cr),wz=j
    env=dict(os.environ,KILN_AFH="1",KILN_AFH_CAND=str(c),KILN_AFH_CANDLE=str(cr),KILN_E3Q_SEEDS="1",KILN_E3Q_ONLY=pre,KILN_E3Q_TABLE="1")
    if wz: env["KILN_WZ"]="1"
    cwd=tempfile.mkdtemp(prefix="e3q_")
    try: p=subprocess.run([EXE],env=env,cwd=cwd,capture_output=True,text=True,errors="replace",timeout=3000)
    finally: shutil.rmtree(cwd,ignore_errors=True)
    t=p.stdout+p.stderr
    open(os.path.join(os.path.dirname(OUT),"e3q_raw_%s_%s_wz%d.txt"%(pre,cn,wz)),"w").write(t)
    return j,t
def parse(j,t):
    pre,(cn,c,cr),wz=j
    r=dict(preset=pre,cand=cn,wizsize=wz)
    ms=re.findall(r"^AFH %s cand \d+ first_on (-?\d+) (-?\d+) (-?\d+) \| \+1C (-?\d+) (-?\d+) (-?\d+) \| \+5C (-?\d+) (-?\d+) (-?\d+) \| \+20C (-?\d+) (-?\d+) (-?\d+).*?\| rel (-?\d+) (-?\d+) (-?\d+) \| over120 (\S+) \| ticks (\d+)"%pre,t,re.M)
    # the first AFH line of the preset with 3 zones' data and the long (main) run: take the one with most ticks
    if ms:
        m=max(ms,key=lambda x:int(x[-1]))
        g=[int(x) for x in m[:15]]
        r.update(first_on_s=max(g[0:3]),rise1_s=max(g[3:6]),rise5_s=max(g[6:9]),rise20_s=max(g[9:12]),over120_c=m[16-1] if False else m[15],run_ticks=m[16])
        r["rel_s"]=max(int(m[12]),int(m[13]),int(m[14]))
    m=re.search(r"E3Q run %s seed 1: state (\d+) flags (0x\w+) ticks (\d+) \(([\d.]+) h\) T_test (\S+)"%pre,t)
    if m: r.update(state=m.group(1),flags=m.group(2),end_h=m.group(4),T_test=m.group(5))
    m=re.search(r"E3Q fire %s seed 1 T_test \S+: M1 over (\S+) under (\S+)"%pre,t)
    if m: r.update(m1_over=m.group(1),m1_under=m.group(2))
    r["reports"]=";".join(re.findall(r"E3Q (?:STRESS )?REPORT (\S+ \S+): (\S+) beyond",t)[:0]) 
    r["report_lines"]=len(re.findall(r"E3Q REPORT",t)); r["fail_lines"]=len(re.findall(r"^\s*FAIL ",t,re.M))
    m=re.search(r"E3Q preset %s\s+1 runs: (\d+) done.*?(\d+) aborted"%pre,t)
    if m: r.update(done=m.group(1),aborted=m.group(2))
    m=re.search(r"bring-up trips (\d+)",t)
    r["bringup_trips"]=m.group(1) if m else ""
    return r
jobs=[(p,c,wz) for p in PRESETS for c in CANDS for wz in (0,1)]
with ThreadPoolExecutor(6) as ex: res=list(ex.map(run,jobs))
rows=[parse(j,t) for j,t in res]
keys=[]
for r in rows:
    for k in r:
        if k not in keys: keys.append(k)
with open(OUT,"w",newline="") as f:
    w=csv.DictWriter(f,keys); w.writeheader(); w.writerows(rows)
print(len(rows))
