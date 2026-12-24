# usage: python opt_analyze.py DIR   (reads DIR/opt_<mode>_<set>.csv written by opt_runset.sh; modes A B C X, sets faults dead stall pert alt21 matrix)
# writes OUTDIR/opt_changed_rows.csv (every changed row, every option) and prints the summary tables.
import csv, sys, collections, statistics, os
D = sys.argv[1]
REF = {'brtf6slow': [1187, 1189, 1187], 'brtf6nom': [1196, 1225, 1222], 'p15n': [1215, 1219, 1218], 'p15s': [1215, 1216, 1208]}  # healthy true peaks of each schedule (tableF.py)
CLS = {'slide': 'slide', 'nstuck': 'noisy stuck', 'frozen': 'frozen', 'pulled': 'pulled', 'detached': 'detached', 'weld': 'welded relay', 'k4': 'K4 open', 'dead': 'dead element', 'weak': 'weak element', 'weakstart': 'weak element from the start'}
def fl(v):
    return float(v) if v else 0.0
def load(p):
    r = {}
    for x in list(csv.reader(open(p)))[1:]:
        if len(x) < 13 or x[0].startswith('out/'): continue
        r[x[0]] = dict(end=x[1], end_s=int(x[2]) if x[2] else 0, g=x[5], pk=[fl(v) for v in x[6:9]], cone=[fl(v) for v in x[9:12]], hours=x[12],
                       ent=[e for e in x[15].split('+') if e] if len(x) > 15 else [], nent=int(x[16]) if len(x) > 16 and x[16] else 0)
    return r
def worst(c): return max(abs(v) for v in c)
def endtxt(r): return r['end'] if r['end'] != 'fault' else 'fault ' + r['g']
def key(r): return (r['end'], r['end_s'], tuple(r['pk']), tuple(r['cone']))
def rule1(a, b):  # the study's rule (tableF.py): worst zone
    mxn, mxd, mnn, mnd = max(b['cone']), max(a['cone']), min(b['cone']), min(a['cone'])
    if (mxn > 0.35 and mxn > mxd + 0.35) or (mnn < mnd - 0.35): return 'worse'
    return 'better' if worst(b['cone']) < worst(a['cone']) - 0.35 else 'same'
def rule2(a, b):  # per zone
    anyworse = any(abs(y) > abs(x) + 0.35 for x, y in zip(a['cone'], b['cone']))
    anybetter = any(abs(y) < abs(x) - 0.35 for x, y in zip(a['cone'], b['cone']))
    newover = any(y > 0.35 and x <= 0.35 for x, y in zip(a['cone'], b['cone']))
    newunder = any(y < -0.35 and x >= -0.35 for x, y in zip(a['cone'], b['cone']))
    return anyworse, anybetter, newover, newunder
sets = ['faults', 'dead', 'stall', 'weakp15', 'weakstart', 'pert', 'alt21', 'matrix']
data = {}
for s in sets:
    for m in ('A', 'B', 'A1', 'B1', 'C', 'A3', 'X'):
        p = '%s/opt_%s_%s.csv' % (D, m, s)
        if os.path.exists(p): data[(m, s)] = load(p)
out = open(D + '/opt_changed_rows.csv', 'w', newline='')
w = csv.writer(out)
w.writerow(['set', 'row', 'class', 'option', 'handed_off_zones(zone@s)', 'injected_zone', 'A_end', 'A_end_s', 'A_cone_bot', 'A_cone_mid', 'A_cone_top', 'opt_end', 'opt_end_s', 'opt_cone_bot', 'opt_cone_mid', 'opt_cone_top',
            'delta_bot', 'delta_mid', 'delta_top', 'peak_bot', 'peak_mid', 'peak_top', 'rule1', 'rule2_worse_any_zone', 'new_over', 'new_under'])
COMPS = [('B1', 'A1', 'option B (zone off) against A, both with the autotune model in ride-through'), ('C', 'A1', 'option C (true follow, autotune model) against A'),
         ('X', 'A3', 'option C with the oracle hold-ratio model against A with the same model'), ('B', 'A', 'record: zone off, no model anywhere (the 2026-12-23 measurement) against the pinned A')]
