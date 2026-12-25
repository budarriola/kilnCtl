import numpy as np, json
from fit import *
F = {"wd": 3.26, "kscale": 1.0, "L": 0.0762, "lid_k": 1.0, "floor_k": 0.5}
N = ["M", "msb", "hx", "Fx", "beta0", "mdot", "ar2", "tube_rho"]
sets = {'noclimb': [83358.4, 0.38702, 22.5455, 0.211423, 0.264815, 2.55946, 0.0278574, 8245.85],
        'heatonly': [86374.4, 0.367687, 31.2298, 0.0, 0.343907, 2.48348, 0.029065, 7920.12],
        'final': [84637.4, 0.373483, 24.2781, 0.215141, 0.299581, 2.56494, 0.0279619, 8674.64]}
for k, v in sets.items():
    y, _ = simulate(to_plant(N, v, F), T_BIN, P_OBS)
    for lab, m in (('late climb (heating, t >= 12000 s)', HEAT & (T_BIN >= 12000)), ('heating', HEAT), ('cool-down', COOL), ('hold 5800-9500', (T_BIN >= 5800) & (T_BIN < 9500))):
        e = y[:, m] - T_OBS[:, m]
        print('%-9s %-36s rms %s worst %s bias %s' % (k, lab, ' / '.join('%.1f' % np.sqrt(np.nanmean(x ** 2)) for x in e), ' / '.join('%.1f' % np.nanmax(abs(x)) for x in e), ' / '.join('%+.1f' % np.nanmean(x) for x in e)))
    m = (T_BIN >= 5800) & (T_BIN < 9500); e = y[:, m] - T_OBS[:, m]
    print('%-9s hold drift (last 10 bins - first 10) %s' % (k, ' / '.join('%+.1f' % (x[-10:].mean() - x[:10].mean()) for x in e)))
