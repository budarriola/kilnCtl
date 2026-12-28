import sys,os,re,csv,subprocess,tempfile,shutil
from concurrent.futures import ThreadPoolExecutor
EXE=r'C:\wt\maxlimit_s\b\kilnctl_host_tests_sim_realexec.exe'
W=os.path.abspath('w')
PL={'v4_3z':dict(RX_VARIANT=4),'v5_3z':dict(RX_VARIANT=5),'v4_1z':dict(RX_VARIANT=4,RX_ONEZONE=1),'v5_1z':dict(RX_VARIANT=5,RX_ONEZONE=1)}
def gfile(pl,g): return os.path.join(W,('%s_oz.txt'%g) if pl.endswith('1z') else '%s.txt'%g)
SC={'base':{},'noise':'N','over':{'RX_CAL_OFFSET_C':'-10'}}
def run(j):
    pl,g,lim,prof,sc=j
    e=dict(os.environ,RX_QUIET='1',RX_FILE=gfile(pl,g),RX_PROF=str(prof),RX_SEED='1',RX_START_C='20',RX_MAX_H='40',KILN_OWNERKILN_BRACKET='nom',RX_KILN_MAX=str(lim),RX_KILN_MAX_FORCE='1')
    e.update({k:str(v) for k,v in PL[pl].items()})
    if os.environ.get('ML_PWR'): e['RX_PWR_X']=os.environ['ML_PWR']
    if sc=='noise': e['KILN_TCNOISE_LEVEL']='%d,8,8,7200,940,1'%(0 if pl.endswith('1z') else 2)
    elif sc=='over': e['RX_CAL_OFFSET_C']='-10'
    elif sc.startswith('over'): e['RX_CAL_OFFSET_C']='-'+sc[4:]
    cwd=tempfile.mkdtemp(prefix='ml_')
    try: t=subprocess.run([EXE],env=e,cwd=cwd,capture_output=True,text=True,errors='replace',timeout=3000).stdout
    except Exception as ex: t='ERR %s'%ex
    finally: shutil.rmtree(cwd,ignore_errors=True)
    r=dict(plant=pl,gains=g,limit=lim,prof=prof,scen=sc)
    m=re.search(r'end of run (\d+) s = ([\d.]+) h .*finished (\d) faulted (\d)',t); r['end_h'],r['fin'],r['flt']=(m.group(2),m.group(3),m.group(4)) if m else ('','','')
    m=re.search(r'^RESULT .*cone_bot_mid_top (\S+) (\S+) (\S+) peakS (\S+) (\S+) (\S+) trips (\d+)',t,re.M); r['cone']='/'.join(m.group(1,2,3)) if m else ''; r['peakS']='/'.join(m.group(4,5,6)) if m else ''; r['trips']=m.group(7) if m else ''
    m=re.search(r'^MAXRD (\S+) (\S+) (\S+)',t,re.M); r['maxrd']='/'.join(m.group(1,2,3)) if m else ''
    m=re.search(r'^TRIP .*?t=(\d+) s \(([\d.]+) h\) zone (\d+) (guard \d+|Pico S\d+)([^\n]*)',t,re.M); r['trip']=' '.join(m.group(4,3)) + ' %sh'%m.group(2) if m else ''
    if 'START REFUSED' in t: r['trip']='REFUSED: '+re.search(r'START REFUSED: (.*)',t).group(1)[:90]
    if 'refused' in t.lower() and not r['trip'] and not m: 
        mm=re.search(r'.*refused.*',t,re.I); r['trip']=mm.group(0)[:100] if mm else ''
    return r
if __name__=='__main__':
    out=sys.argv[1]; jobs=[tuple(l.strip().split('|')) for l in open(sys.argv[2]) if l.strip()]
    jobs=[(a,b,int(c),int(d),f) for a,b,c,d,f in jobs]
    cols=['plant','gains','limit','prof','scen','end_h','fin','flt','cone','peakS','maxrd','trips','trip']
    with ThreadPoolExecutor(int(sys.argv[3]) if len(sys.argv)>3 else 4) as ex, open(out,'w',newline='') as f:
        w=csv.DictWriter(f,cols,extrasaction='ignore'); w.writeheader()
        for r in ex.map(run,jobs): w.writerow(r); f.flush()
