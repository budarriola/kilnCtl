# g4true: score candidate eligibility rules against option A (A1). usage: python true_analyze.py BASE.csv CAND.csv [CAND2.csv ...] [-v]
# BASE = rows run in mode A1 (RX_G4FOLLOW_OFF=1 + the autotune ride-through model); CAND = the same rows in mode C with a rule's env. Rows are the 35 hand-off rows
# of option C (34 fault rows + the weak-element row); every other row of the study has no hand-off in option C and so cannot change under a veto or cap rule.
import csv, sys
def load(p):
    r = {}
    for x in list(csv.reader(open(p)))[1:]:
        if len(x) < 13: continue
        fl = lambda v: float(v) if v else 0.0
        r[x[0]] = dict(end=x[1], end_s=int(x[2]) if x[2] else 0, g=x[5], pk=[fl(v) for v in x[6:9]], cone=[fl(v) for v in x[9:12]], nent=int(x[16]) if len(x) > 16 and x[16] else 0, ez=x[15] if len(x) > 15 else '')
    return r
def worst(c): return max(abs(v) for v in c)
def rule1(a, b):
    mxn, mxd, mnn, mnd = max(b['cone']), max(a['cone']), min(b['cone']), min(a['cone'])
    if (mxn > 0.35 and mxn > mxd + 0.35) or (mnn < mnd - 0.35): return 'worse'
    return 'better' if worst(b['cone']) < worst(a['cone']) - 0.35 else 'same'
def newover(a, b): return any(y > 0.35 and x <= 0.35 for x, y in zip(a['cone'], b['cone']))   # zone over-fired and more than 0.35 above its A value
def zworse(a, b): return any(abs(y) > abs(x) + 0.35 for x, y in zip(a['cone'], b['cone']))
base = load(sys.argv[1]); verbose = '-v' in sys.argv
print('%-34s %4s %4s | %6s %4s %5s | %5s %7s %7s | %4s | weak row' % ('candidate', 'hand', 'chg', 'better', 'same', 'worse', 'zwrs', 'newover', 'maxover', 'DONE'))
for p in sys.argv[2:]:
    if p == '-v': continue
    c = load(p); n = 0; chg = 0; bt = sm = ws = zw = no = dn = 0; mo = -99.0; wk = ''
    for k, a in base.items():
        b = c.get(k)
        if b is None: continue
        if b['nent'] > 0: n += 1
        if (b['end'], b['end_s'], tuple(b['pk']), tuple(b['cone'])) == (a['end'], a['end_s'], tuple(a['pk']), tuple(a['cone'])): continue
        chg += 1; r = rule1(a, b)
        bt += r == 'better'; sm += r == 'same'; ws += r == 'worse'; zw += zworse(a, b); no += newover(a, b); dn += b['end'] == 'done'
        d = max(y - x for x, y in zip(a['cone'], b['cone'])); mo = max(mo, max(b['cone']) if newover(a, b) else -99.0)
        if verbose: print('   %-44s %s %s -> %s %s  A %s  C %s' % (k, r, a['end'] + str(a['end_s']), b['end'], b['end_s'], a['cone'], b['cone']))
        if 'weak' in k: wk = '%s %d cones %s' % (b['end'], b['end_s'], b['cone'])
    print('%-34s %4d %4d | %6d %4d %5d | %5d %7d %7.2f | %4d | %s' % (p.split('/')[-1].replace('.csv', '')[:34], n, chg, bt, sm, ws, zw, no, mo if no else 0.0, dn, wk or 'unchanged (fault)'))
