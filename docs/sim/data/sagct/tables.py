"""tables.py <base.csv> <new.csv>: the tables of docs/sim/SAGCT_STUDY.md from the two sag_run outputs of the same rows (final_rows.txt): base = the rule switched off, new = the final code.
A row's group comes from what is done to the kiln, not from its tag: a fault (RX_FAULT), a drop of the power (pw below 1), a current that changes without a sag (RX_PWRDROP_I), no current sensor (RX_NOCT), a thermocouple gap (G rows)."""
import sys, csv, collections
def load(f): return {r['tag']: r for r in csv.DictReader(open(f))}
b, n = load(sys.argv[1]), load(sys.argv[2])
def flt(r): return r['flt'] == '1'
def cones(r):
    try: v = [float(x) for x in r['cone_true'].split('/')]
    except ValueError: return []
    return [x for x in v if x] or v[:1]  # +0.00 stands for a zone the kiln does not have
def over(r): return max(cones(r) or [float('nan')])
def end(r): return float(r['end_h']) * 3600
def same(x, y): return all(x[k] == y[k] for k in ('cone_true', 'end_h', 'fin', 'flt', 'trip', 'fshort'))
def group(t, r):
    e = r['env']; sag = r['when'] != 'none' and float(r['pw']) < 1 and 'RX_PWRDROP_I=' not in e
    if 'RX_NOCT' in e: return 'no current sensor, sag'
    if t.startswith('G'): return 'thermocouple gap' + (' and sag' if sag else '')
    f = 'RX_FAULT=' in e
    if 'RX_PWRDROP_I=' in e: return 'current drop without a sag' + (', real fault' if f else '')
    if f and t in SLIP: return 'slip during a sag (y_, V_)'
    if 'RX_FAULT=weak' in e or 'RX_FAULT=dead' in e: return 'elements partly dead' + (' and sag' if sag else '')
    if f and sag and t[0] == 'T': return 'slip before, after or hot start, sag (T_)'
    if f and sag and t[0] == 'l': return 'thermocouple lost for good and sag (l_, ld_)'
    if f: return 'other real fault and sag' if sag else 'other real fault alone'
    if 'RX_PWRDROP_PERIOD_S' in e: return 'healthy, repeated sags'
    return 'healthy, one sag' if sag else 'healthy, no sag'
SLIP = {t for t in n if t[0] in 'yV' and 'tcstep' in n[t]['env'] and float(n[t]['pw']) < 1}
G = collections.defaultdict(list)
for t in n:
    if t in b: G[group(t, n[t])].append(t)
print('rows only in one file:', sorted(set(b) ^ set(n))[:5])
print('| rows | n | identical | faults without / with the rule | new faults | saved | over +0.35 cone without / with | new over-fires (worst) |\n|---|---|---|---|---|---|---|---|')
for g in sorted(G):
    T = G[g]; new = [t for t in T if not flt(n[t]) and over(n[t]) > 0.35 and (flt(b[t]) or over(b[t]) <= 0.35 or over(n[t]) > over(b[t]) + 0.05)]
    print('| %s | %d | %d | %d / %d | %d | %d | %d / %d | %d%s |' % (g, len(T), sum(same(b[t], n[t]) for t in T), sum(flt(b[t]) for t in T), sum(flt(n[t]) for t in T), sum(flt(n[t]) and not flt(b[t]) for t in T),
          sum(flt(b[t]) and not flt(n[t]) for t in T), sum(not flt(b[t]) and over(b[t]) > 0.35 for t in T), sum(not flt(n[t]) and over(n[t]) > 0.35 for t in T), len(new), ' (%+.2f)' % max(over(n[t]) for t in new) if new else ''))
print('\nnew over-fires:')
for g in sorted(G):
    for t in G[g]:
        if not flt(n[t]) and over(n[t]) > 0.35 and (flt(b[t]) or over(b[t]) <= 0.35 or over(n[t]) > over(b[t]) + 0.05): print('  %-28s %-44s %s %+.2f -> %+.2f' % (g, t, b[t]['trip'] or 'end', over(b[t]), over(n[t])))
print('\nreal fault and sag, both fault: found later than without the rule')
L = sorted(((end(n[t]) - end(b[t]), t) for g in G if any(w in g for w in ('fault', 'slip', 'dead', 'lost')) for t in G[g] if flt(b[t]) and flt(n[t]) and end(n[t]) > end(b[t]) + 1), reverse=True)
print('  %d rows, longest %s' % (len(L), ', '.join('%s %d s' % (t, d) for d, t in L[:6])))
def alone(t):
    for a, c in (('_sag_', '_alone_'), ('p0.8', 'p1'), ('p0.6', 'p1')):
        if a in t and t.replace(a, c) in b: return t.replace(a, c)
A = [(end(n[t]) - end(b[alone(t)]), t) for t in n if alone(t) and flt(b[alone(t)])]
print('against the same fault without a sag: %d rows, %d later (longest %s), %d finished instead of a fault' % (len(A), sum(flt(n[t]) and d > 1 for d, t in A), ', '.join('%s %d s' % (t, d) for d, t in sorted(((d, t) for d, t in A if flt(n[t])), reverse=True)[:4]), sum(not flt(n[t]) for d, t in A)))
print('\nhealthy rows that fault with the rule:')
for g in ('healthy, one sag', 'healthy, repeated sags', 'healthy, no sag'): print('  %s:' % g, ' '.join(t for t in G[g] if flt(n[t])))
