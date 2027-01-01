#!/usr/bin/env python3
"""reh_tab.py <dir with rows_A..E.csv>: prints the summary tables of docs/sim/REHEARSAL_STUDY.md (markdown)."""
import sys, os, csv, collections
D = sys.argv[1]
def load(s):
    p = os.path.join(D, 'rows_%s.csv' % s)
    return list(csv.DictReader(open(p))) if os.path.exists(p) else []
def f(x):
    try: return float(x)
    except Exception: return None
def agg(rows):
    n = len(rows); st = collections.Counter(r['state'] for r in rows)
    w = [f(r['worst_abs']) for r in rows if f(r['worst_abs']) is not None and r['state'] in ('DONE', 'SHORT')]
    lo = [f(r['cone_min']) for r in rows if f(r['cone_min']) is not None and r['state'] in ('DONE', 'SHORT')]
    hi = [f(r['cone_max']) for r in rows if f(r['cone_max']) is not None and r['state'] in ('DONE', 'SHORT')]
    h = [f(r['hours']) for r in rows if r['state'] in ('DONE', 'SHORT')]
    po = [f(r['peak_over_c']) for r in rows if f(r['peak_over_c']) is not None and r['state'] in ('DONE', 'SHORT')]
    sp = [f(r['cone_spread']) for r in rows if f(r['cone_spread']) is not None and r['state'] in ('DONE', 'SHORT')]
    ok = sum(1 for r in rows if r['state'] in ('DONE', 'SHORT') and f(r['worst_abs']) is not None and f(r['worst_abs']) <= 0.35)
    return dict(n=n, st=st, w=max(w) if w else None, lo=min(lo) if lo else None, hi=max(hi) if hi else None, hmin=min(h) if h else None, hmax=max(h) if h else None, po=max(po) if po else None, sp=max(sp) if sp else None, ok=ok)
def cell(a):
    s = '/'.join('%d%s' % (a['st'][k], k[0]) for k in ('DONE', 'SHORT', 'FAULT', 'REFUSED', 'RUNNING', 'ERR') if a['st'][k])
    if a['w'] is None: return s
    return '%s; %+.2f..%+.2f; %.1f-%.1f h; ov %.0f; in band %d/%d' % (s, a['lo'], a['hi'], a['hmin'], a['hmax'], a['po'], a['ok'], a['n'])
PL = ['ok3_low', 'ok3_nom', 'ok3_high', 'ok3_asrun', 'ok5_low', 'ok5_nom', 'ok5_high', 'ok5_asrun']
def table(rows, keyf, keys, title):
    print('\n### ' + title)
    print('| row | ' + ' | '.join(PL) + ' |'); print('|' + '---|' * (len(PL) + 1))
    for k in keys:
        cs = []
        for p in PL:
            sub = [r for r in rows if r['plant'] == p and keyf(r) == k]
            cs.append(cell(agg(sub)) if sub else '')
        print('| %s | ' % (k,) + ' | '.join(cs) + ' |')
if __name__ == '__main__':
    A = load('A')
    table(A, lambda r: (r['cone'], r['prog']), sorted({(r['cone'], r['prog']) for r in A}, key=lambda k: (('04', '6', '10').index(k[0]), k[1])), 'A programs (3 starts pooled)')
    B = load('B')
    if B:
        key = lambda r: r['ctotx'] or ('uneven ' + r['zmass'])
        table(B, lambda r: (r['cone'], key(r)), sorted({(r['cone'], key(r)) for r in B}), 'B loads')
    C = load('C'); D_ = load('D'); E = load('E')
    for nm, rows in (('C seeds (extra)', C), ('D bench PID', D_)):
        if rows: table(rows, lambda r: (r['cone'], r['prog']), sorted({(r['cone'], r['prog']) for r in rows}), nm)
    if E: table(E, lambda r: (r['cone'], r['event']), sorted({(r['cone'], r['event']) for r in E}), 'E events')
    print('\n### every fault or finished short')
    for s in 'ABCDE':
        for r in load(s):
            if r['state'] in ('FAULT', 'SHORT', 'REFUSED', 'ERR', 'RUNNING'): print(r['id'], r['state'], r['cause'], r['hours'], r['cone_off'])
