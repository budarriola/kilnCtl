import sys as _s; _s.path.insert(0,r'C:\wt\atp4meas_oso9zn\docs\sim\data\ownerkiln')
import ownerkiln_rows as ork
import os,subprocess,sys,re,json,itertools
from concurrent.futures import ThreadPoolExecutor
EX={"base":r"C:\wt\atfall_scratch\out_base\kilnctl_host_tests_sim_tube_study.exe","new":r"C:\wt\atfall_scratch\out_new\kilnctl_host_tests_sim_tube_study.exe"}
mode=sys.argv[1]  # mode 1 settle, 2 dwell
outf=sys.argv[2]; lo=int(sys.argv[3]); hi=int(sys.argv[4])
brs=[("nom","cone6",{}),("high","cone6",{"KILN_TUBE_MAXRAMP":"150"})]
jobs=[]
for (br,lv,ex),ct,z,rem,dl,eng in itertools.product(brs,["on","off"],[0,1,2],[0,0.3,0.6,0.8],[120,600,1800,3600],["base","new"]):
    jobs.append((br,lv,ex,ct,z,rem,dl,eng))
jobs=jobs[lo:hi]
def go(j):
    br,lv,ex,ct,z,rem,dl,eng=j
    e=dict(os.environ)
    e.update({"KILN_TUBE_PART":"ownerreal","KILN_OWNERREAL_VARIANTS":"3","KILN_TUBE_REAL_STOP":"1","KILN_G1AT_ATONLY":"1","KILN_TUBE_KILNMAX":"1355","KILN_OWNERKILN_BRACKET":br,"KILN_TUBE_TTEST":"1222.2"})
    if ct=="on": e["KILN_TUBE_CT"]="1"; e["KILN_ATHIGH_RELIEF"]="1"
    e.update(ex); e["KILN_TUBE_BDKILL"]=f"{z},{dl},{rem},{mode}"
    p=subprocess.run([EX[eng]],capture_output=True,text=True,env=e)
    t=p.stdout
    r=dict(br=br,ct=ct,z=z,rem=rem,dl=dl,eng=eng)
    m=re.search(r"BDKILL zone .* injected at t=(\d+) s \(lowering seen at (\d+) s\), level ([\d.]+) phase (\d)",t)
    r["inj"]=int(m.group(1)) if m else None; r["level"]=float(m.group(3)) if m else None; r["ph_inj"]=int(m.group(4)) if m else None
    m=re.search(r"BDKILL end t=(\d+) s state (\d) peak true element after injection bottom ([\d.]+) middle ([\d.]+) top ([\d.]+)",t)
    if m: r["end"]=int(m.group(1)); r["peak"]=max(map(float,m.group(3,4,5)))
    m=re.search(r"autotune: state (\d) \((.*?)\) flags (\w+), ended at (\d+) s .*?dwell (\d+) s.*?reason \"(.*?)\"",t)
    if m: r["state"]=m.group(2); r["flags"]=m.group(3); r["aend"]=int(m.group(4)); r["dwell"]=int(m.group(5)); r["reason"]=m.group(6)[:80]
    m=re.search(r"false trip t=(\d+) s .*? ESP zone (\d): (.*?) --",t)
    if not m: m=re.search(r"trip t=(\d+) s .*?(ESP|Pico)[^:]*?: (.*?)(?: --|;|$)",t,re.M)
    r["trip"]=m.group(0)[:90] if m else ""
    row=ork.autotune_row(t); sc=re.search(r"storable: (no|on request|automatic)",row); r["stor"]=sc.group(1) if sc else "?"
    r["kinds"]=len(re.findall(r"result zone \d.*kind [1-9]",t))
    return r
with ThreadPoolExecutor(4) as ex: res=list(ex.map(go,jobs))
with open(outf,"a") as f:
    for r in res: f.write(json.dumps(r)+"\n")
