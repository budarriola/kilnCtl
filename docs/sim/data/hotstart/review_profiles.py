import glob
P='''RXPROF 21 cone 19 xc 19 lpc 1.8 planf 1.0 n 1 | 100 980 7200 | hold 980
RXPROF 22 cone 19 xc 19 lpc 1.8 planf 1.0 n 1 | 0 1015 7200 | step 1015
RXPROF 23 cone 19 xc 19 lpc 1.8 planf 1.0 n 2 | 100 800 3600 100 600 3600 | cooling only
RXPROF 24 cone 19 xc 19 lpc 1.8 planf 1.0 n 2 | 100 985 1800 60 700 1800 | hold then cool
RXPROF 25 cone 19 xc 19 lpc 1.8 planf 1.0 n 1 | 100 1000 14400 | hold 1000 4 h
'''
for f in glob.glob('C:/wt/hotstartrev_s/g/*.txt'):
    s=open(f).read()
    if 'RXPROF 21 ' not in s: open(f,'w').write(s.rstrip('\n')+'\n'+P)
# kiln gains for the presets and nom
for b in ('preset_large','preset_small','nom_Ln'):
    s=open('C:/wt/hotstartrev_s/g/g_%s_k04t900.txt'%b).read()
    open('C:/wt/hotstartrev_s/g/g_%s_kiln.txt'%b,'w').write(s.replace('kp 0.04 ki 4.4444444e-05','kp 0.037 ki 0.0001'))
for a,(kp,ki) in {'ki0':('0.04','0'),'tiny':('0.0092487523','1e-08')}.items():
  for b in ('preset_large','preset_small','Ln_oz','Ln','nom_Ln'):
    s=open('C:/wt/hotstartrev_s/g/g_%s_k04t900.txt'%b).read()
    open('C:/wt/hotstartrev_s/g/g_%s_%s.txt'%(b,a),'w').write(s.replace('kp 0.04 ki 4.4444444e-05','kp %s ki %s'%(kp,ki)))
