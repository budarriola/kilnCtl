import os,re,subprocess
from concurrent.futures import ThreadPoolExecutor
R="C:/wt/atp4meas_scratch/res"; G3="C:/wt/atp4meas_oso9zn/docs/sim/data/g1slow_plants/R_0_22000.txt"
prof={l.split()[1]:l for l in open(G3) if l.startswith("RXPROF ")}
sets=[("nom","on","new","cone6"),("nom","on","base","default"),("nom","off","new","cone6"),("nom","off","base","default"),
      ("asrun","on","new","default"),("asrun","on","base","default")]
jobs=[(s,p) for s in sets for p in ("15","14")]
def go(j):
    (br,ct,v,lv),p=j
    gf=f"{R}/{v}_{br}_{ct}/gains_{br}_ct{ct}_{lv}_relay.txt"
    tmp=f"C:/wt/atp4meas_scratch/f2/{v}_{br}_{ct}_{lv}_p{p}.rx"
    open(tmp,"w",newline="\n").write(open(gf).read()+prof[p].strip()+"\n")
    e=dict(os.environ,KILN_OWNERKILN_BRACKET=br,RX_VARIANT="3",RX_MAX_H="48",RX_QUIET="1",RX_KILN_MAX="1355",RX_FILE=tmp,RX_PROF=p)
    if ct=="off": e["RX_NOCT"]="1"
    o=subprocess.run(["C:/wt/atp4meas_scratch/new/kilnctl_host_tests_sim_realexec.exe"],capture_output=True,text=True,env=e).stdout
    r=re.search(r"RESULT .*",o); row=re.search(r"ROW .*",o)
    fin=re.search(r"finished (\d) faulted (\d)",o)
    return (j,r and r.group(0),fin and fin.groups(),[l[:200] for l in o.splitlines() if "TRIP" in l][:2])
os.makedirs("f2",exist_ok=True)
with ThreadPoolExecutor(4) as ex: res=list(ex.map(go,jobs))
with open("f2/table.txt","w") as f:
    for j,r,fin,t in res:
        (br,ct,v,lv),p=j
        f.write(f"{br} sens {ct} {v}-{lv}-set cone{'6' if p=='15' else '04'} | {r} | fin/fault {fin} | {t}\n")
print(open("f2/table.txt").read())
