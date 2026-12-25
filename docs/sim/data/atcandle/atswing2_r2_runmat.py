import subprocess,os,sys,time,re
exe,tag,mode=sys.argv[1],sys.argv[2],sys.argv[3]   # mode settle|long
rows=["33000:0.03,0.7161,0.9502:2:1100","33000:0.045,0.7161,0.9502:2:1100","33000:0.06,0.7161,0.9502:2:1100","33000:0.06,0.7161,0.9502:2:1000","33000:0.10,0.7161,0.9502:2:1000","33000:0.06,0.7161,0.9502:2:1222","22000:0.06,0.7161,0.9502:2:1222","33000:0.06,0.7161,0.9502:2:910","33000:0.03,0.7161,0.9502:2:910","22000:0.06,0.7161,0.9502:2:910","::2:910"]
if len(sys.argv)>4: rows=sys.argv[4].split(";")
out=open("mat_%s_%s.txt"%(tag,mode),"w")
for r in rows:
    env=dict(os.environ,KILN_TUBE_PART="atswmat",KILN_ATSW_ROWS=r)
    if mode=="long": env["KILN_M1_LONGWARM"]="1"
    t=time.time()
    p=subprocess.run([os.path.abspath(exe)],env=env,capture_output=True,text=True,errors="replace",timeout=3000)
    line=[x for x in p.stdout.splitlines() if x.startswith("ATSWMAT")]
    L=p.stderr.splitlines()
    last=max([i for i,x in enumerate(L) if x.startswith("SWMRUN")] or [0])
    sw=[tuple(map(float,x.split()[1:4])) for x in L[last:] if x.startswith("SWM ")]
    ratios=[s/h for s,b,h in sw if h>0]
    bars=[b/h for s,b,h in sw if h>0]
    res="%s | windows %d | min swing/h %.2f | bar/h %.2f | %.0fs"%(line[0] if line else "NO OUTPUT",len(sw),min(ratios) if ratios else float('nan'),bars[0] if bars else float('nan'),time.time()-t)
    print(res,flush=True); out.write(res+"\n"); out.flush()
