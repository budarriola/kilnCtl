import subprocess, sys, os, itertools
from concurrent.futures import ThreadPoolExecutor
W="C:/wt/atp4meas_scratch"
drv="C:/wt/atp4meas_oso9zn/docs/sim/data/ownerkiln/ownerkiln_rows.py"
jobs=[]
for br in ["nom","high","low","asrun"]:
  for ct in ["on","off"]:
    for v in ["new","base"]:
      jobs.append((v,br,ct,[]))
for br in ["nom","high"]:
  for v in ["new","base"]:
    jobs.append((v,br,"on",["--zones","1"]))
def run(j):
    v,br,ct,x=j
    tag="%s_%s_%s%s"%(v,br,ct,"_z1" if x else "")
    out=f"{W}/res/{tag}"
    cmd=[sys.executable,drv,f"{W}/{v}","--out",out,"--bracket",br,"--ct",ct]+x
    r=subprocess.run(cmd,capture_output=True,text=True)
    open(f"{W}/res/{tag}.log","w").write(r.stdout+r.stderr+"\nEXIT %d\n"%r.returncode)
    open(f"{W}/res/done.txt","a").write(tag+" %d\n"%r.returncode)
with ThreadPoolExecutor(4) as ex: list(ex.map(run,jobs))
open(f"{W}/res/ALLDONE","w").write("x")
