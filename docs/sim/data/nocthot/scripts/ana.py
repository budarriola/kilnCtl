import json, sys, collections
C = sys.argv[1].split(',')
D = {c: {r['tag'].split('|', 1)[1]: r for r in json.load(open(f'res/{c}.json'))} for c in C}
def st(r):
    if r.get('refused'): return 'REFUSED'
    if r.get('finished') and r.get('finshort'): return 'SHORT'
    if r.get('finished') and not r.get('faulted'): return 'DONE'
    if r.get('faulted'): return 'FAULT'
    return 'RUN' if r.get('end_h') is not None else 'NONE'
def g(r):
    t = r.get('trips_l') or []
    return ('g%d' % t[0]['g']) if t else ''
def cs(r):
    c = r.get('cone')
    return '/'.join(x for x in c) if c else '-'
base = D[C[0]]
if len(sys.argv) > 2 and sys.argv[2] == 'diff':
    for k in base:
        row = [(c, st(D[c][k]), g(D[c][k]), D[c][k].get('end_h'), cs(D[c][k])) for c in C]
        if len(set((x[1], x[2], x[3]) for x in row)) > 1 or sys.argv[2:3] == ['all']:
            print(k.ljust(34), ' | '.join('%s %s%s %s %s' % (c, s, ('/' + gg) if gg else '', e, cn) for c, s, gg, e, cn in row))
else:
    for k in base:
        print(k.ljust(34), ' | '.join('%s %s%s %s %s' % (c, st(D[c][k]), ('/' + g(D[c][k])) if g(D[c][k]) else '', D[c][k].get('end_h'), cs(D[c][k])) for c in C))
