"""real_noise.py <readings.csv>: on-current (relay on, amps>=1.5) per zone: sample count, resolution, 10-min medians' spread within the run, step statistics."""
import sys, csv, statistics as S
rows = list(csv.DictReader(open(sys.argv[1])))
for z in range(3):
    k = 'z%d_amps' % z if 'z0_amps' in rows[0] else 'z%d_zone_amps' % z
    on = [(float(r['elapsed_s']), float(r[k]), float(r['z%d_temp_c' % z] or 0)) for r in rows
          if r.get('z%d_relay_on' % z) in ('True', '1', 'true') and r[k] not in ('', None) and float(r[k]) >= 1.5]
    if len(on) < 20: print('z%d: %d on-samples' % (z, len(on))); continue
    a = [x[1] for x in on]; vals = sorted(set(a))
    d = [vals[i + 1] - vals[i] for i in range(len(vals) - 1)]
    # 10-min windows: median
    W = {}
    for t, i, T in on: W.setdefault(int(t // 600), []).append((i, T))
    meds = [(w, S.median(x[0] for x in v), len(v), S.mean(x[1] for x in v)) for w, v in sorted(W.items()) if len(v) >= 5]
    sd_in = S.mean(S.pstdev([x[0] for x in v]) for w, v in W.items() if len(v) >= 5)
    steps = [abs(meds[i + 1][1] / meds[i][1] - 1) * 100 for i in range(len(meds) - 1) if meds[i + 1][0] == meds[i][0] + 1]
    # 30-min median-to-median spread within hour
    print('z%d: n=%d res~%.3f A, mean %.2f A, within-10min sd %.3f A (%.2f%%), 10-min median steps: median %.2f%% p90 %.2f%% max %.2f%%, windows %d, on-samples/10min median %d' % (
        z, len(on), min(d) if d else 0, S.mean(a), sd_in, sd_in / S.mean(a) * 100, S.median(steps), sorted(steps)[int(.9 * len(steps))], max(steps), len(meds), S.median(m[2] for m in meds)))
