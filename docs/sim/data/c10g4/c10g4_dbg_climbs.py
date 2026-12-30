import subprocess,os,re,sys
E='C:/wt/c10g4_scratch/bld5/kilnctl_host_tests_sim_realexec.exe'
G='C:/wt/c10g4_scratch/gg/g/'
def run(tag,env):
    e=dict(os.environ,RX_QUIET='1',C10G4_DBG='1',C10G4_MODE='3',RX_MAX_H='60',RX_KILN_MAX='1355'); e.update(env)
    t=subprocess.run([E],env=e,capture_output=True,text=True,errors='replace').stdout
    m=re.search(r"C10G4DBG plateau z(\d) reason (\d) trip_ok (\d) shape_ok (\d) .*?climbs (\S+) (\S+) (\S+) (\S+) peer_adj \S+ \S+ pc (\S+) (\S+) (\S+) (\S+)",t)
    if not m: print(tag,'no plateau call', re.search(r"^ROW.*finished (\d) faulted (\d)",t,re.M).group(0)[-30:] if re.search(r"^ROW",t,re.M) else ''); return
    c=[float(m.group(i)) for i in (5,6,7,8)]; p=[float(m.group(i)) for i in (9,10,11,12)]
    print(tag,'z',m.group(1),'reason',m.group(2),'trip_ok',m.group(3),'shape',m.group(4),'climb',c,'peers',p,'rel',[round(a-b,2) for a,b in zip(c,p)])
base=dict(KILN_OWNERKILN_BRACKET='nom')
for v,pl in (('5','ok3'),('4','ok2')):
  for rate in ('0.05','0.1','0.15','0.3'):
    for when in ('600','hold'):
      e=dict(base,RX_VARIANT=v,RX_FILE=G+'L.txt',RX_PROF='15',RX_FAULT='slide',RX_FAULT_ZONE='1',RX_SLIDE_CPM=rate)
      if when=='hold': e['RX_FAULT_HOLD']='1'
      else: e['RX_FAULT_AT']='600'
      run('%s slide %s %s'%(pl,rate,when),e)
for br in ('nom','low','high'):
  for seed in (0,1,2):
    e=dict(KILN_OWNERKILN_BRACKET=br,RX_VARIANT='5',RX_FILE='C:/wt/c10g4_scratch/w/rx16.txt',RX_PROF='16')
    if seed: e['RX_SEED']=str(0x1234567+seed*7919)
    run('c10g4 %s seed %d'%(br,seed),e)
