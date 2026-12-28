import subprocess, os, re, math, shutil, sys
EXE='C:/wt/c04u_s/build_d2/kilnctl_host_tests_sim_realexec.exe'
G='C:/wt/c04u_s/cg4/gains'; W='C:/wt/c04u_s/w'
LPC=1.82530647
def planf(segs):
    f=W+'/pf.txt'
    line="RXPROF 1 cone 19 xc 19 lpc %.8f planf 1.0 n %d | %s | t\n"%(LPC,len(segs),' '.join('%g %g %g'%s for s in segs))
    open(f,'w').write(open('C:/wt/c04u_s/cg4/gains'+'/at_ok3.txt').read()+line)
    env=dict(os.environ,RX_FILE=f,RX_PROF='1',RX_PLANF_CALC='1',RX_QUIET='1')
    o=subprocess.run([EXE],env=env,capture_output=True,text=True).stdout
    return float(re.search(r'planf ([\d.]+) \(file',o).group(1))
def design(build, hold_s):
    lo,hi=900.0,1200.0
    for _ in range(40):
        m=(lo+hi)/2
        if planf(build(m,hold_s))<1.0: lo=m
        else: hi=m
    return (lo+hi)/2
def harness(rate):
    return lambda pk,h:[(60,90,3600),(150,pk-100,0),(rate,pk,h)]
profs={}
idx=100
for rate,rn in ((44,'slow'),(60,'med'),(100,'fast')):
    for hm in (0,10,30):
        b=harness(rate); pk=design(b,hm*60); segs=b(pk,hm*60)
        profs[idx]=("%s%d"%(rn,hm),segs); idx+=1
cat={'BTFB04':[(66,121,0),(166,537,0),(83,593,0),(100,923,0),(60,1062,0)],
 'BTSB04':[(44,121,0),(111,537,0),(55,593,0),(100,913,0),(44,1052,0)],
 'C04PLTP':[(55,121,3600),(194,1004,0),(55,1060,600),(500,1004,1800),(0,23,0)]}
for n,s in cat.items(): profs[idx]=(n,s); idx+=1
out=''
for i,(n,s) in profs.items():
    pf=planf(s)
    out+="RXPROF %d cone 19 xc 19 lpc %.8f planf %.9f n %d | %s | %s\n"%(i,LPC,pf,len(s),' '.join('%g %g %g'%x for x in s),n)
    print(i,n,'peak',s[-1][1] if n[0]!='C' else s[2][1],'planf %.4f'%pf,'planoff %.3f'%(math.log(pf)/LPC))
open(W+'/profs.txt','w').write(out)
