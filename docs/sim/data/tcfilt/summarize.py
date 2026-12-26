"""TCFILT: aggregate results.jsonl (SIMULATED) into markdown tables. usage: summarize.py results.jsonl [results2.jsonl ...]"""
import json, sys, statistics as st, collections
R = [json.loads(l) for f in sys.argv[1:] for l in open(f)]
G = collections.defaultdict(list)
for r in R: G[(r['plant'], r['noise'], r['filt'])].append(r)
def cone(r, c):
    d = r.get(c)
    if not d or 'cone' not in d: return None
    return d['cone'][0] if r['plant'] == '1z' else d['cone'][1]  # the disturbed zone: one-zone's only zone, the middle zone of three
def f(v, p=2): return '-' if v is None else ('%+.*f' % (p, v))
ORDER = ['none', 'lp:10', 'lp:20', 'lp:30', 'ma:60', 'none+h', 'lp:20+h', 'lp:30+h']
for plant in ('1z', '3z'):
    for noise in ('none', 'decay', 'c8', 'c15'):
        rows = [(fl, G[(plant, noise, fl)]) for fl in ORDER if G.get((plant, noise, fl))]
        if not rows: continue
        print('\n#### plant %s, disturbance %s (%d seeds per row)\n' % (plant, noise, len(rows[0][1])))
        print('| filter | AT stored (acc/req/no) | AT end h (mean) | K (mean) | dead s (mean) | Kp (mean) | trips AT | cone04 mean (worst abs) | cone6 mean (worst abs) | cone10 mean (worst abs) | outside +-0.35 (of 3 cones x seeds) | hold rms C (cone6) | hold max C (cone6) | duty sd (cone6) | relay edges/h (cone6) | firing trips |')
        print('|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|')
        for fl, rs in rows:
            n = len(rs); stor = collections.Counter(r['storable'] for r in rs)
            def m(vals): vals = [v for v in vals if v is not None]; return st.mean(vals) if vals else None
            def cs(c):
                v = [cone(r, c) for r in rs]; v = [x for x in v if x is not None]
                return ('%+.2f (%.2f)' % (st.mean(v), max(abs(x) for x in v))) if v else '-'
            allc = [cone(r, c) for r in rs for c in (('cone04', 'cone6') if plant == '3z' else ('cone04', 'cone6', 'cone10'))]; allc = [x for x in allc if x is not None]
            out = sum(1 for x in allc if abs(x) > 0.35)
            gz = [g for r in rs for g in r['gains'] if (plant == '1z' or g['zone'] == 1)]
            K = m([g['K'] for g in gz]); dead = m([g['dead'] for g in gz]); kp = m([g['kp'] for g in gz])
            hw = lambda r, k: (r.get('cone6', {}).get('hw', {}).get('0' if plant == '1z' else '1', {}).get(k))
            ds = m([r.get('cone6', {}).get('duty_sd') for r in rs])
            ft = sum(r.get(c, {}).get('ntrips', 0) for r in rs for c in (('cone04', 'cone6') if plant == '3z' else ('cone04', 'cone6', 'cone10')))
            print('| %s | %d/%d/%d | %s | %s | %s | %s | %s | %s | %s | %s | %d of %d | %s | %s | %s | %s | %d |' % (fl, stor.get('automatic', 0), stor.get('on request', 0), stor.get('no', 0) + stor.get('?', 0),
                  '-' if m([r.get('at_end_h') for r in rs]) is None else '%.1f' % m([r.get('at_end_h') for r in rs]), '-' if K is None else '%.0f' % K, '-' if dead is None else '%.0f' % dead, '-' if kp is None else '%.4f' % kp,
                  sum(int(r['at_trips']) if str(r['at_trips']).isdigit() else 0 for r in rs), cs('cone04'), cs('cone6'), cs('cone10'), out, len(allc),
                  '-' if m([hw(r, 'hold_rms') for r in rs]) is None else '%.2f' % m([hw(r, 'hold_rms') for r in rs]), '-' if m([hw(r, 'hold_max') for r in rs]) is None else '%.1f' % m([hw(r, 'hold_max') for r in rs]),
                  '-' if ds is None else '%.3f' % ds, '-' if m([hw(r, 'edges_per_h') for r in rs]) is None else '%.0f' % m([hw(r, 'edges_per_h') for r in rs]), ft))
