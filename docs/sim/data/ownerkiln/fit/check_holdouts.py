"""Hold-out checks of DESIGN section 4 on the committed replay data (no run folder needed):  python check_holdouts.py [ownerkiln_replay.csv]
  - final values, whole log: heating RMS <= 4.5 / worst <= 10 C, cool-down RMS <= 3 / worst <= 8 C per zone;
  - values fitted on the HEATING bins only, predicting the cool-down: RMS <= 6 / worst <= 13 C;
  - values fitted without the late climb (t >= 12000 s), predicting that climb: RMS <= 10 / worst <= 16 C.
Exit 1 on any violation. The two alternative value sets are the study's hold-out fits (holdout.py)."""
import csv, json, os, sys
import numpy as np
HERE = os.path.dirname(os.path.abspath(__file__)); sys.path.insert(0, HERE)
from fit import to_plant
from model import simulate
path = sys.argv[1] if len(sys.argv) > 1 else os.path.join(HERE, '..', 'ownerkiln_replay.csv')
rows = list(csv.DictReader(open(path)))
t = np.array([float(r['t_s']) for r in rows]); P = np.array([[float(r[k]) for r in rows] for k in ('p_bot_w', 'p_mid_w', 'p_top_w')])
T = np.array([[float(r[k]) for r in rows] for k in ('tc_bot', 'tc_mid', 'tc_top')]); T[T < -900] = np.nan
cool = np.array([int(r['cool']) for r in rows]) == 1
fp = json.load(open(os.path.join(HERE, 'final_params.json'))); N, F = fp['names'], fp['fixed']
SETS = {'final': fp['values'], 'heatonly': [86374.4, 0.367687, 31.2298, 0.0, 0.343907, 2.48348, 0.029065, 7920.12], 'noclimb': [83358.4, 0.38702, 22.5455, 0.211423, 0.264815, 2.55946, 0.0278574, 8245.85]}
LIM = [('final', 'heating', ~cool, 4.5, 10.0), ('final', 'cool-down', cool, 3.0, 8.0), ('heatonly', 'cool-down', cool, 6.0, 13.0), ('noclimb', 'late climb', (~cool) & (t >= 12000.0), 10.0, 16.0)]
bad = 0
cache = {}
for name, what, m, lr, lm in LIM:
    if name not in cache:
        cache[name], _ = simulate(to_plant(N, SETS[name], F), t, P)
    e = cache[name][:, m] - T[:, m]
    rms = np.sqrt(np.nanmean(e ** 2, axis=1)); mx = np.nanmax(np.abs(e), axis=1)
    ok = bool((rms <= lr).all() and (mx <= lm).all()); bad += not ok
    print('%-9s %-11s rms %s worst %s (limits %.1f / %.1f) %s' % (name, what, ' / '.join('%.1f' % x for x in rms), ' / '.join('%.1f' % x for x in mx), lr, lm, 'ok' if ok else 'VIOLATION'))
sys.exit(1 if bad else 0)
