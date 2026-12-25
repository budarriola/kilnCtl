"""What the late cool-down can fix. For each fitted value (and each fixed prior) change it by +10 % (ambient +2 C, voltage +4 %) and report the RMS change of the predicted
reading over three windows: heating, the first 6 h 07 min of cool-down (old fit window), and the late cool-down (after 6 h 07 min, new). Then a Fisher analysis of the 8 fitted values
(log-parameter Jacobian, 0.5 C noise): the smallest eigenvalue direction and the correlations, for the old window and the whole extended window.
    python sensitivity_cool18.py <work dir with data30.npz> [--params json]"""
import argparse, json, os, sys
import numpy as np
HERE = os.path.dirname(os.path.abspath(__file__)); FIT = os.path.join(HERE, '..', 'fit'); sys.path.insert(0, FIT)
ap = argparse.ArgumentParser(); ap.add_argument('work'); ap.add_argument('--params', default=os.path.join(FIT, 'final_params.json'))
a = ap.parse_args()
os.environ['KILN_FIT_DATA'] = os.path.join(a.work, 'data30.npz')
import fit
from model import simulate
p = json.load(open(a.params)); N, V, F = p['names'], list(p['values']), p['fixed']
t, T, P = fit.T_BIN, fit.T_OBS, fit.P_OBS; ts = fit.T_STOP; tc = ts + 22020.0
W = {'heat': t < ts, 'cool<=6h07': (t >= ts) & (t < tc), 'late': t >= tc}
def run(v=None, fixed=None, ta=None, pscale=1.0):
    pl = fit.to_plant(N, V if v is None else v, F if fixed is None else fixed)
    if ta is not None: pl.p['Ta'] = ta
    return simulate(pl, t, P * pscale)[0]
base = run()
def rep(label, y):
    out = []
    for w, m in W.items():
        d = (y - base)[:, m]; out.append(' / '.join('%.1f' % np.sqrt(np.mean(d[z][np.isfinite(T[z][m])] ** 2)) for z in range(3)))
    print('%-34s heat %-16s cool<=6h07 %-16s late %-16s' % (label, *out))
print('RMS change of the prediction (C, bottom / mid / top) for a +10 %% change')
for i, n in enumerate(N):
    v = list(V); v[i] *= 1.1; rep('%s +10%%' % n, run(v=v))
for k, f in (('kscale', 1.0), ('L', 0.0762), ('floor_k', 0.5), ('lid_k', 1.0), ('cface', 1500.0)):
    fx = dict(F); fx[k] = fx.get(k, f) * 1.1; rep('%s +10%% (fixed prior)' % k, run(fixed=fx))
rep('ambient +2 C', run(ta=8.5 + 2.0)); rep('ambient -2 C', run(ta=8.5 - 2.0)); rep('line voltage +4 %', run(pscale=1.08))
v = list(V); v[N.index('hx')] = 6.9; v[N.index('Fx')] = 0.04; rep('coupling hx 6.9, Fx 0.04 (heat-only fit)', run(v=v))
print()
def jac(mask):
    u0 = np.array([fit.u_of(n, x) for n, x in zip(N, V)]); cols = []
    r0 = base[:, mask]
    for i in range(len(N)):
        u = u0.copy(); u[i] += 1e-3; v = [fit.v_of(n, x) for n, x in zip(N, u)]
        cols.append(((run(v=v)[:, mask] - r0) / 1e-3).ravel())
    J = np.array(cols).T; ok = np.isfinite(J).all(1); return J[ok] / 0.5
for lab, m in (('heating + first 6h07 (old window)', t < tc), ('whole extended log', t >= 0), ('late cool-down only', t >= tc)):
    J = jac(m); H = J.T @ J; w, U = np.linalg.eigh(H)
    sd = np.sqrt(np.diag(np.linalg.inv(H + 1e-12 * np.eye(len(N)))))
    print('%s: eigenvalue ratio min/max %.2e; 1-sigma (0.5 C noise, others free) in log units: %s' % (lab, w[0] / w[-1], ' '.join('%s %.3f' % (n, s) for n, s in zip(N, sd))))
    Cn = np.linalg.inv(H + 1e-12 * np.eye(len(N))); d = np.sqrt(np.diag(Cn)); R = Cn / np.outer(d, d)
    pairs = sorted(((abs(R[i, j]), N[i], N[j]) for i in range(len(N)) for j in range(i)), reverse=True)[:4]
    print('   strongest correlations:', ', '.join('%s-%s %.2f' % (b, c, x) for x, b, c in pairs))
