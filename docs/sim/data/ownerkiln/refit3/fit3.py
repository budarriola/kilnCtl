"""Refit of the ownerkiln plant to the complete autotune log of 2026-12-25/26 (numpy only). Residuals: raw thermocouple bins (30 s), bottom/mid/top; the top zone after 31500 s
(its thermocouple moves with its own heater) counts only the part of the error beyond a 6 C dead band. Parameters: model2.Plant kwargs; SPACE gives (lo, hi, log)."""
import json, os, sys, numpy as np
from model3 import Plant, simulate
import data2
T_BIN, P_OBS, T_OBS, T_STOP = data2.load(os.environ.get('KILN_FIT_DATA', os.path.join(os.path.dirname(os.path.abspath(__file__)), 'ownerkiln3_replay.csv')))
T_ART = 31500.0; DEAD = 6.0
HOLD_CLIMB = (22000.0, 28000.0)   # held-out piece of the climb
COOL_FIT_MIN = 500.0              # cooldown bins whose mean raw reading is below this are held out
_mean = np.nanmean(T_OBS, axis=0)
FITM = np.ones(len(T_BIN), bool)
FITM &= ~((T_BIN >= HOLD_CLIMB[0]) & (T_BIN < HOLD_CLIMB[1]))
FITM &= ~((T_BIN > T_STOP) & (_mean < COOL_FIT_MIN))
if os.environ.get('FITALL') == '1': FITM[:] = True
SPACE = {'M': (1e3, 400e3, True), 'msb': (0.05, 0.9, False), 'hx': (0, 400, False), 'Fx': (0, 4, False), 'beta0': (0, 1, False), 'mdot': (0, 15, False),
         'ar2': (0, 0.1, False), 'tube_rho': (500, 40000, True), 'xgrow': (0.02, 4, True), 'hi': (0.05, 6, True), 'kscale': (0.2, 3, True), 'floor_k': (0.1, 4, True), 'lid_k': (0.1, 4, True),
         'cface': (300, 60000, True), 'L': (0.03, 0.15, False), 'rho_s': (0.005, 2.5, True), 'gleak': (0, 30, False), 'off1': (-12, 12, False), 'off2': (-12, 12, False), 'cs': (1e3, 4e5, True), 'taus': (300, 1e5, True), 'ps0': (0.9, 1.1, False), 'ps1': (0.9, 1.1, False), 'ps2': (0.9, 1.1, False)}
BASE = dict(L=0.0762, floor_k=0.5, lid_k=1.0, wd=(3.26,) * 3, Ta=23.2, T0=23.2)
def to_plant(names, v, extra=None):
    kw = dict(BASE)
    d = dict(zip(names, v)); d.update(extra or {})
    for k in ('M', 'hx', 'Fx', 'beta0', 'mdot', 'xgrow', 'xg950', 'hi', 'kscale', 'floor_k', 'lid_k', 'cface', 'L', 'tube_rho', 'Ta', 'T0', 'cs', 'taus'):
        if k in d: kw[k] = d[k]
    if 'msb' in d: kw['mshare'] = (d['msb'], (1 - d['msb']) / 2, (1 - d['msb']) / 2)
    if 'ar2' in d: kw['arad'] = (0.0, 0.0, d['ar2'])
    if 'gleak' in d: kw['gleak'] = (d['gleak'] / 4, d['gleak'] / 4, d['gleak'] / 2)
    if 'ps0' in d or 'ps1' in d or 'ps2' in d: kw['ps'] = (d.get('ps0', 1.0), d.get('ps1', 1.0), d.get('ps2', 1.0))
    if 'off1' in d or 'off2' in d: kw['tc_off'] = (0.0, d.get('off1', 0.0), d.get('off2', 0.0))
    if 'rho_s' in d: kw['rho'] = 500.0 * d['rho_s']
    return Plant(**kw)
def resid_arrays(y):
    e = y - T_OBS
    e = np.where(np.isfinite(e), e, 0.0)
    art = (T_BIN > T_ART) & (T_BIN < T_STOP)
    e[2] = np.where(art, np.sign(e[2]) * np.maximum(np.abs(e[2]) - DEAD, 0.0), e[2])
    return e
# Hold duty split: the replay of the logged power cannot see how the heat is divided between the zones (they are coupled stiffly), so the steady duty of each zone at the hold
# (closed loop PI from the plant state at the hold start, to the logged mean readings) is compared with the duty decoded from the log (power / (zone current x 240 V)).
T_H0 = 32400.0; HW = ((38000.0, 43000.0), (47000.0, 52000.0)); W_DUTY = float(os.environ.get('WDUTY', '60'))
_K0 = int(np.searchsorted(T_BIN, T_H0))
_full = (np.array([14.884, 14.634, 13.546])[:, None] - np.array([0.000302, 0.000494, 0.000238])[:, None] * np.where(np.isfinite(T_OBS), T_OBS, 0)) * 240.0
_DUTY = P_OBS / _full
_SP = np.array([np.nanmean(T_OBS[z][(T_BIN >= 43000) & (T_BIN < 52000)]) for z in range(3)])
DUTY_LOG = [np.array([_DUTY[z][(T_BIN >= a) & (T_BIN < b)].mean() for z in range(3)]) for a, b in HW]
def duty_resid(pl):
    from model3 import closed_hold
    y, _ = simulate(pl, T_BIN[:_K0 + 1], P_OBS[:, :_K0 + 1], snap=_K0)
    dd = closed_hold(pl, pl.snapshot, T_BIN[_K0] + 15.0, 52000.0 + 15.0, _SP)
    tt = T_BIN[_K0] + 15.0 + 30.0 * np.arange(dd.shape[1])
    out = []
    for (a, b), dl in zip(HW, DUTY_LOG):
        m = (tt >= a) & (tt < b); out.append((dd[:, m].mean(1) - dl) * W_DUTY)
    return np.tile(np.concatenate(out), int(os.environ.get('DUTYREP', '200')))   # repeated so the six numbers weigh like a few percent of the 14000 temperature residuals
