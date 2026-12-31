import sys, itertools
# usage: gen.py out HS_A HS_N  (HS_A=0 base)  [starts] [pwrs]
out, A, N = sys.argv[1], sys.argv[2], sys.argv[3]
starts = sys.argv[4].split(',') if len(sys.argv) > 4 else ['400','800','1000','1100']
pwrs = sys.argv[5].split(',') if len(sys.argv) > 5 else ['1.0','0.85']
plants = {'large_1z':[0], 'small_1z':[0], 'ok3n_1z':[0], 'nom_3z':[0], 'ok3_3z':[0,1]}
L=[]
for pl, ms in plants.items():
  for m in ms:
    for s in starts:
      for p in pwrs:
        for prof in ('15',):
          ex = ['RX_PWR_X='+p, 'HS_A='+A, 'HS_N='+N, 'TAG=%s-m%d-p%s-A%s-N%s' % (pl, 1-m, p, A, N)]
          if m: ex.append('RX_NOMODEL=7')
          L.append('|'.join([pl, prof, '1', s] + ex))
open(out,'w').write('\n'.join(L)+'\n'); print(len(L))
