import subprocess, os, re, sys, json
EXE=r'C:\wt\maxlimit_s\b\kilnctl_host_tests_sim_realexec.exe'
G=r'C:\wt\maxlimit_epxeps\docs\sim\data\logtune2\gains\L.txt'
base=[l for l in open(G) if l.startswith(('RXPLANT','RXZ'))]
XC={'6':29,'9':32,'10':33}
def planf(xc,rate,P,hold,shape):
    segs = '150 %.4f 0 %g %.4f %d'%(P-100,rate,P,hold*60) if shape=='A' else '100 %.4f 0 %g %.4f %d'%(P-100,rate,P,hold*60)
    if shape=='B': segs='80 120 3600 '+segs
    n=segs.count(' ')+1; n//=3
    fn='w/p.txt'
    open(fn,'w').write(''.join(base)+'RXPROF 1 cone %d xc %d lpc 0.55 planf 1 n %d | %s | x\n'%(xc,xc,n,segs))
    e=dict(os.environ,RX_FILE=fn,RX_PROF='1',RX_PLANF_CALC='1',RX_QUIET='1')
    t=subprocess.run([EXE],env=e,capture_output=True,text=True).stdout
    return float(re.search(r'PLANF xc \d+ planf ([\d.]+)',t).group(1))
res={}
for cone in ('6','9','10'):
  for rate in (60,108,150):
    for hold in (0,10,30):
      lo,hi=1000,1500
      for _ in range(40):
        m=(lo+hi)/2
        if planf(XC[cone],rate,m,hold,'B')<1: lo=m
        else: hi=m
      res['%s|%d|%d'%(cone,rate,hold)]=round(lo,1)
      print(cone,rate,hold,round(lo,1),flush=True)
json.dump(res,open('peaks.json','w'))
