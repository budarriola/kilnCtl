"""AGEWATCH phase 1c job runner. ROOT = scratch folder (env AW1C_ROOT, default C:\\wt\\agewatch1c_s); at most PAR simulations at once.
Every job runs sim_agewatch with the mains and sensor model on (AW_MAINS=1, a gain error per zone and series AW_GAIN=1)."""
import subprocess, os, time, sys
ROOT=os.environ.get("AW1C_ROOT", r"C:\wt\agewatch1c_s")
EXE=os.environ.get("AW1C_EXE", os.path.join(ROOT,"exe","aw1.exe"))
OUT=os.path.join(ROOT,"out"); TR=os.path.join(ROOT,"tr"); PL=os.path.join(ROOT,"plants")
PLANTS={"ok2":("ok2.txt",{}),"ok5":("ok5.txt",{"AW_NO10":"1"}),"large":("large.txt",{}),"small":("small.txt",{}),
        "oz22":("oz22.txt",{"RX_ONEZONE":"1"}),"oz44":("oz44.txt",{"RX_ONEZONE":"1"})}
BASE={"AW_MAINS":1,"AW_GAIN":1,"AW_MIX":1,"RX_CT_EVERY":os.environ.get("AW1C_EVERY","30")}  # RX_CT_EVERY: a sample every 30 s while the relay stays on
def run(jobs, par=8):
    pend=[j for j in jobs if not os.path.exists(os.path.join(OUT,j[0]+".done"))]
    running=[]
    while pend or running:
        for r in list(running):
            n,p,of=r
            if p.poll() is not None:
                of.close(); open(os.path.join(OUT,n+".done"),"w").write(str(p.returncode)); running.remove(r)
        while pend and len(running)<par:
            n,pl,env=pend.pop(0); f,pe=PLANTS[pl]
            e=dict(os.environ); e.update(pe); e.update({"AW_FILE":os.path.join(PL,f),"AW_TRACE":TR,"AW_TAG":n}); e.update({k:str(v) for k,v in BASE.items()}); e.update({k:str(v) for k,v in env.items()})
            of=open(os.path.join(OUT,n+".txt"),"w")
            running.append((n,subprocess.Popen([EXE],env=e,stdout=of,stderr=subprocess.STDOUT),of))
        time.sleep(2)
def zone_of(pl,z): return -1 if pl.startswith("oz") else z
