#!/usr/bin/env python3
"""reh_doc_tab.py <dir>: the condensed tables of REHEARSAL_STUDY.md (prints markdown)."""
import sys, csv, os
D = sys.argv[1]
def load(s): return list(csv.DictReader(open(os.path.join(D, 'rows_%s.csv' % s))))
def fl(x):
    try: return float(x)
    except Exception: return None
PL = ['ok3_low', 'ok3_nom', 'ok3_high', 'ok3_asrun', 'ok5_low', 'ok5_nom', 'ok5_high']
def cell(rows):
    if not rows: return '-'
    good = [r for r in rows if r['state'] in ('DONE', 'SHORT')]
    if not good: return 'n/a'
    lo = min(fl(r['cone_min']) for r in good); hi = max(fl(r['cone_max']) for r in good)
    h0 = min(fl(r['hours']) for r in good); h1 = max(fl(r['hours']) for r in good)
    sh = sum(r['state'] == 'SHORT' for r in rows); ov = max(fl(r['peak_over_c']) for r in good); sp = max(fl(r['cone_spread']) for r in good)
    s = '%+.2f/%+.2f; %.0f-%.0f h; sp %.2f; ov %+.0f' % (lo, hi, h0, h1, sp, ov)
    if sh: s += '; **%d/%d short**' % (sh, len(rows))
    return s
def tab(rows, rowkey, keys, cols=PL):
    print('| row | ' + ' | '.join(cols) + ' |'); print('|' + '---|' * (len(cols) + 1))
    for k in keys: print('| %s | ' % k + ' | '.join(cell([r for r in rows if r['plant'] == p and rowkey(r) == k]) for p in cols) + ' |')
A = load('A'); rk = lambda r: '%s %s' % (r['cone'], 'slow' if r['prog'].startswith('slow') else 'normal')
print('A'); tab(A, rk, [c + ' ' + p for c in ('04', '6', '10') for p in ('normal', 'slow')])
B = load('B'); kb = lambda r: '%s %s' % (r['cone'], ('x' + r['ctotx']) if r['ctotx'] else 'uneven+50%% z%d' % (r['zmass'].split(',').index('1.5')))
print('B'); tab(B, kb, sorted({kb(r) for r in B}, key=lambda s: (('04', '6', '10').index(s.split()[0]), s)), ['ok3_low', 'ok3_nom', 'ok3_high', 'ok5_low', 'ok5_nom', 'ok5_high'])
C = load('C'); print('C'); tab(C, lambda r: r['cone'], ['04', '6', '10'])
Dd = load('D'); print('D'); tab(Dd, rk, [c + ' ' + p for c in ('04', '6', '10') for p in ('normal', 'slow')], ['ok3_nom', 'ok5_nom'])
E = load('E'); print('E'); tab(E, lambda r: r['cone'] + ' ' + r['event'], sorted({r['cone'] + ' ' + r['event'] for r in E}), ['ok3_nom', 'ok5_nom'])
co = [fl(r['candle_over_c']) for r in A if r['candle_over_c']]
print('candle overshoot over 100 C: min %.1f max %.1f n %d' % (min(co), max(co), len(co)))
for pl in PL:
    c = [fl(r['candle_over_c']) for r in A if r['candle_over_c'] and r['plant'] == pl]
    if c: print(pl, '%.1f..%.1f' % (min(c), max(c)))
