import re,sys
# closest approach of the falling rule after an HR lowering. Rule: uc>=0.95 & lag>=5 & slope<=-0.05 C/min, sustained need s.
best=None; maxcnt=0; mxneed=0; minslope=9; ns=0
for l in open(sys.argv[1]):
    m=re.search(r"ph (\d+) el (\d+) z (\d) uc ([\d.]+) lag ([-\d.]+) slope_cpm ([-\d.]+) fall (\d) fallcnt (\d+) need (\d+) tm ([\d.]+) sp ([\d.]+) inph (\d+) inpl (\d)",l)
    if not m: continue
    ph,el,z,uc,lag,sl,fall,cnt,need=int(m[1]),int(m[2]),int(m[3]),float(m[4]),float(m[5]),float(m[6]),int(m[7]),int(m[8]),float(m[9])
    ns+=1
    if cnt>maxcnt: maxcnt=cnt; mxneed=need; mxz=z; mxel=el
    if uc>=0.95 and lag>=5.0:   # pinned and under setpoint: only the slope decides
        if sl<minslope: minslope=sl; msz=z; msel=el; msph=ph
print("samples",ns,"max fallcnt",maxcnt,"(abort needs sustained 600 s+: n>= %d)"%(1+max(0,int((mxneed-600)/10))) if maxcnt else "", end=" ")
print("| min slope while uc>=0.95&lag>=5: %.4f C/min (threshold -0.05) z%d el %d ph %d"%(minslope,msz,msel,msph) if minslope<9 else "| no sample with uc>=0.95 and lag>=5 after HR")
