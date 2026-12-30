import sys
from tl import *
import numpy as np
a=load(sys.argv[1])
print("PHASES")
p=None
for i,r in enumerate(a):
    if r[1]!=p:
        print(" ph %d at %s (%ds): sp %.1f rd %.1f/%.1f/%.1f duty %.2f/%.2f/%.2f"%(r[1],hm(r[0]),r[0],r[2],r[3],r[4],r[5],r[9],r[10],r[11])); p=r[1]
r=a[-1]; print(" END %s (%ds) ph %d sp %.1f rd %.1f/%.1f/%.1f S %.1f/%.1f/%.1f"%(hm(r[0]),r[0],r[1],r[2],r[3],r[4],r[5],r[12],r[13],r[14]))
print("LAST 60 MIN every 10 min: per zone rd, duty10, slope10")
n=len(a)
for i in range(n-1-120,n,20):
    w=win(a,i); print(" ",hm(a[i,0]),"sp %.1f"%a[i,2]," | ".join("%.1f d%.2f s%+.3f"%x for x in w))
