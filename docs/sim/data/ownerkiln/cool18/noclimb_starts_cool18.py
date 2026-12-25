"""Without-late-climb hold-out on the extended window from several starts: prints cost (rms over the fit mask) and the late-climb RMS / worst per start.
    python noclimb_starts_cool18.py <work dir with data30.npz> [--starts 6] [--pool 4]"""
import argparse, json, os, sys
import numpy as np
HERE = os.path.dirname(os.path.abspath(__file__)); FIT = os.path.join(HERE, '..', 'fit'); sys.path.insert(0, FIT)
ap = argparse.ArgumentParser(); ap.add_argument('work'); ap.add_argument('--starts', type=int, default=6); ap.add_argument('--pool', type=int, default=4); a = ap.parse_args()
os.environ['KILN_FIT_DATA'] = os.path.join(a.work, 'data30.npz')
import fit
from model import simulate
from multiprocessing import Pool
def main():
    p = json.load(open(os.path.join(FIT, 'final_params.json'))); N, F = p['names'], p['fixed']
    old = [80560, 0.37924, 21.533, 0.22386, 0.28281, 2.4529, 0.026452, 9148.1]  # old-window without-late-climb values (check_holdouts.py output)
    rng = np.random.default_rng(3); starts = [('final', p['values']), ('old-window noclimb', old)]
    for k in range(a.starts):
        starts.append(('random%d' % k, [float(rng.uniform(0.7, 1.4)) * x if n != 'msb' else float(rng.uniform(0.2, 0.5)) for n, x in zip(N, p['values'])]))
    t = fit.T_BIN; climb = (~fit.COOL) & (t >= 12000.0); T = fit.T_OBS
    with Pool(a.pool) as pool:
        for lab, s in starts:
            v, rms, _ = fit.lm(N, list(s), fixed=F, iters=40, pool=pool, verbose=False, mask='noclimb')
            y, _ = simulate(fit.to_plant(N, v, F), t, fit.P_OBS); e = (y - T)[:, climb]
            onb = [n for n, x in zip(N, v) if x <= fit.SPACE[n][0] + 1e-3 * (fit.SPACE[n][1] - fit.SPACE[n][0]) or x >= fit.SPACE[n][1] - 1e-3 * (fit.SPACE[n][1] - fit.SPACE[n][0])]
            print('%-20s fit rms %.3f | climb rms %s worst %s | on bound %s | %s' % (lab, rms, '/'.join('%.1f' % x for x in np.sqrt(np.nanmean(e ** 2, 1))), '/'.join('%.1f' % x for x in np.nanmax(abs(e), 1)), onb or 'none', ' '.join('%s=%.4g' % (n, x) for n, x in zip(N, v))), flush=True)
if __name__ == '__main__': main()
