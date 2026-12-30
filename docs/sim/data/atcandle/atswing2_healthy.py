import subprocess, os, sys, itertools
from concurrent.futures import ThreadPoolExecutor
rows=[]
for T in (910,1000):
    for r in ("::0","::2","22000::2","33000::2","33000:0.03,0.7161,0.9502:2","33000:0.045,0.7161,0.9502:2","33000:0.06,0.7161,0.9502:2","33000:0.10,0.7161,0.9502:2","22000:0.06,0.7161,0.9502:2","22000:0.03,0.7161,0.9502:2"):
        rows.append((False,r+":%d"%T))
for T in (910,1000,1100):
    for r in ("::0","::2","22000::2","33000::2"):
        rows.append((True,r+":%d"%T))
jobs=[(oz,lw,r) for (oz,r) in rows for lw in (False,True)]
def run(j):
    oz,lw,r=j
    env=dict(os.environ,KILN_TUBE_PART="atswmat",KILN_ATSW_ROWS=r)
    if oz: env["KILN_ONEZONE"]="1"
    if lw: env["KILN_M1_LONGWARM"]="1"
    p=subprocess.run(["./t.exe"],env=env,capture_output=True,text=True,errors="replace",timeout=3000)
    l=[x for x in p.stdout.splitlines() if x.startswith("ATSWMAT")]
    return "%s|%s|%s"%("one" if oz else "three","long" if lw else "settle",l[0] if l else "NO OUTPUT")
with ThreadPoolExecutor(8) as ex:
    out=list(ex.map(run,jobs))
open("healthy.txt","w").write("\n".join(out)+"\n")
open("healthy.done","w").write("x")
