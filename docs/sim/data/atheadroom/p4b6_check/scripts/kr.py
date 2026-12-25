import os,subprocess,sys,re
from concurrent.futures import ThreadPoolExecutor
O=r'C:\wt\atp4b6_res\out_opt4\kilnctl_host_tests_sim_tube_study.exe'
def go(a):
    ct,dl=a
    e=dict(os.environ); e.update({"KILN_TUBE_PART":"ownerreal","KILN_OWNERREAL_VARIANTS":"3","KILN_TUBE_REAL_STOP":"1","KILN_G1AT_ATONLY":"1","KILN_TUBE_KILNMAX":"1355","KILN_OWNERKILN_BRACKET":"high","KILN_TUBE_TTEST":"1222.2","KILN_TUBE_MAXRAMP":"150","KILN_TUBE_BDKILL":f"1,{dl},0.8,2"})
    if ct=="on": e["KILN_TUBE_CT"]="1"; e["KILN_ATHIGH_RELIEF"]="1"
    t=subprocess.run([O],capture_output=True,text=True,env=e).stdout
    open(f"kr_{ct}_{dl}.txt","w").write(t)
    return ct,dl,[l[:300] for l in t.splitlines() if re.search(r"K_i err|result zone|^BDKILL|storable|RXGAINS|autotune: state",l)]
with ThreadPoolExecutor(4) as ex:
    for r in ex.map(go,[(c,d) for c in ("on","off") for d in (120,600,1800,3600)]):
        print(r[0],r[1]); print("\n".join(r[2]))
