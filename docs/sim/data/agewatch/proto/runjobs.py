import subprocess, sys, os, json, time
EXE=os.environ.get("AWEXE", r"C:\wt\agewatch_s\snap2\aw.exe")
OUT=r"C:\wt\agewatch_s\out"; TR=r"C:\wt\agewatch_s\tr"; PL=r"C:\wt\agewatch_s\plants"
PLANTS={"ok2":("ok2.txt",{}),"ok5":("ok5.txt",{"AW_NO10":"1"}),"large":("large.txt",{}),"small":("small.txt",{}),
        "oz22":("oz22.txt",{"RX_ONEZONE":"1"}),"oz44":("oz44.txt",{"RX_ONEZONE":"1"})}
def run(jobs, par=5):
    pend=[j for j in jobs if not os.path.exists(os.path.join(OUT,j[0]+".done"))]
    running=[]
    while pend or running:
        for r in list(running):
            n,p,of=r
            if p.poll() is not None:
                of.close(); open(os.path.join(OUT,n+".done"),"w").write(str(p.returncode)); running.remove(r)
        while pend and len(running)<par:
            n,pl,env=pend.pop(0); f,pe=PLANTS[pl]
            e=dict(os.environ); e.update(pe); e.update({"AW_FILE":os.path.join(PL,f),"AW_TRACE":TR,"AW_TAG":n}); e.update({k:str(v) for k,v in env.items()})
            of=open(os.path.join(OUT,n+".txt"),"w")
            running.append((n,subprocess.Popen([EXE],env=e,stdout=of,stderr=subprocess.STDOUT),of))
        time.sleep(2)

