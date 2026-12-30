import os,subprocess,sys,re
exe=r'C:\wt\tcfilt_scratch\out\kilnctl_host_tests_sim_at_e3q.exe'
from concurrent.futures import ThreadPoolExecutor
V={'none':{}, 'lp20':{'KILN_TCFILT':'lp:20'}, 'lp10':{'KILN_TCFILT':'lp:10'}, 'noise8':{'KILN_TCNOISE_LEVEL':'0,8,8,1,100,77'}, 'noise8_lp20':{'KILN_TCNOISE_LEVEL':'0,8,8,1,100,77','KILN_TCFILT':'lp:20'},'noise8_lp10':{'KILN_TCNOISE_LEVEL':'0,8,8,1,100,77','KILN_TCFILT':'lp:10'}}
def go(k):
    env=dict(os.environ,KILN_E3Q_SET="quick",KILN_E3Q_SEEDS="3",KILN_E3Q_FIRE="0",KILN_E3Q_ONLY=sys.argv[1]); env.update(V[k])
    p=subprocess.run([exe],capture_output=True,text=True,env=env,timeout=1500)
    open('e3q_%s_%s.txt'%(sys.argv[1],k),'w').write(p.stdout); return k
with ThreadPoolExecutor(6) as ex: print(list(ex.map(go,V)))
