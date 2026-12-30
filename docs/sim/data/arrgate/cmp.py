import csv, sys
def load(f): return {(r['plant'],r['cone'],r['hold'],r['pwr'],r['event']): r for r in csv.DictReader(open(f))}
a, b = load(sys.argv[1]), load(sys.argv[2]); verbose = '-v' in sys.argv
def cones(r):
    try: return [float(r['cone_'+k]) for k in 'bmt']
    except: return None
def st(r):
    if r['refused']: return 'REF'
    if r['flt']=='1': return 'FAULT'+('['+r['trip']+']' if r['trip'] else '')
    if r['fin']=='1': return 'ok'
    return 'UNFIN'
n=0; same=0; over_a=over_b=under_a=under_b=0; worse=[]; newfault=[]; ro=0
for k in sorted(a):
    if k not in b: continue
    ra, rb = a[k], b[k]; n+=1
    ca, cb = cones(ra), cones(rb)
    ident = all(ra[c]==rb[c] for c in ('end_h','fin','flt','cone_b','cone_m','cone_t'))
    if ident: same+=1
    if st(ra)=='ok' and st(rb)!='ok': newfault.append((k, st(ra), st(rb)))
    if ca and st(ra)=='ok': over_a += sum(1 for x in ca if x>0.35); under_a += sum(1 for x in ca if x<-0.35)
    if cb and st(rb)=='ok': over_b += sum(1 for x in cb if x>0.35); under_b += sum(1 for x in cb if x<-0.35)
    if ca and cb and st(ra)=='ok' and st(rb)=='ok':
        # worse by more than 0.1 cone: distance outside the +-0.35 band grows
        def dist(c): return sum(max(0,abs(x)-0.35) for x in c)
        if dist(cb) > dist(ca)+0.1: worse.append((k, ca, cb, rb['arrwait'], rb['hhend']))
        if any(x>0.35 for x in ca): ro+=1
print('rows compared %d, bit-identical %d, changed %d' % (n, same, n-same))
print('zones over +0.35: base %d new %d; zones under -0.35: base %d new %d (finished rows)' % (over_a, over_b, under_a, under_b))
print('rows over +0.35 in base: %d' % ro)
print('finished in base, not in new:', newfault)
print('rows worse by >0.1 cone outside band: %d' % len(worse))
for w in worse: print('  ', w[0], 'base', w[1], 'new', w[2], 'arrwait', w[3], 'hhend', w[4])
if verbose:
    for k in sorted(a):
        if k in b and not all(a[k][c]==b[k][c] for c in ('end_h','fin','flt','cone_b','cone_m','cone_t')):
            print(k, st(a[k]), a[k]['end_h'], a[k]['cone_b'],a[k]['cone_m'],a[k]['cone_t'], '->', st(b[k]), b[k]['end_h'], b[k]['cone_b'],b[k]['cone_m'],b[k]['cone_t'])
