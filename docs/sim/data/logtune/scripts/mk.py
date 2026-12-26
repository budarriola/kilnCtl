import sys
PROF=open('C:/wt/logtune_scratch/fire/prof.txt').read()
def rxz(i,kp,ki,kd,k=0,tau=0,dead=0,fit_t=0,fit_a=0,alpha=0,beta=0,tamb=0,tlo=0,thi=0):
    ff=1 if k>0 else 0; lsrc=2 if alpha>0 else 0
    return f"RXZ {i} kp {kp:.9g} ki {ki:.9g} kd {kd:.9g} dtau 30 b 1 range 25 derive 1 ffon {ff} k {k:.9g} tau {tau:.9g} dead {dead:.9g} fzon {ff} fit_t {fit_t:.9g} fit_a {fit_a:.9g} lsrc {lsrc} alpha {alpha:.9g} beta {beta:.9g} tamb {tamb:.9g} tlo {tlo:.9g} thi {thi:.9g}"
def write(path,zones,ctot=22000):
    # zones in harness order: 0 bottom,1 mid,2 top; list of dict
    L=[f"RXPLANT variant 3 ctot {ctot} ct 1 maxramp 300"]
    for i,z in enumerate(zones): L.append(rxz(i,**z))
    L.append(PROF.strip())
    open(path,'w').write('\n'.join(L)+'\n')
if __name__=='__main__':
    today=[dict(kp=0.0371,ki=1e-4,kd=0.7476)]*3
    write('today.txt',today)
