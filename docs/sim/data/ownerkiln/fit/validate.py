"""Validation and extrapolation for a parameter set: replay stats, closed-loop 118 C hold, reach / skin / climb at 1000-1200 C for brackets, cone 6 segment times."""
import numpy as np, json, sys
from fit import to_plant, report, T_BIN, P_OBS, T_OBS, HEAT, COOL, T_STOP
from model import Plant, simulate
from tube import Tube
def i_of_T(T):  # hot on-current vs TC temperature per zone (power.py fit), A
    return np.array([15.217 - 0.00126 * T[0], 14.952 - 0.00144 * T[1], 13.850 - 0.00106 * T[2]])
V = 240.0
def window_render(duty):
    on = np.floor(np.clip(duty, 0, 1) * 60.0)
    return np.where(on < 10.0, 0.0, np.where(60.0 - on < 0.1, 60.0, on)) / 60.0
def run_state_to(pl, t_end_s, dt=30.0):
    """replay the logged input up to t_end_s; returns plant state, tube state"""
    T = pl.init(); W = np.full(3, pl.p['Ta']); B = W.copy(); tb = Tube(pl.p['wd'], rho=pl.p['tube_rho'])
    for k in range(int(t_end_s / dt)):
        T = pl.step(T, P_OBS[:, k], dt); W, B = tb.step(T[:3], W, B, dt)
    return T, W, B, tb
def hold_loop(pl, t0=5800.0, minutes=60, sp=118.0, dt=30.0):
    """PI per zone on the TC reading (offset included) holding sp; firmware window rendering (floor, <10 s dropped); delivered fraction."""
    T, W, B, tb = run_state_to(pl, t0, dt)
    off = np.array(pl.p['tc_off'])
    integ = np.array([0.15, 0.05, 0.08]); kp, ki = 0.10, 0.10 / 1200.0
    frac = []; err = []
    # each 60 s window: 2 steps of 30 s
    for w in range(int(minutes)):
        rd = B - off
        e = sp - rd
        integ = np.clip(integ + ki * e * 60.0, 0, 1)
        duty = np.clip(kp * e + integ, 0, 1)
        f = window_render(duty)
        P = f * i_of_T(T[:3]) * V
        for _ in range(2):
            T = pl.step(T, P, dt); W, B = tb.step(T[:3], W, B, dt)
        if w >= 10: frac.append(f); err.append(rd - sp)
    return np.mean(frac, 0), np.mean(err, 0)
LOGGED_HOLD = None
def logged_hold(t0=5800.0, minutes=60):
    m = (T_BIN >= t0) & (T_BIN < t0 + minutes * 60)
    I = np.array([14.68, 14.34, 13.38]) * np.array([1.05, 1.05, 1.05])  # near-cold current (I(118 C))
    I = i_of_T(np.array([118.0, 118.0, 118.0]))
    return P_OBS[:, m].mean(1) / (I * V)
def full_power(pl, hours=30.0, dt=60.0, stop_at=None):
    T = pl.init(); W = np.full(3, pl.p['Ta']); B = W.copy(); tb = Tube(pl.p['wd'], rho=pl.p['tube_rho']); off = np.array(pl.p['tc_off'])
    hist = []
    for k in range(int(hours * 3600 / dt)):
        P = i_of_T(np.minimum(T[:3], 1400.0)) * V
        T = pl.step(T, P, dt); W, B = tb.step(T[:3], W, B, dt)
        hist.append(B - off)
    return np.array(hist), T, pl
def skin_temps(pl, T):
    out = []
    for s in pl.slabs:
        Ts = T[s['idx']]; w = s['w']; ae = s['ae']
        from props import k_brick
        gl = k_brick(Ts[-1], pl.p['kscale'] * s['kmul'], pl.p['hi']) * ae[-1] / (0.5 * w[-1])
        out.append(pl.skin_est(Ts[-1], gl, ae[-1], s['hmul']))
    return out  # side bottom, side mid, side top, floor, lid
