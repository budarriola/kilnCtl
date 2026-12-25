"""Bounded Levenberg-Marquardt (numpy only) for the prototype plant. Parameters live in a transformed space: log for scales, logistic-free clamp for bounded."""
import numpy as np, json, sys, os
from multiprocessing import Pool
from model import Plant, simulate
try:
    D = np.load(os.environ.get('KILN_FIT_DATA', 'data30.npz')); T_OBS, P_OBS, T_BIN = D['T'], D['P'], D['t']; T_STOP = float(D['t_stop'])
    HEAT = T_BIN < T_STOP; COOL = ~HEAT
except FileNotFoundError:  # model-only use (check_holdouts.py builds the data from the committed replay csv)
    T_OBS = P_OBS = T_BIN = HEAT = COOL = None; T_STOP = 0.0
# name: (lo, hi, log, default)
SPACE = {
    'kscale': (0.6, 1.8, True, 1.0), 'L': (0.050, 0.110, False, 0.0762), 'M': (1e3, 300e3, True, 60e3),
    'hx': (0.0, 80.0, False, 10.0), 'Fx': (0.0, 3.0, False, 1.0),
    'gl0': (0.0, 10.0, False, 1.0), 'gl1': (0.0, 10.0, False, 1.0), 'gl2': (0.0, 10.0, False, 1.0), 'gleak': (0.0, 12.0, False, 3.0),
    'floor_k': (0.3, 4.0, True, 1.0), 'lid_k': (0.3, 4.0, True, 1.0), 'tau': (5.0, 400.0, True, 60.0), 'water': (0.0, 0.03, False, 0.0),
    'msb': (0.05, 0.9, False, 1/3), 'plume': (0.0, 0.5, False, 0.0), 'rho_s': (0.6, 2.0, True, 1.0), 'off1': (-4, 4, False, 0.0), 'off2': (-4, 6, False, 2.45),
    'gshare_t': (0.0, 1.0, False, 0.5), 'wd': (0.3, 6.0, True, 1.6), 'tube_rho': (500.0, 30000.0, True, 2800.0), 'wd0': (0.3, 6.0, True, 1.6), 'ar0': (0.0, 0.05, False, 0.0), 'ar1': (0.0, 0.05, False, 0.0), 'ar2': (0.0, 0.05, False, 0.0), 'arad': (0.0, 0.08, False, 0.005), 'ashare_t': (0.0, 1.0, False, 0.5), 'mdot': (0.0, 10.0, False, 1.0), 'beta0': (0.0, 1.0, False, 0.5), 'am_per_kj': (0.002, 0.3, True, 0.06), 'wd1': (0.3, 6.0, True, 1.6), 'wd2': (0.3, 6.0, True, 1.6), 'cface': (300.0, 60e3, True, 1500.0),
}
def to_plant(names, v, fixed):
    kw = dict(fixed)
    vals = dict(zip(names, v)); vals.update({k: kw.pop(k) for k in list(kw) if k in SPACE})
    pk = {}
    for k in ('kscale', 'L', 'M', 'hx', 'Fx', 'floor_k', 'lid_k', 'tau', 'water', 'plume', 'cface', 'mdot', 'beta0', 'xgrow', 'hi', 'am_per_kj'):
        if k in vals: pk[k] = vals[k]
    if 'wd' in vals: pk['wd'] = (vals['wd'],) * 3
    if 'wd0' in vals: pk['wd'] = (vals['wd0'], vals['wd1'], vals['wd2'])
    if 'ar0' in vals or 'ar2' in vals: pk['arad'] = (vals.get('ar0', 0.0), vals.get('ar1', 0.0), vals.get('ar2', 0.0))
    if 'arad' in vals:
        st = vals.get('ashare_t', 0.5); pk['arad'] = (vals['arad'] * (1 - st) / 2, vals['arad'] * (1 - st) / 2, vals['arad'] * st)
    if 'tube_rho' in vals: pk['tube_rho'] = vals['tube_rho']
    if 'gl0' in vals or 'gl2' in vals: pk['gleak'] = (vals.get('gl0', 0.0), vals.get('gl1', 0.0), vals.get('gl2', 0.0))
    if 'gleak' in vals:
        st = vals.get('gshare_t', 0.5); pk['gleak'] = (vals['gleak'] * (1 - st) / 2, vals['gleak'] * (1 - st) / 2, vals['gleak'] * st)
    if 'msb' in vals: pk['mshare'] = (vals['msb'], (1 - vals['msb']) / 2, (1 - vals['msb']) / 2)
    if 'rho_s' in vals: pk['rho'] = 500.0 * vals['rho_s']
    if 'off1' in vals or 'off2' in vals: pk['tc_off'] = (0.0, vals.get('off1', 0.0), vals.get('off2', 2.45))
    for k, x in kw.items(): pk[k] = tuple(x) if isinstance(x, list) else x
    return Plant(**pk)
