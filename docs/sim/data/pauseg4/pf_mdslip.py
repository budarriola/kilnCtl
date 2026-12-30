import csv
def L(f): return list(csv.DictReader(open(f)))
fix=L('res/slip_fix.csv')+L('res/slipsmall_fix.csv'); off=L('res/slip_off.csv')+L('res/slipsmall_off.csv'); B=L('res/slip_B.csv')
def key(r): return (r['plant'],r['prof'],r['fault'])
def idx(rows,lv): return {key(r):r for r in rows if r['level']==lv}
F=idx(fix,'900');O=idx(off,'900');N=idx(fix,'nopause');BB=idx(B,'900')
def d(r):
    if r['flt']=='1':
        g=r['trip_guard'].replace('guard ','G')
        m=r['min_after_resume']
        return '%s %s'%(g,('+%s min'%m) if m else '(%.1f h)'%(int(r['trip_s'])/3600))
    pk=r['peakS'].split('/');
    return 'finished, true peak %s C, cone %s'%(max(float(x) for x in pk), r['cone'].split('/')[0] if r['plant'].startswith('own1') else r['cone'])
def pk(r): return max(float(x) for x in r['peakS'].split('/')) if r['peakS'] else 0
slips=[-5,-8,-10,-12,-15,-20,-30,-40,-60,-100,-150]
for plant,kind,title in (('own1_model_ct','sep','One zone, independent safety thermocouple'),('own1_model_ct','same','One zone, safety thermocouple follows the zone'),('own3_model_ct','sep','Three zones, slip on the top zone')):
    for prof,cn in (('14','cone 04'),('15','cone 6')):
        print('\n%s, %s:\n'%(title,cn))
        print('| Slip | With the fix | Off (no step back) | Design B (3 zones) | Same slip, no pause |' if plant.startswith('own3') else '| Slip | With the fix | Off (no step back) | Same slip, no pause |')
        print('|---|---|---|---|---|' if plant.startswith('own3') else '|---|---|---|---|')
        for s in slips:
            k=(plant,prof,'slip%d%s'%(s,kind))
            if k not in F: continue
            row=[ '%d C'%s, d(F[k]), d(O[k])]
            if plant.startswith('own3'): row.append(d(BB[k]) if k in BB else 'not run')
            row.append(d(N[k]))
            print('| '+' | '.join(row)+' |')
