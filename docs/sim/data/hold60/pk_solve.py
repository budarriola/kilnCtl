import subprocess,os,re,sys
exe=os.path.abspath('rxn.exe')
def prof(cone,hold,pk):
    h=hold*60
    if cone=='04': return "RXPROF 14 cone 19 xc 19 lpc 1.82530647 planf 1 n 3 | 60 90 3600 150 %.4f 0 60 %.4f %d | x"%(pk-100,pk,h),14
    if cone=='6': return "RXPROF 15 cone 29 xc 29 lpc 0.604096545 planf 1 n 2 | 150 %.4f 0 60 %.4f %d | x"%(pk-100,pk,h),15
    return "RXPROF 16 cone 33 xc 33 lpc 0.516750028 planf 1 n 3 | 80 120 3600 100 %.4f 0 60 %.4f %d | x"%(pk-100,pk,h),16
base=[l for l in open('g/L.txt').read().splitlines() if not l.startswith('RXPROF')]
def pf(cone,hold,pk):
    l,i=prof(cone,hold,pk); open('pkt.txt','w',newline='\n').write('\n'.join(base+[l])+'\n')
    o=subprocess.run([exe],env=dict(os.environ,RX_FILE='pkt.txt',RX_PROF=str(i),RX_PLANF_CALC='1',RX_VARIANT='5'),capture_output=True,text=True).stdout
    return float(re.search(r'PLANF xc \d+ planf ([\d.]+)',o).group(1))
for cone,lo,hi,holds in (('04',1000,1070,(60,120,180)),('6',1150,1225,(60,120,180)),('10',1220,1290,(60,120,180))):
    for h in holds:
        a,b=lo,hi
        for _ in range(14):
            m=(a+b)/2
            if pf(cone,h,m)<1: a=m
            else: b=m
        print(cone,h,round((a+b)/2,2),pf(cone,h,(a+b)/2))