def ramp_segment(pl, rate_c_h, t_from=1000.0, t_to=1222.0, pre_rate=150.0, dt=30.0):
    """Drive the plant along a ramp (pre_rate C/h from cold, full-power capped) to t_from, then rate_c_h to t_to; per-zone P-only tracking of the reading with duty <= 1.
    Returns (time from t_from to all zones >= t_to, h) or None if not reached in 12 h, and the lag at the end."""
    T = pl.init(); W = np.full(3, pl.p['Ta']); B = W.copy(); tb = Tube(pl.p['wd'], rho=pl.p['tube_rho']); off = np.array(pl.p['tc_off'])
    sp = pl.p['Ta']; t = 0.0; phase = 0; t1 = None; integ = np.zeros(3)
    while t < 40 * 3600:
        rd = B - off
        if phase == 0:
            sp = min(sp + pre_rate * dt / 3600.0, t_from)
            if rd.min() >= t_from - 1.0: phase = 1; t1 = t; sp = t_from
        else:
            sp = min(sp + rate_c_h * dt / 3600.0, t_to)
            if rd.min() >= t_to - 2.0: return (t - t1) / 3600.0, (t1 / 3600.0)
        e = sp - rd
        integ = np.clip(integ + e * dt / 1800.0 * 0.02, 0, 1)
        duty = np.clip(0.05 * e + integ, 0, 1)
        P = duty * i_of_T(np.minimum(T[:3], 1400.0)) * V
        T = pl.step(T, P, dt); W, B = tb.step(T[:3], W, B, dt); t += dt
        if phase == 1 and t - t1 > 12 * 3600: return None, t1 / 3600.0
    return None, None
if __name__ == '__main__':
    names = json.loads(sys.argv[1]); v = json.loads(sys.argv[2]); fixed = json.loads(sys.argv[3]) if len(sys.argv) > 3 else {}
    pl = to_plant(names, v, fixed)
    report(names, v, fixed, 'replay')
    Ts, W, B, tb = run_state_to(to_plant(names, v, fixed), T_STOP)
    print('SKIN at the heat stop (replay): side %.0f %.0f %.0f floor %.0f lid %.0f C; hot face %.0f %.0f %.0f; mass %.0f %.0f %.0f' % (*skin_temps(pl, Ts), *Ts[:3], *Ts[3:6]))
    lh = logged_hold(); f, e = hold_loop(to_plant(names, v, fixed))
    print('HOLD logged delivered fraction %.3f %.3f %.3f | closed-loop %.3f %.3f %.3f | ratio %.2f %.2f %.2f | mean err %+.1f %+.1f %+.1f' % (*lh, *f, *(f / lh), *e))
    BR = json.loads(sys.argv[4]) if len(sys.argv) > 4 else [["as-run", 1.0, 1.0, 1.0, 1.0]]
    for lab, hi, mdm, arm, glm, xg in BR:
        def mk():
            kw = dict(fixed); kw['hi'] = hi; kw['xgrow'] = xg
            p2 = to_plant(names, v, kw)
            p2.p['arad'] = tuple(a * arm for a in p2.p['arad']); p2.p['mdot'] *= mdm; p2.p['gleak'] = tuple(g * glm for g in p2.p['gleak'])
            return p2
        p2 = mk()
        h, T, _ = full_power(p2, hours=30.0)
        tt = np.arange(1, len(h) + 1) / 60.0
        reach = h[-1]; t1222 = [tt[np.argmax(h[:, z] >= 1222)] if (h[:, z] >= 1222).any() else np.nan for z in range(3)]
        rates = []
        for lo, hi_ in ((1000, 1100), (1100, 1200)):
            r = []
            for z in range(3):
                a = np.argmax(h[:, z] >= lo); b = np.argmax(h[:, z] >= hi_)
                r.append((hi_ - lo) / float(b - a) if (h[:, z] >= hi_).any() else np.nan)
            rates.append(r)
        sk = skin_temps(p2, T)
        fp = [((tt[np.argmax(h[:, z] >= 1222)] - tt[np.argmax(h[:, z] >= 1000)]) if (h[:, z] >= 1222).any() else np.nan) for z in range(3)]
        print('         full power from cold: 1000 -> 1222 C takes %s h (bottom / mid / top)' % ['%.2f' % x for x in fp])
        print('%-8s reach (30 h full power) %.0f %.0f %.0f C | t1222 h %s | full-power C/min 1000-1100 %s 1100-1200 %s | skin at 30 h side %.0f %.0f %.0f floor %.0f lid %.0f' % (
            lab, *reach, ['%.2f' % x for x in t1222], ['%.2f' % x for x in rates[0]], ['%.2f' % x for x in rates[1]], *sk))
        for rate in (100.0, 150.0):
            seg, t_at = ramp_segment(mk(), rate)
            print('         cone 6 segment 1000->1222 C at %3.0f C/h: %s (setpoint needs %.2f h); 1000 C reached at %s h' % (rate, 'not reached in 12 h' if seg is None else '%.2f h' % seg, 222.0 / rate, 'n/a' if t_at is None else '%.2f' % t_at))
