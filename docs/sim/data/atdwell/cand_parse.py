import os,re,sys,csv,subprocess,glob
from concurrent.futures import ThreadPoolExecutor
D="<scratch>/cand"; BASE="<scratch>/base"
RX="<scratch>/build/kilnctl_host_tests_sim_realexec.exe"
G3="C:/wt/skipdwell_lxa5ff/docs/sim/data/g1slow_plants/R_0_22000.txt"
prof={l.split()[1]:l for l in open(G3).read().splitlines() if l.startswith("RXPROF ")}
def parse_at(path):
    t=open(path).read(); r={}
    m=re.search(r"autotune: state \d+ \((.*?)\) flags 0x(\w+), ended at \d+ s \(([\d.]+) h\), T_test (\S+) C, dwell (\d+) s, peak \S+ C, reason \"(.*?)\"",t)
    if not m: return None
    r.update(state=m.group(1),flags=m.group(2),end_h=float(m.group(3)),T=m.group(4),dwell_s=int(m.group(5)),reason=m.group(6)[:60])
    for z in range(3):
        m=re.search(r"result zone %d \(\w+\): kind (\d+) flags 0x(\w+) K (\S+) C tau (\S+) s L (\S+) s .*?Kp (\S+) Ti (\S+) s"%z,t)
        if m: r.update({f"kind{z}":m.group(1),f"K{z}":m.group(3),f"tau{z}":m.group(4),f"L{z}":m.group(5),f"Kp{z}":m.group(6),f"Ti{z}":m.group(7)})
    m=re.search(r"guard trips during the autotune.*?: (\d+)",t); r["trips"]=m.group(1) if m else ""
    return r
def fire(gains,br,cp):
    gf=gains+f".p{cp}.rx"
    open(gf,"w",newline="\n").write(open(gains).read()+prof[cp]+"\n")
    env=dict(os.environ,KILN_OWNERKILN_BRACKET=br,RX_VARIANT="3",RX_MAX_H="48",RX_QUIET="1",RX_KILN_MAX="1355",RX_FILE=gf,RX_PROF=cp)
    p=subprocess.run([RX],env=env,capture_output=True,text=True,timeout=7200)
    r=re.search(r"RESULT .*? hours ([\d.]+) cone_bot_mid_top ([-+\d.]+) ([-+\d.]+) ([-+\d.]+) peakS .*? trips (\d+)",p.stdout)
    return r.groups() if r else None
def one(a):
    c,br,lvl=a
    d=(BASE+"/"+br) if c=="C0" else f"{D}/{c}_{br}"
    f=glob.glob(f"{d}/at_{br}_cton_{lvl}_relay.txt")
    if not f: return None
    r=parse_at(f[0]); 
    if r is None: return None
    r.update(cand=c,bracket=br,level=lvl)
    g=f"{d}/gains_{br}_cton_{lvl}_relay.txt"
    for cp,n in (("14","c04"),("15","c6"),("16","c10")):
        if os.path.exists(g):
            x=fire(g,br,cp)
            r.update({n+"_h":x[0],n+"_bot":x[1],n+"_mid":x[2],n+"_top":x[3],n+"_trips":x[4]} if x else {n+"_h":"nores"})
    return r
if __name__=="__main__":
    cs=sys.argv[1].split(","); jobs=[(c,b,l) for c in cs for b in ("nom","low","high","asrun") for l in ("cone6","default")]
    with ThreadPoolExecutor(6) as ex: res=[x for x in ex.map(one,jobs) if x]
    keys=[]; [keys.append(k) for r in res for k in r if k not in keys]
    w=csv.DictWriter(open(sys.argv[2],"w",newline=""),keys); w.writeheader(); w.writerows(res)
