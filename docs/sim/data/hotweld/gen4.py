V={'d180':'RX_HOT_WIN_D=180','d300':'RX_HOT_WIN_D=300'}
out=[]
for vn,vx in V.items():
 for p in ['small_1z','large_1z','ok3n_1z','nom_3z']:
  for prof in ('14','15'):
   for ct in (1,0):
    for sd in (1,2):
     for st in (800,1000):
      for t in (1,20,60,120):
        x='RX_FAULT=weld|RX_FAULT_ZONE=0|RX_SEED=%d|RX_FAULT_T=%d'%(sd,t)+('' if ct else '|RX_NOCT=1')+'|'+vx
        out.append('W%s%d|%s|own|%s|%d|%s'%(vn,ct,p,prof,st,x))
open('jobs4.txt','w').write('\n'.join(out)+'\n');print(len(out))
