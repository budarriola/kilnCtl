import sys
V={'base':'RX_HOT_SEED_OFF=1','ship':'','n60':'RX_HOT_OFF_S=60','n75':'RX_HOT_OFF_S=75','n90':'RX_HOT_OFF_S=90'}
out=[]
for vn,vx in V.items():
 for p in ['small_1z','large_1z','ok3n_1z','nom_3z']:
  for prof in ('14','15'):
   for ct in (1,0):
    for sd in (1,2,3):
     for st in (800,1000):
      for t in (1,20,60,120):
        x='RX_FAULT=weld|RX_FAULT_ZONE=0|RX_SEED=%d|RX_FAULT_T=%d'%(sd,t)+('' if ct else '|RX_NOCT=1')+('|'+vx if vx else '')
        out.append('W%s%d|%s|own|%s|%d|%s'%(vn,ct,p,prof,st,x))
open('jobs2.txt','w').write('\n'.join(out)+'\n');print(len(out))
