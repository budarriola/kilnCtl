import an_m1, collections
def row(c,ra,label):
    runs=an_m1.parse(f'out/m1_{c}_ra{ra}.txt'); s=an_m1.summ(runs)
    eo=sum(1 for r in runs if an_m1.fl(r,'end_over')>2.0); eu=sum(1 for r in runs if an_m1.fl(r,'end_under')>2.0)
    ov=[an_m1.fl(r,'over_ema') for r in runs]; ov2=sum(1 for x in ov if x>5.0)
    g1=s['g1_any']; g3=s['g3_any']
    return (f"| {label} | {s['tripped']} | {g1[0]}/{g1[1]}/{g1[2]}/{g1[3]}/{g1[4]}/{g1[5]} | {g3[0]}/{g3[1]}/{g3[2]}/{g3[3]}/{g3[4]}/{g3[5]} | {s['rms']:.2f} | {s['reach']:.3f} | "
            f"{s['over'][0]:.2f} / {s['over'][1]:.2f} / {ov2} | {s['dip'][0]:.2f} / {s['dip'][1]:.2f} | {eo} / {eu} | {s['settled']} / {s['settle_med']:.0f} | {s['test_stop']} |")
names={'d':'(d) none (unwind 0.3, Ti DEC)','c0':'(c) unwind 0','c1':'(c+) unwind 0.15 (extra)','c5':'(c) unwind 0.5','a':'(a) seed = detector hold est.','b':'(b) Ti = climb tau [600,7200] s'}
for ra in (1,0):
    print(f'\nRA={ra}\n')
    print('| candidate | seeds tripped /520 | g1 seeds per phase candle/c-hold/ramp1/cp-hold/climb/dwell | g3 per phase | ramp RMS C | reach | dwell over: mean / p90 / seeds>5C | dwell dip below sp: mean / p90 | at dwell end: seeds >2C over / >2C under | settled seeds / median min | test_stop |')
    print('|---|---|---|---|---|---|---|---|---|---|---|')
    for c in ('d','c0','c1','c5','a','b'): print(row(c,ra,names[c]))
