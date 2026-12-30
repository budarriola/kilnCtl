import sys, os, re, csv, subprocess, tempfile, shutil
from concurrent.futures import ThreadPoolExecutor
EXE='C:/wt/c04u_s/build_d2/kilnctl_host_tests_sim_realexec.exe'
W='C:/wt/c04u_s/w'; G='C:/wt/c04u_s/cg4/gains'
OK=dict(KILN_OWNERKILN_BRACKET='nom',RX_KILN_MAX='1355',RX_MAX_H='60')
PL={'ok3':(dict(OK,RX_VARIANT='5'),'at_ok3.txt'),'ok3L':(dict(OK,RX_VARIANT='5'),'L.txt'),'ok2':(dict(OK,RX_VARIANT='4'),'L.txt'),
 'large':(dict(RX_PRESET='size_6h_3z',RX_MAX_H='40'),'at_large.txt'),'small':(dict(RX_PRESET='size_90min_3z',RX_MAX_H='24'),'at_small.txt'),
 'large1z':(dict(RX_PRESET='size_6h_3z',RX_MAX_H='40',RX_ONEZONE='1'),'at_large.txt'),
 'ok3bench':(dict(OK,RX_VARIANT='5'),'bench.txt'),'ok2bench':(dict(OK,RX_VARIANT='4'),'bench.txt'),
 'largebench':(dict(RX_PRESET='size_6h_3z',RX_MAX_H='40'),'bench.txt'),'smallbench':(dict(RX_PRESET='size_90min_3z',RX_MAX_H='24'),'bench.txt')}
PROFS=open(W+'/profs.txt').read()
# plant files with the profiles appended
for pl,(env,fn) in PL.items():
    src=G+'/'+fn if fn!='bench.txt' else None
    dst=W+'/'+pl+'.txt'
    if fn=='bench.txt':
        base=open(G+'/at_ok3.txt').read().splitlines()
        txt=[l for l in base if l.startswith('RXPLANT')]
        for z in range(3): txt.append("RXZ %d kp 0.02 ki 2.2222222e-05 kd 0 dtau 30 b 1 range 25 derive 1 ffon 0 k 0 tau 0 dead 0 fzon 0 fit_t 0 fit_a 0 lsrc 0 alpha 0 beta 0 tamb 0 tlo 0 thi 0"%z)
        open(dst,'w').write('\n'.join(txt)+'\n'+PROFS)
    else:
        txt=[l for l in open(src).read().splitlines() if not l.startswith('RXPROF')]
        open(dst,'w').write('\n'.join(txt)+'\n'+PROFS)
def run(j):
    pl,prof=j[0],j[1]; extra=j[2] if len(j)>2 else ''
    env,_=PL[pl]; e=dict(os.environ,RX_QUIET='1',RX_PROF=str(prof),RX_FILE=W+'/'+pl+'.txt'); e.update(env)
    for kv in filter(None,extra.split(';')): k,v=kv.split('=',1); e[k]=v
    cwd=tempfile.mkdtemp(prefix='c4_')
    try: t=subprocess.run([EXE],env=e,cwd=cwd,capture_output=True,text=True,errors='replace',timeout=3000).stdout
    except Exception as ex: t='ERR %s'%ex
    finally: shutil.rmtree(cwd,ignore_errors=True)
    r=dict(plant=pl,prof=prof,extra=extra)
    m=re.search(r"^ROW (.*?) \|.*end of run (\d+) s = ([\d.]+) h .*finished (\d) faulted (\d)",t,re.M)
    r['name']=m.group(1) if m else ''; r['end_h']=m.group(3) if m else ''
    fin,flt=(int(m.group(4)),int(m.group(5))) if m else (-1,-1)
    r['state']='NORESULT' if not m else ('FAULT' if flt else ('FINISHED' if fin else 'UNFIN'))
    if re.search(r"START REFUSED",t): r['state']='REFUSED'
    if re.search(r"FINSHORT",t): r['state']='FINSHORT'
    rr=re.search(r"^RESULT .*? cone_bot_mid_top (\S+) (\S+) (\S+) peakS (\S+) (\S+) (\S+)",t,re.M)
    r['cones']='/'.join(rr.group(i) for i in (1,2,3)) if rr else ''
    r['peakS']='/'.join(rr.group(i) for i in (4,5,6)) if rr else ''
    d=re.search(r"stretch ([\d.]+) h; arrival wait (\d+) s; weak-zone release mask (\d+)",t); r['stretch_h']=d.group(1) if d else ''; r['arr_s']=d.group(2) if d else ''
    w=re.search(r"^WZR reason (\d+)",t,re.M); r['wzr']=w.group(1) if w else ''
    tr=re.search(r"^TRIP .*",t,re.M); r['trip']=tr.group(0)[:80] if tr else ''
    return r
if __name__=='__main__':
    out,jf=sys.argv[1],sys.argv[2]; Wk=int(sys.argv[3]) if len(sys.argv)>3 else 4
    js=[l.strip().split(',') for l in open(jf) if l.strip() and not l.startswith('#')]
    cols=['plant','prof','extra','name','state','end_h','cones','peakS','stretch_h','arr_s','wzr','trip']
    with ThreadPoolExecutor(Wk) as ex, open(out,'w',newline='') as f:
        w=csv.DictWriter(f,cols,extrasaction='ignore'); w.writeheader()
        for r in ex.map(run,js): w.writerow(r); f.flush()
    print('done')
