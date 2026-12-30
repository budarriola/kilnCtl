import subprocess,os,sys,time
exe=os.path.abspath("study.exe")
which=sys.argv[1]   # matrix | healthy
rows=[]
if which=="matrix":
    for r in ["33000:0.03,0.7161,0.9502:2:1100","33000:0.045,0.7161,0.9502:2:1100","33000:0.06,0.7161,0.9502:2:1100","33000:0.06,0.7161,0.9502:2:1000","33000:0.10,0.7161,0.9502:2:1000","33000:0.06,0.7161,0.9502:2:1222","22000:0.06,0.7161,0.9502:2:1222","33000:0.06,0.7161,0.9502:2:910","33000:0.03,0.7161,0.9502:2:910","22000:0.06,0.7161,0.9502:2:910","::2:910"]:
        rows.append((False,r))
else:
    for T in (910,1000):
        for r in ("::0","::2","22000::2","33000::2","33000:0.03,0.7161,0.9502:2","33000:0.045,0.7161,0.9502:2","33000:0.06,0.7161,0.9502:2","33000:0.10,0.7161,0.9502:2","22000:0.06,0.7161,0.9502:2","22000:0.03,0.7161,0.9502:2"):
            rows.append((False,r+":%d"%T))
    for T in (910,1000,1100):
        for r in ("::0","::2","22000::2","33000::2"):
            rows.append((True,r+":%d"%T))
sel=sys.argv[2] if len(sys.argv)>2 else "all"
out=open("ids_%s.txt"%which,"a")
for oz,r in rows:
    for lw in (False,True):
        env=dict(os.environ,KILN_TUBE_PART="atswmat",KILN_ATSW_ROWS=r)
        if oz: env["KILN_ONEZONE"]="1"
        if lw: env["KILN_M1_LONGWARM"]="1"
        p=subprocess.run([exe],env=env,capture_output=True,text=True,errors="replace",timeout=3000)
        L=[x for x in p.stdout.splitlines() if x.startswith("ATSW")]
        tag="%s|%s"%("one" if oz else "three","long" if lw else "settle")
        for x in L: out.write(tag+"|"+x+"\n")
        out.flush()
print("done",which)
