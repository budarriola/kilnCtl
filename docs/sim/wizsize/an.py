"""Tabulate wz.py output. usage: python an.py <outdir> <group> <tag> [tag...]  (first tag is the baseline)."""
import sys, json, re, statistics as st
def load(d, g, t): return json.load(open(f'{d}/{g}_{t}.json'))
def key(r): return (r['name'], r['seed'])
def same_text(d, g, a, b):
    f = lambda t: [l for l in open(f'{d}/{g}_{t}.txt', errors='ignore').read().splitlines() if not l.strip().startswith('FH ')]
    return f(a) == f(b)
if __name__ == '__main__':
    d, g, base, *tags = sys.argv[1:]
    B = {key(r): r for r in load(d, g, base)}
    print(f'baseline {base}: runs {len(B)} aborts {sum(1 for r in B.values() if r["state"]==6)}')
    for t in tags:
        R = {key(r): r for r in load(d, g, t)}
        ab = sum(1 for r in R.values() if r['state'] == 6)
        diffs = [(k, B[k], R[k]) for k in R if k in B and (R[k]['hours'] != B[k]['hours'] or R[k]['state'] != B[k]['state'])]
        print(f'== {t}: runs {len(R)} aborts {ab} (base {sum(1 for r in B.values() if r["state"]==6)}); text identical to base apart from FH lines: {same_text(d,g,base,t)}; runs differing: {len(diffs)}')
        by = {}
        for k, b, r in diffs: by.setdefault(k[0], []).append((r['hours'] - b['hours'] if r['state'] != 6 and b['state'] != 6 else None, b['state'], r['state'], (r['over'] or 0) - (b['over'] or 0)))
        for n, l in by.items():
            dh = [x[0] for x in l if x[0] is not None]
            print(f'   {n}: {len(l)} differ; dhours mean {st.mean(dh):+.2f} max {max(dh):+.2f}' if dh else f'   {n}: {len(l)} differ (state change)', f'dover mean {st.mean(x[3] for x in l):+.2f}', 'states', sorted(set((x[1], x[2]) for x in l)))
        names = sorted(set(k[0] for k in R))
        if g == 'small':
            for n in names:
                rb = [B[k] for k in B if k[0] == n]; rr = [R[k] for k in R if k[0] == n]
                f = lambda rs: f'{sum(1 for r in rs if r["state"]==6)}/{len(rs)} ab, over med {st.median(r["over"] for r in rs if r["over"] is not None):.1f} max {max(r["over"] for r in rs if r["over"] is not None):.1f}'
                print(f'   {n}: base {f(rb)} | {f(rr)}')
