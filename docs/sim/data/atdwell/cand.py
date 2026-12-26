import os,re,sys,subprocess,csv,glob
from concurrent.futures import ThreadPoolExecutor
OK="C:/wt/skipdwell_lxa5ff/docs/sim/data/ownerkiln/ownerkiln_rows.py"; EXE="<scratch>/build"; OUT="<scratch>/cand"
CANDS={ "C0":{}, "C1":{"KILN_ATD_MIN":"60"}, "C2":{"KILN_ATD_MIN":"45"}, "C3":{"KILN_ATD_MIN":"30"},
 "C4":{"KILN_ATD_MIN":"60","KILN_ATD_WIN":"60"}, "C5":{"KILN_ATD_MIN":"45","KILN_ATD_WIN":"45"}, "C6":{"KILN_ATD_WIN":"90"},
 "C7":{"KILN_ATD_MIN":"60","KILN_ATD_TOL":"5"}, "C8":{"KILN_ATD_MIN":"60","KILN_ATD_PERZ":"1"},
 "C9":{"KILN_ATD_MIN":"45","KILN_ATD_WIN":"60","KILN_ATD_PERZ":"1"}, "C10":{"KILN_ATD_MIN":"60","KILN_ATD_WIN":"90","KILN_ATD_PERZ":"1"}}
def job(a):
    c,br=a; d=f"{OUT}/{c}_{br}"; os.makedirs(d,exist_ok=True)
    if os.path.exists(d+"/rows_summary.txt"): return a
    env=dict(os.environ,**CANDS[c])
    subprocess.run([sys.executable,OK,EXE,"--out",d,"--bracket",br,"--ct","on","--rows","at"],env=env,capture_output=True,text=True,timeout=20000)
    return a
if __name__=="__main__":
    cs=sys.argv[1].split(","); brs=sys.argv[2].split(",")
    with ThreadPoolExecutor(int(os.environ.get("J","6"))) as ex: list(ex.map(job,[(c,b) for c in cs for b in brs]))
