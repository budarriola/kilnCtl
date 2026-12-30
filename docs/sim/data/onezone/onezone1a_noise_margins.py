import os, re, subprocess, sys, csv, tempfile, shutil, itertools
from concurrent.futures import ThreadPoolExecutor
EXE=sys.argv[1]; D="C:/wt/onezone1a_ha585v/docs/sim/data/onezone"
PID = {"c04h0": 0, "c04h10": 14, "c6h0": 1, "c6h10": 15, "c10h0": 2, "c10h10": 16}
src=[r for r in csv.DictReader(open(D+"/fs_weak_fix_s1.csv")) if r["finshort"]=="yes"]
jobs=[(r,n) for r in src for n in ("0","1","2")]
def run(a):
    r,n=a
    env=dict(os.environ,RX_ONEZONE="1",RX_FILE="%s/reh_v%s_c%s.txt"%(D,r["v"],r["ctot"]),RX_PROF=str(PID[r["prof"]]),RX_QUIET="1",RX_PWR_X=r["power"],RX_J7SRC="1",RX_J7_SHADOW="1",RX_J7_BIAS="0.4",RX_J7MARGIN="1",RX_NOISE_C=n)
    if r["ct"]=="0": env["RX_NOCT"]="1"
    cwd=tempfile.mkdtemp()
    try: t=subprocess.run([EXE],env=env,cwd=cwd,capture_output=True,text=True,errors="replace",timeout=3000).stdout
    finally: shutil.rmtree(cwd,ignore_errors=True)
    m=re.search(r"^ROW .*?finished (\d) faulted (\d)",t,re.M); g=re.search(r"J7MARGIN nb (\d+) d90 (\S+) wd (\S+) rate (\S+)",t)
    return dict(v=r["v"],ctot=r["ctot"],power=r["power"],ct=r["ct"],prof=r["prof"],noise=n,outcome=("fault" if m and m.group(2)=="1" else "short" if m and m.group(1)=="1" else "?"),d90=g.group(2) if g else "",wd=g.group(3) if g else "",rate=g.group(4) if g else "")
with ThreadPoolExecutor(6) as ex: rows=list(ex.map(run,jobs))
w=csv.DictWriter(open(sys.argv[2],"w",newline=""),list(rows[0])); w.writeheader(); w.writerows(rows)
for n in ("0","1","2"):
    rs=[r for r in rows if r["noise"]==n]; sh=[r for r in rs if r["outcome"]=="short"]
    f=lambda k:[float(r[k]) for r in rs if r[k] not in ("","nan")]
    print("noise",n,"rows",len(rs),"short",len(sh),"fault",len(rs)-len(sh),"min d90 %.2f (limit -0.75) min wd %.2f (limit -1.0) min rate %.3f (limit -0.5) max rate %.3f (limit 0.3)"%(min(f("d90")),min(f("wd")),min(f("rate")),max(f("rate"))))
