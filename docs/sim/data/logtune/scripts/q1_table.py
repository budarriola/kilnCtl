from scen import *
U=lambda h,m,d=26: ts(D,h,m,d)
scen_={'S1_full_dwell_0824_1226':(U(8,24),U(12,26),None),
 'S2_0824_1041_A120_60':(U(8,24),U(10,41),60),
 'S3_0824_1124_A120_60':(U(8,24),U(11,24),60),
 'S4_clean_1000_1150':(U(10,0),U(11,50),None),
 'S5_1000_1124':(U(10,0),U(11,24),None),
 'S6_0952_1150':(U(9,52),U(11,50),None)}
out=[]
out.append('# LOGTUNE Q1: the engine dwell rule (real C aaz_exp_fit / aaz_stationary / aaz_exp_fit_converged_with, floor 1000 s, checkpoint tau floor) on the logged relay states of 2026-12-26')
out.append('# delivered duty proxy = trailing mean of the logged relay on-state, smooth samples (6 = the engine boxcar, 30, 60); engine used 1 Hz on-ticks (not logged)')
for sm in (6,30,60):
  out.append('## smooth %d samples'%sm)
  cpr=cp(sm,'on'); htau=max(r['tau_cp'] for r in cpr)
  out.append('checkpoint hold fit (top, mid, bottom): u_cp %s tau %s  hold_tau floor %.0f s'%(['%.3f'%r['u_cp'] for r in cpr],['%.0f'%r['tau_cp'] for r in cpr],htau))
  for nm,(a,b,wn) in scen_.items():
    r=run(a,b,sm,'on',window=wn)
    s=nm+': '
    for z,name in enumerate(('top','mid','bot')):
        x=r[z]; s+='| %s fit u=%.3f tau=%.0f edge=%d stat=%d conv=%d acc=%d '%(name,x['fit'],x['tau'],x['edge'],x['st'],x['conv'],x['acc'])
        if x.get('win'): w=x['win']; s+='[last %d min: u=%.3f stat=%d conv=%d acc=%d] '%(wn,w['fit'],w['st'],w['conv'],w['acc'])
    out.append(s)
open('C:/wt/logtune_274xgm/docs/sim/data/logtune/q1_dwell_fits.txt','w').write('\n'.join(out)+'\n'); print('\n'.join(out)[:6000])
