"""atswrev3: recomputes the numbers of ATHIGH_STUDY.md 11.3 from the committed atswrev2_meas_*.csv.gz (run in this folder: python atswrev3_recompute.py [ARM]).
A/h per judged cycle (A >= 0), cycles after the first ARM excluded (default 2, the shipped AZ_RL_RESP_ARM); healthy = state DONE with 'relay measured';
drift = the drifting zone's cycles that started at or after the injection (start >= at)."""
import csv, gzip, re, sys, collections
ARM = int(sys.argv[1]) if len(sys.argv) > 1 else 2
def load(set_, nz):
    with gzip.open('atswrev2_meas_%s_n%s.csv.gz' % (set_, nz), 'rt', newline='') as f: return list(csv.DictReader(f))
def ratio(fr):
    v = sorted(int(x) for x in fr.split('/')) if fr else [0, 1, 0]
    return v[2] / v[1] if v[1] else 0.0
def healthy(rows):
    out = []
    for r in rows:
        if r['state'] != 'DONE' or 'relay measured' not in r['reason'] or r['cyc'] == '': continue
        a, c = float(r['Ah']), int(r['cyc'])
        if c > ARM and a >= 0: out.append((a, r['key'], r['zone'], c, ratio(r['fr']), r['reason'][:4], int(re.search(r'T(\d+)', r['key']).group(1)) if re.search(r'T(\d+)', r['key']) else 0))
    return sorted(out)
print('ARM', ARM)
for nz in ('0.3', '1.0'):
    m, l = healthy(load('main', nz)), healthy(load('lag', nz))
    print('noise', nz)
    print('  main grid: %d rows with cycles, %d cycles, smallest A/h %.3f (%s zone %s cyc %d)' % (len({x[1] for x in m}), len(m), m[0][0], m[0][1], m[0][2], m[0][3]))
    print('  lag sweep: %d rows, %d cycles, smallest A/h %.3f (%s zone %s cyc %d, slowest over middle %.2f, T %d)' % (len({x[1] for x in l}), len(l), l[0][0], l[0][1], l[0][2], l[0][3], l[0][4], l[0][6]))
    for lim in (1.7, 2.0, 2.5):
        s = [x for x in l if x[4] <= lim]
        print('    at slowest over middle <= %.1f: %.3f (%d cycles)' % (lim, s[0][0], len(s)))
    both = sorted(m + l)
    print('  main + lag smallest %.3f; main + lag at T > 1000: %.3f' % (both[0][0], [x for x in both if x[6] > 1000][0][0]))
    d = []
    for r in load('drift', nz):
        if r['cyc'] == '': continue
        k = re.search(r'top(\S+?)_T(\d+)_z(\d)_r(\S+)_at(\d+)', r['key'])
        z, at, T = int(k.group(3)), int(k.group(5)), int(k.group(2))
        a, c = float(r['Ah']), int(r['cyc'])
        if int(r['zone']) == z and int(r['start']) >= at and c > ARM and a >= 0: d.append((a, T, r['key']))
    d.sort(reverse=True)
    print('  drift cycles after the injection: %d, largest %.3f (%s); largest at T > 1000: %.3f' % (len(d), d[0][0], d[0][2], [x for x in d if x[1] > 1000][0][0]))
    hm = min(m[0][0], l[0][0]); dm = [x for x in d if x[1] > 1000][0][0]
    print('  healthy smallest / threshold 0.07 = %.2f; threshold / largest armed drift = %.2f' % (hm / 0.07, 0.07 / dm))
