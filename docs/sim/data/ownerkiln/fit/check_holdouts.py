"""Hold-out checks of DESIGN section 4 on the committed replay data, COMPUTED from the current final_params.json (no stored values, no run folder needed):
    python check_holdouts.py [ownerkiln_replay.csv] [--iters 30] [--pool 8]
  - final values, whole log: heating RMS <= 4.5 / worst <= 10 C, cool-down RMS <= 3 / worst <= 8 C per zone;
  - values REFITTED on the HEATING bins only (started from the final values), predicting the cool-down: RMS <= 6 / worst <= 13 C;
  - values refitted without the late climb (t >= 12000 s), predicting that climb: RMS <= 10 / worst <= 16 C.
Each refit prints its values next to the final ones and names every value that sits on a bound of the search space (a value on a bound is reported, not hidden).
The refits take a few minutes (8 values, bounded Levenberg-Marquardt, numpy only). Exit 1 on any limit violation. No gate runs this script: run it after a refit."""
import argparse, csv, json, os, sys, tempfile
import numpy as np
HERE = os.path.dirname(os.path.abspath(__file__)); sys.path.insert(0, HERE)
ap = argparse.ArgumentParser()
ap.add_argument('csv', nargs='?', default=os.path.join(HERE, '..', 'ownerkiln_replay.csv'))
ap.add_argument('--iters', type=int, default=30)
ap.add_argument('--pool', type=int, default=8)
args = ap.parse_args()
rows = list(csv.DictReader(open(args.csv)))
t = np.array([float(r['t_s']) for r in rows]); P = np.array([[float(r[k]) for r in rows] for k in ('p_bot_w', 'p_mid_w', 'p_top_w')])
T = np.array([[float(r[k]) for r in rows] for k in ('tc_bot', 'tc_mid', 'tc_top')]); T[T < -900] = np.nan
cool = np.array([int(r['cool']) for r in rows]) == 1
t_stop = float(t[np.argmax(cool)])
npz = os.path.join(tempfile.mkdtemp(prefix='okhold_'), 'data30.npz')
np.savez(npz, t=t, P=P, T=T, t_stop=t_stop, t_last=t[-1])
os.environ['KILN_FIT_DATA'] = npz
import fit
from model import simulate
from multiprocessing import Pool


def main():
    fp = json.load(open(os.path.join(HERE, 'final_params.json'))); N, F = fp['names'], fp['fixed']
    sets = {'final': list(fp['values'])}
    with Pool(args.pool) as pool:
        for name, mask in (('heatonly', 'heat'), ('noclimb', 'noclimb')):
            v, rms, _ = fit.lm(N, list(fp['values']), fixed=F, iters=args.iters, pool=pool, verbose=False, mask=mask)
            sets[name] = [float(x) for x in v]
            onb = [n for n, x in zip(N, v) if x <= fit.SPACE[n][0] + 1e-3 * (fit.SPACE[n][1] - fit.SPACE[n][0]) or x >= fit.SPACE[n][1] - 1e-3 * (fit.SPACE[n][1] - fit.SPACE[n][0])]
            print('%-9s fitted values %s  (final %s)  on a bound: %s' % (name, ' '.join('%s=%.5g' % (n, x) for n, x in zip(N, v)), ' '.join('%.5g' % x for x in fp['values']), onb or 'none'))
    LIM = [('final', 'heating', ~cool, 4.5, 10.0), ('final', 'cool-down', cool, 3.0, 8.0), ('heatonly', 'cool-down', cool, 6.0, 13.0), ('noclimb', 'late climb', (~cool) & (t >= 12000.0), 10.0, 16.0)]
    bad = 0
    cache = {}
    for name, what, m, lr, lm_ in LIM:
        if name not in cache:
            cache[name], _ = simulate(fit.to_plant(N, sets[name], F), t, P)
        e = cache[name][:, m] - T[:, m]
        rms = np.sqrt(np.nanmean(e ** 2, axis=1)); mx = np.nanmax(np.abs(e), axis=1)
        ok = bool((rms <= lr).all() and (mx <= lm_).all()); bad += not ok
        print('%-9s %-11s rms %s worst %s (limits %.1f / %.1f) %s' % (name, what, ' / '.join('%.1f' % x for x in rms), ' / '.join('%.1f' % x for x in mx), lr, lm_, 'ok' if ok else 'VIOLATION'))
    return 1 if bad else 0


if __name__ == '__main__':
    sys.exit(main())
