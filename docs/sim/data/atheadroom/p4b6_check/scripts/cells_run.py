import subprocess,os,sys
from concurrent.futures import ThreadPoolExecutor
ork=r'C:\wt\atp4b6_l764pj\docs\sim\data\ownerkiln\ownerkiln_rows.py'
D={"base":r'C:\wt\atp4b6_res\out_base',"new":r'C:\wt\atp4b6_res\out_ut'}
jobs=[(v,b,c) for v in D for b in ("low","nom","high","asrun") for c in ("on","off")]
def go(j):
    v,b,c=j; o=rf'C:\wt\atp4b6_res\cells\{v}_{b}_{c}'
    os.makedirs(o,exist_ok=True)
    p=subprocess.run([sys.executable,ork,D[v],"--out",o,"--bracket",b,"--ct",c,"--rows","at"],capture_output=True,text=True)
    open(o+".log","w").write(p.stdout+p.stderr); return j,p.returncode
with ThreadPoolExecutor(4) as ex:
    for r in ex.map(go,jobs): print(r,flush=True)
