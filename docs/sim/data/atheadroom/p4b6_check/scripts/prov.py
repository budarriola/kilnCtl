import os,subprocess,sys,re,json
from concurrent.futures import ThreadPoolExecutor
EXE=sys.argv[2]; DBG=len(sys.argv)>3
base={"KILN_TUBE_PART":"ownerreal","KILN_OWNERREAL_VARIANTS":"3","KILN_TUBE_REAL_STOP":"1","KILN_TUBE_TTEST":"1222.2","KILN_G1AT_ATONLY":"1","KILN_TUBE_KILNMAX":"1355","KILN_TUBE_CT":"1","KILN_ATHIGH_RELIEF":"1"}
if DBG: base["KILN_HRDBG"]="1"
cases=[]
def add(name,br,**kw): cases.append((name,br,kw))
for br in ["nom","low","high","asrun"]:
    for tag,r in [("t100",None),("t95",0.812),("t90",0.770),("t85",0.727),("t82",0.700),("t80",0.684),("t78",0.667),("t75",0.641),("t70",0.598)]:
        kw={} if r is None else {"KILN_G1AT_TOPRATIO":str(r)}
        add(f"{br}_{tag}",br,**kw)
for br in ["nom","high"]:
    for rp in ["150","600","900"]:
        add(f"{br}_ramp{rp}",br,KILN_TUBE_MAXRAMP=rp)
        add(f"{br}_t85_ramp{rp}",br,KILN_TUBE_MAXRAMP=rp,KILN_G1AT_TOPRATIO="0.727")
    add(f"{br}_pwr120_t80",br,KILN_TUBE_PWR="1.2",KILN_G1AT_TOPRATIO="0.684")
    add(f"{br}_pwr085",br,KILN_TUBE_PWR="0.85")
# default level too (drop TTEST)
for br in ["nom","asrun","high"]:
    for tag,r in [("t90",0.770),("t80",0.684)]:
        add(f"{br}_def_{tag}",br,KILN_G1AT_TOPRATIO=str(r),NOTT="1")
keep=re.compile(r"(autotune: state|  T_test |element weak|falling|zone \d.*(dead|weak))")
def go(c):
    name,br,kw=c
    e=dict(os.environ); e.update(base); e["KILN_OWNERKILN_BRACKET"]=br
    for k,v in kw.items():
        if k=="NOTT": e.pop("KILN_TUBE_TTEST",None)
        else: e[k]=v
    p=subprocess.run([EXE],capture_output=True,text=True,env=e)
    o=f"{sys.argv[1]}/{name}"
    open(o+".out","w").write("\n".join(l[:400] for l in p.stdout.splitlines() if keep.search(l))+"\n")
    open(o+".f","w").write("\n".join(l for l in p.stderr.splitlines() if l.startswith("HRDBG F"))+"\n")
    open(o+".r","w").write("\n".join(l for l in p.stderr.splitlines() if l.startswith("HRDBG R") or l.startswith("HRDBG C"))+"\n")
    open(o+".hit","w").write(str(len(re.findall(r"element weak or dead|falling at full command",p.stdout+p.stderr)))+"\n")
    print("done",name,flush=True)
os.makedirs(sys.argv[1],exist_ok=True)
with ThreadPoolExecutor(4) as ex: list(ex.map(go,cases))
open(sys.argv[1]+"/ALLDONE","w").write("x")
