"""Steady-state loss of the plant with every chamber node held at T (uniform), by path: side walls, floor, lid, linear leak, radiative leak. Solves the slab chains at steady flow by relaxation."""
import numpy as np, json, sys
from fit import to_plant
from props import SIG
def steady_loss(pl, Tc, iters=400):
    T = pl.init(); T[:] = Tc
    n = pl.n
    for _ in range(iters):
        A, g = pl.build(T, 1.0)
        G = pl.p['mdot']
        # hold chamber (H, M) nodes fixed at Tc: solve only slab nodes
        fixed = np.zeros(n, bool); fixed[[0, 1, 2, 3, 4, 5]] = True
        free = ~fixed
        b = g * pl.p['Ta']
        Aff = A[np.ix_(free, free)]; bf = b[free] - A[np.ix_(free, fixed)] @ T[fixed]
        Tn = T.copy(); Tn[free] = np.linalg.solve(Aff, bf)
        if np.max(abs(Tn - T)) < 1e-3: T = Tn; break
        T = 0.5 * T + 0.5 * Tn
    A, g = pl.build(T, 1.0)
    out = {}
    names = ['side_bot', 'side_mid', 'side_top', 'floor', 'lid']
    for s, nm in zip(pl.slabs, names):
        i0 = s['idx'][0]; h = pl.iH[s['z']]
        out[nm] = -A[h, i0] * (T[h] - T[i0])
    p = pl.p; ak = p['Ta'] + 273.15; tk = Tc + 273.15
    out['leak_lin'] = sum(p['gleak']) * (Tc - p['Ta']) + p['mdot'] * (Tc - p['Ta'])
    out['leak_rad'] = sum(p['arad']) * SIG * (tk ** 4 - ak ** 4)
    out['total'] = sum(out.values())
    skins = []
    return out
if __name__ == '__main__':
    names = json.loads(sys.argv[1]); v = json.loads(sys.argv[2]); fixed = json.loads(sys.argv[3])
    for hi in (1.0,):
        kw = dict(fixed); kw['hi'] = hi; pl = to_plant(names, v, kw)
        for Tc in (118, 300, 600, 900, 1100, 1222, 1300):
            o = steady_loss(pl, Tc)
            print('T %5d total %6.0f W | ' % (Tc, o['total']) + ' '.join('%s %.0f' % (k, x) for k, x in o.items() if k != 'total'))
