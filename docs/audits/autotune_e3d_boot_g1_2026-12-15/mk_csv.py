import csv,collections
from an_s4 import load, first_trips
def cause(r):
    err=r['sp']-r['rd']
    if r['phase'] in ('H1','H2'):
        if r['duty5']>=0.97: return 'power-limited'
        if not r['inband']: return 'hold-entry deficit (ramp-lock lag carried into the hold; PI creeps < 0.5 C/min)'
        return 'post-arrival sag (integral unwound below the hold duty; reading falls)'
    if r['phase']=='R2':
        return 'power-limited ramp' if r['duty5']>=0.97 else 'ramp lag (error > band, rise < 0.5 C/min at duty < 0.97)'
    return 'other'
rows=[]
for ra in (0,1):
    for r in first_trips(load(f'out/s4_ra{ra}.txt')):
        if r['reason']!=1: continue
        rows.append([ra,r['preset'],r['seed'],r['zone'],r['phase'],round(r['t']),round(r['rd'],1),round(r['sp'],1),round(r['sp']-r['rd'],1),round(r['duty'],3),round(r['duty5'],3),round(r['slope5'],2),round(r['tin']/60,1),r['inband'],cause(r)])
rows.sort(key=lambda x:(x[0],x[1],x[2]))
w=csv.writer(open('boot_s4_g1_trips.csv','w',newline=''))
w.writerow(['ra','preset','seed','zone','phase','t_s','reading_c','setpoint_c','error_c','duty','duty_5min_mean','rate_5min_c_per_min','min_into_phase','reached_band_in_phase','cause'])
w.writerows(rows)
print(len(rows))
for ra in (0,1):
    c=collections.Counter((x[4],x[14]) for x in rows if x[0]==ra)
    print(ra,sum(c.values()))
    for k,v in sorted(c.items(),key=lambda x:-x[1]): print('  ',v,k)
