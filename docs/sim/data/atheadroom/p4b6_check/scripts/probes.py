import sys as _s; _s.path.insert(0,r'C:\wt\atp4b6_l764pj\docs\sim\data\ownerkiln')
import ownerkiln_rows as ork
import os,subprocess,re,json
from concurrent.futures import ThreadPoolExecutor
EX={"base":r'C:\wt\atp4b6_res\out_base\kilnctl_host_tests_sim_tube_study.exe',"new":r'C:\wt\atp4b6_res\out_ut\kilnctl_host_tests_sim_tube_study.exe'}
base={"KILN_TUBE_PART":"ownerreal","KILN_OWNERREAL_VARIANTS":"3","KILN_TUBE_REAL_STOP":"1","KILN_TUBE_TTEST":"1222.2","KILN_G1AT_ATONLY":"1","KILN_TUBE_KILNMAX":"1355","KILN_TUBE_CT":"1","KILN_ATHIGH_RELIEF":"1"}
cases=[]
def add(name,br,**kw): cases.append((name,br,kw))
for br in ["nom","low","high","asrun"]:
    for tag,r in [("t100",None),("t95",0.812),("t90",0.770),("t85",0.727),("t82",0.700),("t80",0.684),("t78",0.667),("t75",0.641),("t70",0.598)]:
        add(f"{br}_{tag}",br,**({} if r is None else {"KILN_G1AT_TOPRATIO":str(r)}))
for br in ["nom","high"]:
    for rp in ["150","600","900"]:
        add(f"{br}_ramp{rp}",br,KILN_TUBE_MAXRAMP=rp)
        add(f"{br}_t85_ramp{rp}",br,KILN_TUBE_MAXRAMP=rp,KILN_G1AT_TOPRATIO="0.727")
    add(f"{br}_pwr120_t80",br,KILN_TUBE_PWR="1.2",KILN_G1AT_TOPRATIO="0.684")
    add(f"{br}_pwr085",br,KILN_TUBE_PWR="0.85")
for br in ["nom","asrun","high"]:
    for tag,r in [("t90",0.770),("t80",0.684)]:
        add(f"{br}_def_{tag}",br,KILN_G1AT_TOPRATIO=str(r),NOTT="1")
def go(a):
    eng,(name,br,kw)=a
    e=dict(os.environ); e.update(base); e["KILN_OWNERKILN_BRACKET"]=br
    for k,v in kw.items():
        if k=="NOTT": e.pop("KILN_TUBE_TTEST",None)
        else: e[k]=v
    t=subprocess.run([EX[eng]],capture_output=True,text=True,env=e).stdout
    r=dict(case=name,eng=eng)
    m=re.search(r"autotune: state (\d) \((.*?)\) flags (\w+), ended at (\d+) s .*?T_test (\S+) C.*?reason \"(.*?)\"",t)
    if m: r.update(state=m.group(2),flags=m.group(3),end=int(m.group(4)),T=m.group(5),reason=m.group(6)[:90])
    row=ork.autotune_row(t); sc=re.search(r"storable: (no|on request|automatic)",row); r["stor"]=sc.group(1) if sc else "?"
    r["kinds"]="".join(re.findall(r"result zone \d.*?kind (\d)",t))
    return r
with ThreadPoolExecutor(4) as ex: res=list(ex.map(go,[(e,c) for c in cases for e in ("base","new")]))
with open("res/probes.jsonl","w") as f:
    for r in res: f.write(json.dumps(r)+"\n")
