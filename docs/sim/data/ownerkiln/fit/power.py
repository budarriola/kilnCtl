"""Delivered heater power per zone from the log. Zone order: 0 bottom, 1 mid, 2 top.
Relay/duty columns are per zone (log z2 bottom, z1 mid, z0 top). The z*_amps columns are CT CHANNEL indices (kiln_run_logger.py:288-306 writes ct_current_a[i]),
and ct_channel_map maps CT0 -> Mid (zone 1), CT1 -> Top (zone 0), CT2 -> Bot (zone 2). So bottom current = z2_amps, mid = z0_amps, top = z1_amps."""
import numpy as np, math, sys
import relay as F
from load import load
LOGZ = {0: 2, 1: 1, 2: 0}          # model zone -> log zone (relay, duty)
AMPCOL = {0: 'z2_amps', 1: 'z0_amps', 2: 'z1_amps'}  # model zone -> CT column
RAW = {0: 'ch1_temp_c', 1: 'safety_tc_c', 2: 'ch2_temp_c'}
V = 240.0
def build(d=None, bin_s=30.0, path='readings.csv'):
    if d is None: d = load(path)
    t = d['t']; run = d['state'] == 'running'
    out = {'t': t}
    n = int(t[-1]) + 2
    tsec = np.arange(n) + 0.5
    P = np.zeros((3, n)); stats = []
    for z in range(3):
        lz = LOGZ[z]
        duty = d[f'z{lz}_duty']; rel = d[f'z{lz}_relay']
        on_sec, mt, mr = F.reconstruct_relay(t, duty, rel, run, t[-1])
        amps = d[AMPCOL[z]]; T = d[RAW[z]]
        ok = (amps > 10) & np.isfinite(T)
        # on-current vs raw TC temperature: linear fit
        A = np.vstack([np.ones(ok.sum()), T[ok]]).T
        coef, *_ = np.linalg.lstsq(A, amps[ok], rcond=None)
        Tsec = np.interp(tsec, t[np.isfinite(T)], T[np.isfinite(T)])
        I = coef[0] + coef[1] * Tsec
        P[z] = on_sec[:n] * I * V
        stats.append((z, mt, mr, coef, np.median(amps[ok & (T > 250)])))
    out['P_sec'] = P
    return out, stats
if __name__ == '__main__':
    d = load(sys.argv[1] if len(sys.argv) > 1 else 'readings.csv')
    o, st = build(d)
    for s in st: print('zone %d relay match rule %.3f / corrected %.3f, I(T) = %.3f %+.5f*T, hot median %.2f A' % (s[0], s[2], s[1], s[3][0], s[3][1], s[4]))
    P = o['P_sec']
    t = d['t']
    # sample-based cross check: mean of 240*amps samples per hour
    for h in range(6):
        lo, hi = h * 3600, (h + 1) * 3600
        e = P[:, lo:hi].sum(axis=1) / 3.6e6
        m = (t >= lo) & (t < hi)
        es = [np.nanmean(d[AMPCOL[z]][m]) * V * (hi - lo) / 3.6e6 for z in range(3)]
        print('hour %d recon kWh bot %.3f mid %.3f top %.3f tot %.3f | amps-sample kWh %.3f %.3f %.3f tot %.3f' % (h, *e, e.sum(), *es, sum(es)))
    print('total recon kWh', P.sum(axis=1) / 3.6e6, P.sum() / 3.6e6)
    for lo, hi in ((5941, 9541),):
        e = P[:, lo:hi].sum(axis=1) / (hi - lo)
        print('hold mean W', e)
    np.save(sys.argv[2] if len(sys.argv) > 2 else 'P_sec.npy', P)
