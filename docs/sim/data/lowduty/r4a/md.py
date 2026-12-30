import re
rows=[];cur=None;who=None;z=None
A=[];B=[];C=[]
for l in open('ana2.log'):
    l=l.rstrip('\n')
    if l.startswith('====='): cur=l.split()[1]; seed=l.split()[3]; continue
    if l.startswith('-- '): who=l.split()[1]; run=l.split()[3]; continue
    m=re.match(r'  z(\d) (carry|nocarry)\s+peak meas ([\d.]+) C at t=(\d+) s .*?peak true ([\d.]+) C at t=(\d+) s; overshoot meas ([+-][\d.]+) C true ([+-][\d.]+)',l)
    if m:
        zz,lab,pm,tm,pt,tt,om,ot=m.groups(); A.append((cur,who,zz,lab,pm,tm,pt,om,ot)); continue
    m=re.match(r'  z(\d) first different rendered on-time at t=(\d+) s \(phase (\w+)\)',l)
    if m: z=m.group(1); B.append([cur,who,z,'first diff on-time t=%s (%s)'%(m.group(2),m.group(3))]); continue
    m=re.match(r'  z(\d) first true-temperature difference >0.5 C at t=(\d+) s \(phase (\w[\w ]*)\), diff ([+-][\d.]+)',l)
    if m: B[-1].append('first >0.5 C true diff t=%s (%s) %s C'%(m.group(2),m.group(3),m.group(4))); continue
    m=re.match(r'    phase ([\w ]+?): carry t (\d+)-(\d+) \((\d+) s\), nocarry t (\d+)-(\d+) \((\d+) s\); true at own phase end carry ([\d.]+) nocarry ([\d.]+) diff ([+-][\d.]+) C; meas at own end diff ([+-][\d.]+) C',l)
    if m: B[-1].append('%s: len %s vs %s s, meas diff at own end %s C'%(m.group(1),m.group(4),m.group(7),m.group(11))); continue
    m=re.match(r'    phase ([\w ]+?): windows (\d+) \(nocarry (\d+)\); duty in \(0,1/6\) windows carry (\d+) \(([\d.]+)%\) nocarry (\d+) \(([\d.]+)%\); pure carry pulses (\d+) = ([\d.]+) kJ; carry-added energy \(all windows\) ([\d.]+) kJ = ([\d.]+)% of phase energy ([\d.]+) kJ \(nocarry phase energy ([\d.]+) kJ\); pulses with measured>=setpoint: (\d+) = ([\d.]+) kJ',l)
    if m:
        ph=m.group(1)
        C.append((cur,who,B[-1][2],)+m.groups())
        continue
out=[]
out.append('PEAKS (measured, C; overshoot above final setpoint 1105.0 C; true = element)')
out.append('row|run|zone|rendering|peak meas|t_s|peak true|over meas|over true')
for a in A: out.append('|'.join(a[:2])+'|'+'|'.join(a[2:]))
open('md_peaks.txt','w').write('\n'.join(out))
o2=['WINDOWS']
o2.append('row|run|zone|phase|windows c/n|low windows carry|%|low windows nocarry|%|pure pulses|kJ|carry-added kJ|% phase E|phase E carry kJ|phase E nocarry kJ|pulses meas>=sp|kJ')
for c in C:
    if c[3] in ('ramp1','hold600'): o2.append('|'.join([c[0],c[1],c[2],c[3],c[4]+'/'+c[5]]+list(c[6:])))
open('md_windows.txt','w').write('\n'.join(o2))
o3=['DIVERGENCE']
for b in B: o3.append(' ; '.join(b))
open('md_div.txt','w').write('\n'.join(o3))
print(len(A),len(B),len(C))