HEALTHY = ('pert', 'alt21', 'matrix')
for m, base, title in COMPS:
    print('\n======== %s ========' % title)
    for s in sets:
        bm, om = base, m
        if s in HEALTHY: bm, om = 'A', {'B1': 'B', 'C': 'C', 'X': 'C', 'B': 'B'}[m]  # healthy sets were run with modes A, B, C only (no row there hands off, so the model choice cannot matter)
        if (bm, s) not in data or (om, s) not in data: continue
        A, O = data[(bm, s)], data[(om, s)]
        ks = sorted(A)
        chg = [k for k in ks if key(A[k]) != key(O[k])]
        handed = [k for k in ks if O[k]['nent'] > 0]
        print('\n-- set %s: %d rows, %d changed, %d with a hand-off' % (s, len(ks), len(chg), len(handed)))
        if s in ('faults', 'dead', 'stall', 'weakp15', 'weakstart'):
            bycls = collections.defaultdict(list)
            for k in ks: bycls[k.split('|')[2]].append(k)
            print('class | rows | hand-off rows | changed | better/same/worse (rule 1) | rule 2 worse any zone | new over | new under | new end DONE | new fault g4/g1/other')
            tot = collections.Counter()
            for c in sorted(bycls):
                cc = [k for k in bycls[c] if k in chg]
                r1 = collections.Counter(rule1(A[k], O[k]) for k in cc)
                r2 = [rule2(A[k], O[k]) for k in cc]
                ne = collections.Counter(O[k]['end'] if O[k]['end'] != 'fault' else 'f' + O[k]['g'] for k in cc)
                oth = len(cc) - ne['done'] - ne['fg4'] - ne['fg1']
                print('%s | %d | %d | %d | %d/%d/%d | %d | %d | %d | %d | %d/%d/%d' % (CLS.get(c, c), len(bycls[c]), sum(1 for k in bycls[c] if O[k]['nent'] > 0), len(cc), r1['better'], r1['same'], r1['worse'],
                      sum(1 for x in r2 if x[0]), sum(1 for x in r2 if x[2]), sum(1 for x in r2 if x[3]), ne['done'], ne['fg4'], ne['fg1'], oth))
                tot.update(dict(rows=len(bycls[c]), hand=sum(1 for k in bycls[c] if O[k]['nent'] > 0), chg=len(cc), better=r1['better'], same=r1['same'], worse=r1['worse'], r2w=sum(1 for x in r2 if x[0]),
                                no=sum(1 for x in r2 if x[2]), nu=sum(1 for x in r2 if x[3]), done=ne['done'], g4=ne['fg4'], g1=ne['fg1'], oth=oth))
            print('TOTAL | %d | %d | %d | %d/%d/%d | %d | %d | %d | %d | %d/%d/%d' % (tot['rows'], tot['hand'], tot['chg'], tot['better'], tot['same'], tot['worse'], tot['r2w'], tot['no'], tot['nu'], tot['done'], tot['g4'], tot['g1'], tot['oth']))
        # extremes (all rows of the set): handed-off zone vs other zones
        def ext(R, hz_only):  # rows where the option handed a zone off; zones are those of the OPTION run, read from the same rows of R
            best = (-99, ''); pkb = (-999, '')
            for k in ks:
                if not O[k]['ent']: continue
                hz = {int(e.split('@')[0]) for e in O[k]['ent']}
                for z in range(3):
                    if (z in hz) != hz_only: continue
                    if R[k]['cone'][z] > best[0]: best = (R[k]['cone'][z], '%s z%d' % (k, z))
                    if k.split('|')[0] in REF:
                        pk = R[k]['pk'][z] - REF[k.split('|')[0]][z]
                        if pk > pkb[0]: pkb = (pk, '%s z%d' % (k, z))
            return best, pkb
        if handed:
            for hz_only, nm in ((True, 'handed-off zone'), (False, 'other zones')):
                b, p = ext(O, hz_only); b0, p0 = ext(A, hz_only)
                print('rows with a hand-off, %s: largest cone %+.2f (%s) option, %+.2f (%s) base; largest true peak above plan peak %+.0f C (%s) option, %+.0f C (%s) base' % (nm, b[0], b[1], b0[0], b0[1], p[0], p[1], p0[0], p0[1]))
        for k in chg:
            c = k.split('|')[2] if s in ('faults', 'dead', 'stall', 'weakp15', 'weakstart') else s
            a, b = A[k], O[k]
            r2 = rule2(a, b)
            inj = k.split('|')[1] if s in ('faults', 'dead', 'stall', 'weakp15', 'weakstart') else ''
            w.writerow([s, k, CLS.get(c, c), m + ' vs ' + base, '+'.join(b['ent']), inj, endtxt(a), a['end_s']] + a['cone'] + [endtxt(b), b['end_s']] + b['cone'] + ['%.2f' % (y - x) for x, y in zip(a['cone'], b['cone'])] + b['pk'] + [rule1(a, b), int(r2[0]), int(r2[2]), int(r2[3])])
out.close()
# global peak extremes over every row of the fault and weak sets, per option
print('\n======== extremes over all rows of faults+dead+stall ========')
for m in ('A', 'B', 'A1', 'B1', 'C', 'A3', 'X'):
    mc = (-99, ''); mp = (-999, '')
    for s in ('faults', 'dead', 'stall', 'weakp15', 'weakstart'):
        if (m, s) not in data: continue
        for k, r in data[(m, s)].items():
            for z in range(3):
                if r['cone'][z] > mc[0]: mc = (r['cone'][z], '%s z%d' % (k, z))
                pk = r['pk'][z] - REF[k.split('|')[0]][z]
                if pk > mp[0]: mp = (pk, '%s z%d' % (k, z))
    print('%s: largest over-fire %+.2f cone (%s); largest true peak above the healthy plan peak %+.0f C (%s)' % (m, mc[0], mc[1], mp[0], mp[1]))

# one line per row that any option changes: the base and the three options side by side (opt_side_by_side.csv)
sb = open(D + '/opt_side_by_side.csv', 'w', newline='')
w2 = csv.writer(sb)
hdr = ['set', 'row', 'class', 'injected_zone']
for nm in ('A1', 'B1', 'C', 'A3', 'X'):
    hdr += [nm + '_handed_off(zone@s)', nm + '_end', nm + '_end_s', nm + '_cone_bot', nm + '_cone_mid', nm + '_cone_top', nm + '_peak_bot', nm + '_peak_mid', nm + '_peak_top']
w2.writerow(hdr)
for s in ('faults', 'dead', 'stall', 'weakp15', 'weakstart'):
    if ('A1', s) not in data: continue
    for k in sorted(data[('A1', s)]):
        if not (key(data[('A1', s)][k]) != key(data[('B1', s)][k]) or key(data[('A1', s)][k]) != key(data[('C', s)][k]) or key(data[('A3', s)][k]) != key(data[('X', s)][k])): continue
        row = [s, k, CLS.get(k.split('|')[2], k.split('|')[2]), k.split('|')[1]]
        for nm in ('A1', 'B1', 'C', 'A3', 'X'):
            r = data[(nm, s)][k]
            row += ['+'.join(r['ent']), endtxt(r), r['end_s']] + ['%.2f' % c for c in r['cone']] + ['%.0f' % p for p in r['pk']]
        w2.writerow(row)
sb.close()
