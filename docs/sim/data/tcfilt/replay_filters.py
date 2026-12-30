"""TCFILT part A offline: filter placement and size on the REAL top raw reading (MEASURED data), through a port of tc_lag_comp.
usage: replay_filters.py real.csv [tau_cfg=60]
Signal: ch2 raw, zero-order hold to 1 Hz. PV = what the PID sees (lag compensated). spread = sd of PV about its own centred 15 min mean (so a filter's slow lag does not count as noise).
Lateness: synthetic clean ramp 75 C/h through a first-order tube (effective tau at that temperature) -> PV compared with the true kiln temperature, at 300 C and 950 C, and the settle after a 25 C/h stop."""
import csv, sys, math, statistics as st, datetime
sys.path.insert(0, '.')
from lagcomp import Lag, eff_tau
from filters import make, LP
R = list(csv.DictReader(open(sys.argv[1]))); TAU = float(sys.argv[2]) if len(sys.argv) > 2 else 60.0 if __name__ == '__main__' else 60.0
def hh(t): return datetime.datetime.fromtimestamp(float(t), datetime.timezone.utc).strftime('%m-%d %H:%M')
def series(a, b, ch='ch2'):
    idx = [i for i, r in enumerate(R) if a <= hh(r['t']) < b]
    t0 = float(R[idx[0]]['t']); x = []
    k = 0
    n = int(float(R[idx[-1]]['t']) - t0)
    for s in range(n):
        while k + 1 < len(idx) and float(R[idx[k + 1]]['t']) - t0 <= s: k += 1
        x.append(float(R[idx[k]][ch]))
    return x
class Hold:  # weaker lead correction in a hold: continuous factor from a slow rate estimate (no step)
    def __init__(s, fmin=0.25, rref=0.5 / 60.0, slow=300): s.fmin = fmin; s.rref = rref; s.a60 = LP(60); s.buf = []; s.slow = slow; s.f = LP(120); s.fv = 1.0
    def factor(s, x):
        y = s.a60.step(x); s.buf.append(y)
        if len(s.buf) > s.slow: r = abs(y - s.buf[-s.slow - 1]) / s.slow
        else: r = s.rref  # not enough history: full lead
        tgt = min(1.0, s.fmin + (1 - s.fmin) * r / s.rref)
        s.fv = s.f.step(tgt) if len(s.buf) > 1 else 1.0
        return s.fv
class Pipe:
    def __init__(s, spec, place, hold=False, tau=TAU):
        s.pre = make(spec) if place == 'pre' else make('none'); s.post = make(spec) if place == 'post' else make('none'); s.lag = Lag(tau); s.h = Hold() if hold else None
    def step(s, x):
        a = s.pre.step(x); b = s.lag.step(a)
        if s.h: b = a + s.h.factor(x) * (b - a)
        return s.post.step(b)
def run(x, spec, place, hold=False):
    p = Pipe(spec, place, hold); return [p.step(v) for v in x], p.lag.resets
def spread(pv, skip=600):
    n = len(pv); H = 450; d = []
    cs = [0.0]
    for v in pv: cs.append(cs[-1] + v)
    for i in range(skip, n - H):
        lo = max(0, i - H); m = (cs[i + H + 1] - cs[lo]) / (i + H + 1 - lo); d.append(pv[i] - m)
    return st.pstdev(d), max(d) - min(d), max(abs(v) for v in d)
def lateness(spec, place, hold, T0):
    # true kiln ramps 75 C/h for 1 h then holds; the sensor is a first-order lag with the effective tube tau at that temperature
    dt = 1.0; rate = 75.0 / 3600; tt = eff_tau(TAU, T0); n = 3600 + 1800
    p = Pipe(spec, place, hold); T = T0; y = T0; err = []; hist = []
    for k in range(n):
        T = T0 + rate * min(k, 3600)
        y += (T - y) * dt / tt if tt > 0 else T - y
        hist.append(p.step(y) - T)
    # pre-warm so the hold factor sees a ramp: the first 600 s are excluded; report error at the end of the ramp and the worst after the ramp stops (overshoot)
    return hist[3500], max(hist[3600:]), min(hist[3600:])
SPECS = [('none', None), ('lp:10', 'pre'), ('lp:20', 'pre'), ('lp:30', 'pre'), ('lp:60', 'pre'), ('ma:30', 'pre'), ('ma:60', 'pre'), ('med:7', 'pre'), ('med:15', 'pre')]
def table(a, b, label):
    x = series(a, b)
    print('\n### %s: %d s of top raw (ch2) through tc_lag_comp tau %g' % (label, len(x), TAU))
    print('| filter | place | PV spread sd (C) | p2p (C) | max abs (C) | lag-comp resets | predicted duty sd (Kp 0.0182) | lag on 75 C/h at 950 C (C) | lag at 300 C (C) | end-of-ramp overshoot at 950 C (C) |')
    print('|---|---|---|---|---|---|---|---|---|---|')
    rows = []
    for spec, _ in SPECS:
        for place in (('pre', 'post') if spec != 'none' else ('-',)):
            for hold in (False, True) if spec in ('none', 'lp:20', 'lp:30', 'ma:60') else (False,):
                pl = 'pre' if place == '-' else place
                pv, rs = run(x, spec, pl, hold); sd, p2p, mx = spread(pv)
                l950 = lateness(spec, pl, hold, 950.0); l300 = lateness(spec, pl, hold, 300.0)
                name = spec + ('+holdlead' if hold else '')
                print('| %s | %s | %.2f | %.1f | %.1f | %d | %.3f | %+.2f | %+.2f | %+.2f |' % (name, place, sd, p2p, mx, rs, 0.0182 * sd, l950[0], l300[0], l950[1]))
def main():
  for a, b, lab in [('12-26 08:00', '12-26 09:30', 'hold, local midnight to 01:30'), ('12-26 09:40', '12-26 10:14', 'after the electronics box was opened, local 01:40 to 02:13')]:
    table(a, b, lab)
if __name__ == '__main__': main()
