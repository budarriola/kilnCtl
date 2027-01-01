# usage: gen_jobs.py > jobs.tsv ; tag plant gains cone hold ENV...
import sys
PLG=[('ok3_1z','B_oz'),('ok3_1z','L_oz'),('large_1z','preset_large'),('small_1z','preset_small'),('ok3_3z','B'),('ok3_3z','L'),('own2_3z','B')]
PROF={'04':(14,3),'6':(15,2),'10':(16,3)}   # id, segment count
for pl,g in PLG:
  for cone,(pid,n) in PROF.items():
    places=sorted({n-1, 1}) if n>2 else [1]
    for at in places:
      for mins in (5,15,60):
        for st in (20,350,400,450,600):
          tag='%s.%s.c%s.at%d.m%d.s%d'%(pl,g,cone,at,mins,st)
          print('\t'.join([tag,pl,g,cone,'10','RX_PROFID=%d'%pid,'RX_VENT=%d:1:%d:1'%(at,mins),'RX_START_C=%d'%st]))