def residuals(args):
    names, v, extra = args
    pl = to_plant(names, v, extra)
    y, _ = simulate(pl, T_BIN, P_OBS * np.array(pl.p.get('ps', (1, 1, 1)))[:, None])
    m = FITM
    e = resid_arrays(y)
    wh = float(os.environ.get('WHOLD', '1'))
    if wh != 1.0: e = e * np.where((T_BIN > 33000.0) & (T_BIN < T_STOP), wh, 1.0)[None, :]
    r = e[:, m].ravel()
    return np.concatenate([r, duty_resid(pl)]) if W_DUTY > 0 else r
def u_of(n, v):
    lo, hi, lg = SPACE[n]; v = min(max(v, lo), hi); return np.log(v) if lg else v / (hi - lo)
def v_of(n, u):
    lo, hi, lg = SPACE[n]; v = np.exp(u) if lg else u * (hi - lo); return min(max(v, lo), hi)
def lm(names, v0, extra=None, iters=40, pool=None, verbose=True):
    u = np.array([u_of(n, x) for n, x in zip(names, v0)])
    vs = lambda u: [v_of(n, x) for n, x in zip(names, u)]
    r = residuals((names, vs(u), extra)); cost = r @ r; lam = 1e-2; prev = 1e30
    for it in range(iters):
        h = 1e-3
        jobs = []
        for i in range(len(u)):
            up = u.copy(); up[i] += h; jobs.append((names, vs(up), extra))
        rs = pool.map(residuals, jobs) if pool else list(map(residuals, jobs))
        J = np.array([(rp - r) / h for rp in rs]).T
        g = J.T @ r; Hm = J.T @ J; improved = False
        for _ in range(8):
            du = -np.linalg.solve(Hm + lam * np.diag(np.diag(Hm) + 1e-9), g)
            un = np.array([u_of(n, v_of(n, x)) for n, x in zip(names, u + du)])
            rn = residuals((names, vs(un), extra)); cn = rn @ rn
            if cn < cost: u, r, cost = un, rn, cn; lam = max(lam / 3, 1e-6); improved = True; break
            lam *= 4
        if verbose: print('it %2d rms %.3f ' % (it, np.sqrt(cost / len(r))) + ' '.join('%s=%.4g' % (n, x) for n, x in zip(names, vs(u))), flush=True)
        if not improved and lam > 1e6: break
        if improved and prev - cost < 2e-4 * prev: break
        prev = cost
    return vs(u), np.sqrt(cost / len(r))
def report(names, v, extra=None, label=''):
    y, _ = simulate(to_plant(names, v, extra), T_BIN, P_OBS); e = resid_arrays(y)
    bands = [(0, 100), (100, 300), (300, 600), (600, 800), (800, 900), (900, 1000)]
    for z, nm in enumerate(('bot', 'mid', 'top')):
        s = []
        for lo, hi in bands:
            m = np.isfinite(T_OBS[z]) & (T_OBS[z] >= lo) & (T_OBS[z] < hi) & (T_BIN < T_STOP)
            s.append('%d-%d: %5.1f/%+5.1f' % (lo, hi, np.sqrt((e[z][m] ** 2).mean()) if m.any() else 0, e[z][m].mean() if m.any() else 0))
        m = T_BIN < T_STOP
        print(label, nm, 'ALL rms %.1f |' % np.sqrt((e[z][m] ** 2).mean()), ' '.join(s))
    return y
if __name__ == '__main__':
    from multiprocessing import Pool
    names = sys.argv[1].split(','); v0 = [float(x) for x in sys.argv[2].split(',')]
    pins = {k: float(x) for k, x in (a.split('=') for a in sys.argv[5].split(','))} if len(sys.argv) > 5 and sys.argv[5] else {}
    outf = sys.argv[4] if len(sys.argv) > 4 else 'fit2_out.json'
    with Pool(int(os.environ.get('POOL', 8))) as pool:
        v, rms = lm(names, v0, extra=pins, pool=pool, iters=int(sys.argv[3]) if len(sys.argv) > 3 else 40)
    report(names, v, pins, label='fit')
    y, _ = simulate(to_plant(names, v, pins), T_BIN, P_OBS); e = resid_arrays(y)[:, FITM]
    json.dump(dict(names=names, values=v, pins=pins, rms=rms, rms_unweighted=float(np.sqrt((e ** 2).mean()))), open(outf, 'w'))
