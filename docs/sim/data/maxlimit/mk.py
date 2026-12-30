import subprocess,os,re,json
EXE=r'C:\wt\maxlimit_s\b\kilnctl_host_tests_sim_realexec.exe'
pk=json.load(open('peaks.json'))
base=lambda f:[l for l in open('w/'+f) if l.startswith(('RXPLANT','RXZ','RXPROF'))]
def planf(line,tmpl):
    open('w/q.txt','w').write(''.join(l for l in tmpl if not l.startswith('RXPROF'))+line)
    e=dict(os.environ,RX_FILE='w/q.txt',RX_PROF=line.split()[1],RX_PLANF_CALC='1',RX_QUIET='1')
    return float(re.search(r'PLANF xc \d+ planf ([\d.]+)',subprocess.run([EXE],env=e,capture_output=True,text=True).stdout).group(1))
extra=[]
for idx,rate,hold in ((17,150,0),(18,108,10)):
    P=pk['10|%d|%d'%(rate,hold)]
    segs='80 120 3600 100 %.5f 0 %d %.5f %d'%(P-100,rate,P,hold*60)
    line='RXPROF %d cone 33 xc 33 lpc 0.516750028 planf 1 n 3 | %s | cone 10 %d C/h h%d\n'%(idx,segs,rate,hold)
    pf=planf(line,base('L.txt'))
    extra.append(line.replace('planf 1 ','planf %.9f '%pf))
for f in ('L','B','L_oz','B_oz'):
    s=open('w/%s.txt'%f).read()
    open('w/%s.txt'%f,'w').write(s+''.join(extra))
print(''.join(extra))
