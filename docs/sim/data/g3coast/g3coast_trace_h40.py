import sys,os,subprocess
sys.path.insert(0,"C:/wt/g3coast_k796fc/docs/sim/data/g3early")
import g3early_grid as G, g3early_review2_rows as R
exe,key,out=sys.argv[1:4]
p,g,st,pr,ct,nz=key.split("|"); st=int(st); ct=int(ct[2:]); nz=float(nz[1:])
env=dict(os.environ,RX_MAX_H="6",RX_FILE=R.withprof(g),RX_PROF="41",RX_START_C=str(st),RX_NOISE_C=str(nz),RX_SEED="11")
env.update(G.PLANTS[p][0]); env.pop("RX_NOCT",None)
if not ct: env["RX_NOCT"]="1"
r=subprocess.run([exe],env=env,capture_output=True,text=True,errors="replace",cwd=os.environ.get("TEMP"))
open(out,"w").write(r.stdout+r.stderr)
