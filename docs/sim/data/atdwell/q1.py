import os,re,sys,subprocess,itertools,csv
from concurrent.futures import ThreadPoolExecutor
BASE="<scratch>/base"; OUT="<scratch>/q1"
RX="<scratch>/build/kilnctl_host_tests_sim_realexec.exe"
G3="C:/wt/skipdwell_lxa5ff/docs/sim/data/g1slow_plants/R_0_22000.txt"
prof={l.split()[1]:l for l in open(G3).read().splitlines() if l.startswith("RXPROF ")}
PL={"nomd":("nom","gains_nom_cton_default_relay.txt"),"nom":("nom","gains_nom_cton_cone6_relay.txt"),"high":("high","gains_high_cton_default_relay.txt"),"asrun":("asrun","gains_asrun_cton_default_relay.txt")}
def perturb(txt,e):  # e = percent error of the stored hold duty per zone (zones 0,1,2 = bottom, mid, top)
    out=[]
    for l in txt.splitlines():
        m=re.match(r"RXZ (\d) ",l)
        if m:
            z=int(m.group(1)); f=1+0.01*e[z]
            l=re.sub(r" k (\S+)",lambda mm:" k %.8g"%(float(mm.group(1))/f),l,count=1)
            if " lsrc 2" in l or " lsrc 1" in l:
                l=re.sub(r" alpha (\S+)",lambda mm:" alpha %.9g"%(float(mm.group(1))*f),l)
                l=re.sub(r" beta (\S+)",lambda mm:" beta %.9g"%(float(mm.group(1))*f),l)
        out.append(l)
    return "\n".join(out)+"\n"
def job(j):
    pl,e,cp=j; br,gfn=PL[pl]
    txt=open(f"{BASE}/{br}/{gfn}").read()
    name=f"{pl}_{'_'.join(str(x) for x in e)}_p{cp}"
    gf=f"{OUT}/{name}.txt"
    open(gf,"w",newline="\n").write(perturb(txt,e)+prof[cp]+"\n")
    env=dict(os.environ,KILN_OWNERKILN_BRACKET=br,RX_VARIANT="3",RX_MAX_H="48",RX_QUIET="1",RX_KILN_MAX="1355",RX_FILE=gf,RX_PROF=cp)
    rf=gf+'.res'
    if os.path.exists(rf): return tuple(eval(open(rf).read()))
    p=subprocess.run([RX],env=env,capture_output=True,text=True,timeout=7200)
    r=re.search(r"RESULT .*? hours ([\d.]+) cone_bot_mid_top ([-+\d.]+) ([-+\d.]+) ([-+\d.]+) peakS ([\d.]+) ([\d.]+) ([\d.]+) trips (\d+)",p.stdout)
    res=(pl,e,cp)+((r.group(1),r.group(2),r.group(3),r.group(4),r.group(8)) if r else ("","","","","noresult"))
    open(rf,"w").write(repr(res)); return res
if __name__=="__main__":
    plants=sys.argv[1].split(","); mags=[float(x) for x in sys.argv[2].split(",")]; cps=sys.argv[3].split(",")
    pats=[(0,0,0)]
    for m in mags:
        pats+=[(m,m,m),(-m,-m,-m),(m,0,0),(-m,0,0),(0,m,0),(0,-m,0),(0,0,m),(0,0,-m)]
    jobs=[(p,e,c) for p in plants for e in pats for c in cps]
    with ThreadPoolExecutor(int(os.environ.get("J","8"))) as ex: res=list(ex.map(job,jobs))
    w=csv.writer(open(sys.argv[4],"w",newline=""))
    w.writerow(["plant","err_bot","err_mid","err_top","profile","hours","cone_bot","cone_mid","cone_top","trips"])
    for r in res: w.writerow([r[0],*r[1],*r[2:]])
