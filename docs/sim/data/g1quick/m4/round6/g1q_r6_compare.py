import sys
def rd(p):
    d={}
    for l in open(p):
        t=l.split()
        if len(t)==4: d[(t[0],int(t[1]))]=(int(t[2]),int(t[3]))
    return d
dev,new=rd(sys.argv[1]),rd(sys.argv[2]); lim=int(sys.argv[3]) if len(sys.argv)>3 else 0
n=len(dev); later=0; worst=0; false_new=0; missed=0; earlier=0; probes=0
for k,(td,_) in dev.items():
    tn,pn=new[k]; probes+=pn>0
    if td<0 and tn>=0: false_new+=1
    elif td>=0 and tn<0: missed+=1; worst=max(worst,10**6)
    elif td>=0:
        if tn>td+lim: later+=1; worst=max(worst,tn-td)
        if tn<td: earlier+=1
print(f"cases {n}, with a probe {probes}, new trip where dev has none {false_new}, dev trip but none now {missed}, later than dev by more than {lim} s {later}, worst later {worst} s, earlier {earlier}")
