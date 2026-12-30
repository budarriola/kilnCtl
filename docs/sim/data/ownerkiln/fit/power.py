"""Delivered heater power per zone from the log. Zone order: 0 bottom, 1 mid, 2 top.
Relay/duty columns are per zone (log z2 bottom, z1 mid, z0 top). The z*_amps columns are CT CHANNEL indices (kiln_run_logger.py:288-306 writes ct_current_a[i]),
and the zones configuration's ct_mask maps CT0 -> Mid (zone 1), CT1 -> Top (zone 0), CT2 -> Bot (zone 2). So bottom current = z2_amps, mid = z0_amps, top = z1_amps."""
import numpy as np, math, sys, os
import relay as F
from load import load
LOGZ = {0: 2, 1: 1, 2: 0}          # model zone -> log zone (relay, duty)
LEGACY_AMPCOL = {0: 'z2_amps', 1: 'z0_amps', 2: 'z1_amps'}  # the 2026-12-24 run only: model zone -> CT column of the OLD logger


def zone_amps(d, ct_masks=None):
    """On-current per MODEL zone (0 bottom, 1 mid, 2 top): returns ({zone: array}, source label). Order: (1) z{i}_zone_amps (the logger since 2026-12-24 maps through
    each zone's ct_mask), (2) ct{i}_amps through ct_masks (ct_mask per LOG zone = device zone index, from the zones configuration; bit c = CT channel c = ct{c}_amps;
    the channels in a zone's mask sum, as the device does: zone_sweep_hw_sample_current), (the ct_channel_map zone[] holds RELAY indices and is not used),
    (3) only for the OLD logger format (no zone_amps or ct columns at all): the 2026-12-24 run's z{i}_amps columns, which hold CT channel i, corrected with that run's map.
    Raises ValueError when none is usable (an all-NaN column must never reach the fit)."""
    def usable(a):
        return int(np.isfinite(a).sum()) > 100
    out = {z: d[f'z{LOGZ[z]}_zone_amps'] for z in range(3)}
    if all(usable(a) for a in out.values()):
        return out, 'z{i}_zone_amps'
    if ct_masks is not None:
        out = {}
        for z in range(3):
            chs = [c for c in range(3) if ct_masks[LOGZ[z]] & (1 << c)]
            if not chs:
                break
            out[z] = np.nansum([d[f'ct{c}_amps'] for c in chs], axis=0)
            out[z] = np.where(np.all([np.isfinite(d[f'ct{c}_amps']) for c in chs], axis=0), out[z], np.nan)
        if len(out) == 3 and all(usable(a) for a in out.values()):
            return out, 'ct{i}_amps through the channel map'
    cols = d.get('columns', set())
    if not any(k in cols for k in ('z0_zone_amps', 'ct0_amps')):
        out = {z: d[LEGACY_AMPCOL[z]] for z in range(3)}
        if all(usable(a) for a in out.values()):
            return out, 'legacy z{i}_amps (2026-12-24 run, channel-corrected)'
    raise ValueError('no usable on-current column: need z{i}_zone_amps, or ct{i}_amps with the ct_mask of each zone (snapshot_start.json bodies.zones), or the 2026-12-24 legacy z{i}_amps')


def ct_masks_from_snapshot(path):
    """ct_mask per log zone (device zone index) from a run folder's snapshot_start.json bodies.zones (None when absent or incomplete)."""
    import json, os
    if not path or not os.path.exists(path):
        return None
    zl = json.load(open(path)).get('bodies', {}).get('zones', {})
    zl = zl.get('zones') if isinstance(zl, dict) else None
    if not isinstance(zl, list):
        return None
    out = [None] * 3
    for pos, z in enumerate(zl):
        i = z.get('index', pos) if isinstance(z, dict) else None
        if isinstance(i, int) and 0 <= i < 3 and isinstance(z.get('ct_mask'), int):
            out[i] = z['ct_mask'] & 7
    return out if all(m is not None for m in out) else None


RAW = {0: 'ch1_temp_c', 1: 'safety_tc_c', 2: 'ch2_temp_c'}
V = 240.0
def build(d=None, bin_s=30.0, path='readings.csv', ct_masks=None):
    if d is None: d = load(path)
    AMPS, amps_src = zone_amps(d, ct_masks)
    print('on-current source:', amps_src)
    t = d['t']; run = d['state'] == 'running'
    out = {'t': t}
    n = int(t[-1]) + 2
    tsec = np.arange(n) + 0.5
    P = np.zeros((3, n)); stats = []
    for z in range(3):
        lz = LOGZ[z]
        duty = d[f'z{lz}_duty']; rel = d[f'z{lz}_relay']
        on_sec, mt, mr = F.reconstruct_relay(t, duty, rel, run, t[-1])
        amps = AMPS[z]; T = d[RAW[z]]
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
    o, st = build(d, ct_masks=ct_masks_from_snapshot(os.path.join(os.path.dirname(os.path.abspath(sys.argv[1] if len(sys.argv) > 1 else 'readings.csv')), 'snapshot_start.json')))
    for s in st: print('zone %d relay match rule %.3f / corrected %.3f, I(T) = %.3f %+.5f*T, hot median %.2f A' % (s[0], s[2], s[1], s[3][0], s[3][1], s[4]))
    P = o['P_sec']
    t = d['t']
    # sample-based cross check: mean of 240*amps samples per hour
    for h in range(6):
        lo, hi = h * 3600, (h + 1) * 3600
        e = P[:, lo:hi].sum(axis=1) / 3.6e6
        m = (t >= lo) & (t < hi)
        es = [np.nanmean(AMPS[z][m]) * V * (hi - lo) / 3.6e6 for z in range(3)]
        print('hour %d recon kWh bot %.3f mid %.3f top %.3f tot %.3f | amps-sample kWh %.3f %.3f %.3f tot %.3f' % (h, *e, e.sum(), *es, sum(es)))
    print('total recon kWh', P.sum(axis=1) / 3.6e6, P.sum() / 3.6e6)
    for lo, hi in ((5941, 9541),):
        e = P[:, lo:hi].sum(axis=1) / (hi - lo)
        print('hold mean W', e)
    np.save(sys.argv[2] if len(sys.argv) > 2 else 'P_sec.npy', P)
