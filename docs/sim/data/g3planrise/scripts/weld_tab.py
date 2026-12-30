import csv,collections,sys
def load(f):
    d=collections.defaultdict(list)
    for r in csv.DictReader(open(f)): d[(r['ramp'],r['point'],r['zone'])].append(r)
    return d
a=load(sys.argv[1]); b=load(sys.argv[2])
def one(rs):
    # seed-0 row
    r=rs[0]
    if r['inj_s']=='': return 'FALSE-TRIP before injection (%s s)'%r['trip_s']
    if r['trip_s']=='': return 'no trip, fin %s peakS %s (plan peak %s, +%+.0f)'%(r['finished'],r['peakS'],r['plan_peak'],float(r['peakS'])-float(r['plan_peak']))
    return '%4ss %-6s trueS%+6.1f rd%+6.1f'%(r['delay_s'],r['path'],float(r['true_over']),float(r['reading_over'] or 0))
print('| ramp | weld at | zone | present | G3PLANRISE |\n|---|---|---|---|---|')
for k in sorted(a, key=lambda k:(k[0],['start','c300','c600','hold'].index(k[1]),k[2])):
    print('| %s | %s | %s | %s | %s |'%(k[0],k[1],k[2],one(a[k]),one(b[k])))
