import sys
from tl import *
a=load(sys.argv[1]); t0=float(sys.argv[2]); t1=float(sys.argv[3]); step=int(sys.argv[4]) if len(sys.argv)>4 else 10
print("t       ph | sp | per zone: rd, duty10, slope10 C/min  (bottom / mid / top)")
for i in range(len(a)):
    if t0<=a[i,0]<=t1 and (i%step==0 or i==len(a)-1):
        w=win(a,i)
        print(hm(a[i,0]),int(a[i,0]),int(a[i,1]),"%.1f"%a[i,2],"|"," | ".join("%.1f d%.2f s%+.3f"%x for x in w))
