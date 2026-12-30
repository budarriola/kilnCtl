"""Python port of firmware tc_lag_comp.c (tc_lag_comp_step, effective tau cap, filter tau) used by the TCFILT offline replays.
Ported line for line from firmware/KilnFW/App/drivers/control/tc_lag_comp.c at commit 8421784a6; float32 not emulated (doubles)."""
import math
GLITCH = 10.0; MAXDT = 5.0; MAXCORR = 60.0
CAP = [(600.0, 60.0), (900.0, 31.0), (1100.0, 20.0), (1250.0, 15.0)]
def eff_tau(conf, t):
    if not conf > 0 or not math.isfinite(t): return conf
    cap = CAP[-1][1]
    if t <= CAP[0][0]: cap = CAP[0][1]
    else:
        for i in range(1, 4):
            if t <= CAP[i][0]:
                f = (t - CAP[i-1][0]) / (CAP[i][0] - CAP[i-1][0]); cap = CAP[i-1][1] + f * (CAP[i][1] - CAP[i-1][1]); break
    sc = min(1.5, max(1.0, conf / 60.0))
    return min(60.0, conf, cap * sc)
def filt_tau(tau): return min(60.0, max(5.0, tau / 4.0))
class Lag:
    def __init__(s, tau=60.0): s.tau = tau; s.primed = False; s.prev = 0.0; s.d1 = 0.0; s.d2 = 0.0; s.corr = 0.0; s.held = False; s.hdt = 0.0; s.resets = 0
    def reset(s): s.primed = False; s.prev = s.d1 = s.d2 = s.corr = 0.0; s.held = False; s.hdt = 0.0; s.resets += 1
    def step(s, meas, dt=1.0):
        tau = s.tau
        if not tau > 0: return meas
        if not math.isfinite(meas):
            if s.primed: s.reset()
            return meas
        if s.primed:
            span = dt + s.hdt; jump = abs(meas - s.prev) > GLITCH
            if span > MAXDT or (jump and s.held): s.reset()
            elif jump: s.held = True; s.hdt += dt; s.corr = 0.0; return meas
        if not s.primed:
            s.primed = True; s.prev = meas; s.d1 = s.d2 = s.corr = 0.0; return meas
        span = dt + s.hdt; s.held = False; s.hdt = 0.0
        rate = (meas - s.prev) / span; s.prev = meas
        et = eff_tau(tau, meas); tf = filt_tau(et); a = span / (tf + span)
        s.d1 += a * (rate - s.d1); s.d2 += a * (s.d1 - s.d2)
        c = max(-MAXCORR, min(MAXCORR, et * s.d2)); s.corr = c
        return meas + c
