import os, re, sys, json, subprocess, itertools
from concurrent.futures import ThreadPoolExecutor
OK='C:/wt/tcfilt_8odoae/docs/sim/data/ownerkiln'; sys.path.insert(0, OK)
import ownerkiln_rows as ok
TUBE='<scratch>/build/kilnctl_host_tests_sim_tube_study.exe'
def run(job):
    plant,noise,seed,g1m,fault = job
    nz = {'1z':0,'3z':1}[plant]
    NO={'none':None,'decay':(8,1.5,7200),'c8':(8,8,1),'c15':(15,15,1)}[noise]
    e=dict(os.environ); e['KILN_OWNERKILN_BRACKET']='nom'
    if NO: e['KILN_TCNOISE_LEVEL']='%d,%g,%g,%g,940,%d'%(nz,NO[0],NO[1],NO[2],seed)
    if g1m: e['KILN_G1MEAN']='1'
    base={'KILN_TUBE_PART':'ownerreal','KILN_OWNERREAL_VARIANTS':'3','KILN_TUBE_REAL_STOP':'1','KILN_TUBE_TTEST':ok.T_TEST_CONE6,'KILN_G1AT_ATONLY':'1','KILN_TUBE_KILNMAX':ok.KILN_MAX,'KILN_TUBE_CT':'1','KILN_ATHIGH_RELIEF':'1'}
    if plant=='1z': base.update({'KILN_ONEZONE':'1','KILN_OWNERKILN_ONEZ_TC':'top'})
    if fault: base['KILN_G1AT_RLFAULT']=fault[0]; base['KILN_G1AT_RLAT']=str(fault[1])
    e.update(base)
    o=subprocess.run([TUBE],capture_output=True,text=True,env=e,timeout=3600).stdout
    r=dict(plant=plant,noise=noise,seed=seed,g1m=g1m,fault=fault)
    m=re.search(r'autotune: state (\d+) .*?ended at (\d+) s .*?T_test (\d+) C, dwell (\d+) s, peak (\d+) C, reason "([^"]*)"',o)
    if m: r.update(end_s=int(m.group(2)),dwell_s=int(m.group(4)),peak=int(m.group(5)),reason=m.group(6)[:120])
    r['at_trips']=(re.search(r'guard trips during the autotune \(count mode; ESP\+Pico\): (\d+)',o) or [0,'?'])[1]
    r['at_row']=ok.autotune_row(o,onez=(plant=='1z'))
    r['storable']=(re.search(r'storable: ([a-z ]+)',r['at_row']) or [0,'?'])[1].strip()
    return r
if __name__=='__main__':
    which=sys.argv[1]; out=sys.argv[2]; jobs=[]
    if which=='false':
        for plant,noise,seed,g1m in itertools.product(['1z','3z'],['none','decay','c8','c15'],[77,5,9,13,21],[0,1]):
            if noise=='none' and seed!=77: continue
            jobs.append((plant,noise,seed,g1m,None))
    else:
        for plant,fk,at,g1m in itertools.product(['1z','3z'],['dead','pulled','slide:0:3','stuck'],[300,900],[0,1]):
            kind=fk if ':' in fk else fk+':0'+(':3' if fk=='slide' else '')
            if plant=='3z' and False: pass
            jobs.append((plant,'none',77,g1m,(kind,at)))
    with ThreadPoolExecutor(int(os.environ.get('MX_WORKERS','10'))) as ex: res=list(ex.map(run,jobs))
    json.dump(res,open(out,'w')); print('done',len(res))
