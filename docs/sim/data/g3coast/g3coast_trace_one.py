import sys,os,time
sys.path.insert(0,"C:/wt/g3coast_k796fc/docs/sim/data/g3early")
import g3early_grid as G, subprocess
exe,key=sys.argv[1:3]
p,g,st,cone,ct,nz=key.split("|"); st=int(st); ct=int(ct[2:]); nz=float(nz[1:])
env=dict(os.environ,RX_MAX_H="3",RX_TRACE="C:/wt/g3coast_k796fc_out/tr.csv",RX_FILE=G.gfile(g),RX_PROF=str(G.CONE_PROF[cone]),RX_START_C=str(st),RX_NOISE_C=str(nz),RX_SEED="11")
env.update(G.PLANTS[p][0]); env.pop("RX_NOCT",None)
if not ct: env["RX_NOCT"]="1"
t=time.time()
r=subprocess.run([exe],env=env,capture_output=True,text=True,errors="replace",cwd=os.environ.get("TEMP"))
o=r.stdout+r.stderr
print(len(o.splitlines()),"lines",time.time()-t,"s")
open(sys.argv[3],"w").write(o)
