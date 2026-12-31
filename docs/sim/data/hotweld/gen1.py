pl=['small_1z','large_1z','ok3n_1z','nom_3z']
out=[]
for p in pl:
  for prof,peak in (('14',997),('15',1152)):
    for ct in (1,0):
      for sd in (1,2,3):
        base='RX_FAULT=weld RX_FAULT_ZONE=0 RX_SEED=%d'%sd+(' RX_NOCT=1' if not ct else '')
        for st in (800,1000):
          for t in (1,60,120):
            out.append('H%d|%s|own|%s|%d|%s RX_FAULT_T=%d'%(ct,p,prof,st,base,t))
        for at in sorted({800,1000,peak}):
          out.append('C%d|%s|own|%s|25|%s RX_FAULT_AT=%d'%(ct,p,prof,base,at))
open('jobs1.txt','w').write('\n'.join(x.replace(' ','|') for x in out)+'\n')
print(len(out))
