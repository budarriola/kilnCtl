import numpy as np
# DEADCOLD prototype B: LOW-T RAIL notice replayed on the executor's own 10 s trace. Per zone, advice only: over the last WIN_S seconds every second was a ramp, the zone's duty was at the rail
# (>= DUTY_MIN per 10 s row) and its reading was more than LAG_C below the shared setpoint (the ramp lock band), and its reading stayed below T_MAX_C (a cold zone has the most heat headroom).
P = dict(WIN_S=1200, DUTY_MIN=0.95, LAG_C=25.0, T_MAX_C=500.0)
def replay(fn, nz=3, **kw):
    p = dict(P, **kw)
    a = np.genfromtxt(fn, delimiter=',', names=True)
    t = a['t']; w = int(p['WIN_S'] / 10); res = {}
    for z in range(nz):
        m = a['m%d' % z]; d = a['d%d' % z]
        cond = (a['dwell'] == 0) & (a['state'] == 1) & (d >= p['DUTY_MIN']) & ((a['sp'] - m) > p['LAG_C']) & (m < p['T_MAX_C']) & (a['rt%d' % z] == 0)
        cs = np.concatenate([[0], np.cumsum(cond)])
        for i in range(w, len(t)):
            if cs[i + 1] - cs[i + 1 - w] == w: res[z] = round(float(t[i] / 3600.0), 2); break
    return res
if __name__ == '__main__':
    import sys
    for f in sys.argv[1:]: print(f, replay(f))
