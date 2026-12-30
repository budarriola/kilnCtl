import os,subprocess,sys,re,importlib.util
from concurrent.futures import ThreadPoolExecutor
spec=importlib.util.spec_from_file_location("orows","C:/wt/atp4meas_oso9zn/docs/sim/data/ownerkiln/ownerkiln_rows.py"); m=importlib.util.module_from_spec(spec); spec.loader.exec_module(m)
EXE="C:/wt/atp4meas_scratch/dbg/kilnctl_host_tests_sim_tube_study.exe"
nom={"KILN_OWNERKILN_BRACKET":"nom","KILN_TUBE_PART":"ownerreal","KILN_OWNERREAL_VARIANTS":"3","KILN_TUBE_REAL_STOP":"1","KILN_TUBE_TTEST":"1222.2","KILN_G1AT_ATONLY":"1","KILN_TUBE_KILNMAX":"1355","KILN_TUBE_CT":"1","KILN_ATHIGH_RELIEF":"1","KILN_HRDBG":"1","KILN_TUBE_NOISE":"1.0"}
def go(sd):
    e=dict(os.environ); e.update(nom)
    if sd: e["KILN_SIM_RNGSEED"]=str(sd)
    p=subprocess.run([EXE],capture_output=True,text=True,env=e)
    row=m.autotune_row(p.stdout)
    k=re.search(r"RXGAINS \S+.*? kinds (\d+)/(\d+)/(\d+)",p.stdout)
    kinds="/".join(m.KINDS.get(x,x) for x in k.groups()) if k else "n/a"
    mx=[l for l in p.stderr.splitlines() if l.startswith("HRDBG R max")]
    fire=[l for l in p.stderr.splitlines() if l.startswith("HRDBG C")]
    return sd,kinds,row,(mx[-1] if mx else ""),fire
with ThreadPoolExecutor(4) as ex: res=list(ex.map(go,range(0,6)))
with open("noise/nom_rows.txt","w") as f:
    for sd,kinds,row,mx,fire in res:
        f.write(f"seed {sd} | kinds {kinds} | {row[:520]} | {mx} | rule {fire}\n")
print(open("noise/nom_rows.txt").read())