def u_of(n, v):
    lo, hi, lg, _ = SPACE[n]; v = min(max(v, lo), hi)
    return np.log(v) if lg else v / (hi - lo if hi > lo else 1)
def v_of(n, u):
    lo, hi, lg, _ = SPACE[n]
    v = np.exp(u) if lg else u * (hi - lo)
    return min(max(v, lo), hi)
def residuals(args):
    names, v, fixed, mask_name = args
    pl = to_plant(names, v, fixed)
    y, _ = simulate(pl, T_BIN, P_OBS)
    m = {'all': np.ones_like(HEAT), 'heat': HEAT, 'cool': COOL, 'early': T_BIN < 12000.0, 'noclimb': ~((T_BIN >= 12000.0) & HEAT)}[mask_name] if isinstance(mask_name, str) else mask_name
    e = (y - T_OBS)[:, m]
    e = np.where(np.isfinite(e), e, 0.0)
    return e.ravel()
def lm(names, v0, fixed=None, mask='all', iters=40, pool=None, verbose=True, prior=None):
    fixed = fixed or {}
    u = np.array([u_of(n, x) for n, x in zip(names, v0)])
    vs = lambda u: [v_of(n, x) for n, x in zip(names, u)]
    def pri(u):  # gaussian priors on chosen params: dict name -> (mean, sd) in VALUE space
        if not prior: return np.zeros(0)
        vv = dict(zip(names, vs(u)))
        return 16.4 * np.array([(vv[k] - m) / s for k, (m, s) in prior.items() if k in vv])
    r = residuals((names, vs(u), fixed, mask)); r = np.concatenate([r, pri(u)]); cost = r @ r
    lam = 1e-2
    for it in range(iters):
        h = 1e-3
        jobs = []
        for i in range(len(u)):
            up = u.copy(); up[i] += h; jobs.append((names, vs(up), fixed, mask))
        rs = pool.map(residuals, jobs) if pool else list(map(residuals, jobs))
        J = np.array([(np.concatenate([rp, pri(u + h * np.eye(len(u))[i])]) - r) / h for i, rp in enumerate(rs)]).T
        g = J.T @ r; Hm = J.T @ J
        improved = False
        for _ in range(8):
            du = -np.linalg.solve(Hm + lam * np.diag(np.diag(Hm) + 1e-9), g)
            un = u + du
            un = np.array([u_of(n, v_of(n, x)) for n, x in zip(names, un)])
            rn = residuals((names, vs(un), fixed, mask)); rn = np.concatenate([rn, pri(un)]); cn = rn @ rn
            if cn < cost:
                u, r, cost = un, rn, cn; lam = max(lam / 3, 1e-6); improved = True; break
            lam *= 4
        if verbose:
            print('it %2d rms %.3f lam %.1e ' % (it, np.sqrt(cost / len(r)), lam) + ' '.join('%s=%.4g' % (n, x) for n, x in zip(names, vs(u))), flush=True)
        if not improved and lam > 1e6: break
    return vs(u), np.sqrt(cost / len(r)), J
def report(names, v, fixed=None, label=''):
    pl = to_plant(names, v, fixed or {})
    y, _ = simulate(pl, T_BIN, P_OBS)
    out = {}
    for z, n in enumerate(('bot', 'mid', 'top')):
        e = y[z] - T_OBS[z]; ok = np.isfinite(e)
        hh = ok & HEAT; cc = ok & COOL
        out[n] = (np.sqrt(np.mean(e[hh] ** 2)), np.abs(e[hh]).max(), np.sqrt(np.mean(e[cc] ** 2)), np.abs(e[cc]).max())
        print('%s %s heat rms %.2f max %.2f | cool rms %.2f max %.2f' % (label, n, *out[n]))
    return out, y
