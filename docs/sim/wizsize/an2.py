"""Phase 2 tabulation of wz.py output (production code): python an2.py <outdir> <group> <baseline_tag> <tag> [tag...]
Per tag: runs, aborts (state 6) against the baseline, runs whose hours or state differ, and for runs finishing in both the mean/max change in hours."""
import sys, json, statistics as st
def load(d, g, t): return json.load(open(f'{d}/{g}_{t}.json'))
def key(r): return (r['name'], r['seed'])
def lines(d, g, t): return [l for l in open(f'{d}/{g}_{t}.txt', errors='ignore').read().splitlines() if not l.strip().startswith('WZ ')]
if __name__ == '__main__':
    d, g, base, *tags = sys.argv[1:]
    B = {key(r): r for r in load(d, g, base)}
    nb = sum(1 for r in B.values() if r['state'] == 6)
    print(f'baseline {base}: runs {len(B)} aborts {nb}')
    for t in tags:
        R = {key(r): r for r in load(d, g, t)}
        ab = sum(1 for r in R.values() if r['state'] == 6)
        same = lines(d, g, base) == lines(d, g, t)
        diff = [k for k in R if k in B and (R[k]['hours'] != B[k]['hours'] or R[k]['state'] != B[k]['state'])]
        both = [k for k in diff if R[k]['state'] != 6 and B[k]['state'] != 6]
        dh = [R[k]['hours'] - B[k]['hours'] for k in both]
        print(f'== {t}: runs {len(R)} aborts {ab} (baseline {nb}); output identical to baseline apart from WZ lines: {same}; runs differing {len(diff)}; '
              f'finished in both and differing {len(both)}' + (f', hours mean {st.mean(dh):+.2f} min {min(dh):+.2f} max {max(dh):+.2f}' if dh else ''))
        by = {}
        for k in diff: by.setdefault(k[0], []).append(k)
        for n, ks in sorted(by.items()):
            ds = [R[k]['hours'] - B[k]['hours'] for k in ks if R[k]['state'] != 6 and B[k]['state'] != 6]
            sc = sum(1 for k in ks if R[k]['state'] != B[k]['state'])
            print(f'   {n}: {len(ks)} differ' + (f', {sc} change state' if sc else '') + (f', hours mean {st.mean(ds):+.2f} max |{max(ds, key=abs):+.2f}|' if ds else ''))
