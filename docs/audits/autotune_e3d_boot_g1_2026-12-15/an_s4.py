import collections,sys,csv
def load(path):
    trips=collections.defaultdict(list); runs={}
    for l in open(path):
        l=l.rstrip('\n')
        if l.startswith('TRIP'):
            f=l.split(',',18)
            r=dict(mode=f[1],preset=f[2],seed=int(f[3]),ra=int(f[4]),cand=f[5],zone=int(f[6]),reason=int(f[7]),phase=f[8],t=float(f[9]),rd=float(f[10]),sp=float(f[11]),duty=float(f[12]),duty5=float(f[13]),slope5=float(f[14]),tin=float(f[15]),inband=int(f[16]),maxover=float(f[17]),detail=f[18])
            trips[(r['preset'],r['seed'])].append(r)
    return trips
def first_trips(trips):
    out=[]
    for k,v in trips.items():
        v=sorted(v,key=lambda r:r['t']); out.append(v[0])
    return out
def cause(r):
    err=r['sp']-r['rd']
    if r['reason']==3: return 'g3 runaway'
    if r['reason']!=1: return 'other g%d'%r['reason']
    if r['duty5']>=0.97: return 'power-limited (duty>=0.97 5min)'
    if r['phase'] in ('H2','H1','dwell','cp_hold','candle_hold'):
        if r['maxover']>3.0: return 'hold: post-overshoot dip, reading back below band'
        if not r['inband']: return 'hold: entry lag (never reached band), duty %.2f'%0 if False else 'hold: entry lag, never reached band'
        return 'hold: dropped out of band after arrival'
    if r['phase'] in ('R1','R2','ramp1','climb','candle'):
        return 'ramp/climb: below setpoint, rise < 0.5 C/min at duty<0.97'
    return 'other'
if __name__=='__main__':
    for ra in (0,1):
        tr=load(f'out/s4_ra{ra}.txt'); ft=[r for r in first_trips(tr) if r['reason']==1]
        print('RA',ra,'first-trip g1 seeds',len(ft))
        c=collections.Counter((r['phase'],cause(r)) for r in ft)
        for k,v in sorted(c.items(),key=lambda x:-x[1]): print('  ',v,k)
        # by preset
        bp=collections.Counter(r['preset'] for r in ft)
        print('  by preset',dict(sorted(bp.items(),key=lambda x:-x[1])))
