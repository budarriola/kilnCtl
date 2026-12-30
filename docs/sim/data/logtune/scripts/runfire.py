import subprocess, os, re, sys, json, itertools
from concurrent.futures import ThreadPoolExecutor
from mk import write
EXE='C:/wt/logtune_scratch/fire/exe/kilnctl_host_tests_sim_realexec.exe'
def run(tag,rxfile,prof,bracket,extra=None,seed=None):
    e=dict(os.environ,KILN_OWNERKILN_BRACKET=bracket,RX_VARIANT='3',RX_MAX_H='48',RX_QUIET='1',RX_KILN_MAX='1355',RX_FILE=rxfile,RX_PROF=str(prof))
    if seed is not None: e['RX_SEED']=str(seed)
    if extra: e.update(extra)
    try: o=subprocess.run([EXE],env=e,capture_output=True,text=True,timeout=1200).stdout
    except Exception as ex: return tag,'ERR '+str(ex)
    return tag,o
def parse(o):
    r=re.search(r'RESULT .*? hours ([\d.]+) cone_bot_mid_top ([-+\d.nainf]+) ([-+\d.nainf]+) ([-+\d.nainf]+) peakS ([\d.]+) ([\d.]+) ([\d.]+) trips (\d+)',o)
    trips=re.findall(r'TRIP [^\n]*? zone (\d) guard (\d+) \(([^)]*)\)',o)
    st=re.search(r'RESULT [^\n]*',o)
    return dict(result=st.group(0)[:300] if st else o[-300:], hours=float(r.group(1)) if r else None, cone=[float(x) for x in r.group(2,3,4)] if r else None, trips=int(r.group(8)) if r else None, trip_list=sorted(set(trips)))
def matrix(sets,brackets,profs,extras,seeds=(None,),workers=8):
    jobs=[]
    for (sn,f),b,p,(en,ex),sd in itertools.product(sets.items(),brackets,profs,extras.items(),seeds):
        jobs.append((f"{sn}|{b}|{p}|{en}|{sd}",f,p,b,ex,sd))
    out={}
    with ThreadPoolExecutor(workers) as pool:
        for tag,o in pool.map(lambda j: run(*j),jobs): out[tag]=(parse(o) if not o.startswith('ERR') else {'err':o}); 
    return out
