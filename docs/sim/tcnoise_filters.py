"""TCNOISE candidate (b): control-side filters on the real top-zone readings, evaluated offline (10 s samples, causal, as a firmware filter would run).
PV = the reading the PID sees. Reference = the reading's own slow trend: the median of the on-state samples (not within 4 samples after an own edge) in a +-5 min window.
Metrics over 06:30:00Z..end of the data (the noisy stretch): sd, mean and extreme of PV - reference; PID duty swing predicted as Kp * sd (Kp 0.0182);
lag of the filter on a clean 3 C/min ramp (s)."""
import csv, sys, os, statistics as st
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
R = list(csv.DictReader(open(os.path.join(os.path.dirname(os.path.abspath(__file__)), 'data', 'tcnoise', 'readings_cols.csv'))))
z = 0
T = [float(r['z0_temp_c']) for r in R]; ON = [float(r['z0_zone_amps']) > 5 for r in R]; ts = [r['time_iso'] for r in R]
def med(x): s = sorted(x); return s[len(s) // 2]
def f_raw(seq, on):
    return list(seq)
def f_median(n):
    def f(seq, on): return [med(seq[max(0, i - n + 1):i + 1]) for i in range(len(seq))]
    return f
def f_mean(n):
    def f(seq, on): return [sum(seq[max(0, i - n + 1):i + 1]) / len(seq[max(0, i - n + 1):i + 1]) for i in range(len(seq))]
    return f
def f_blank(nb, hold_max=12):
    """hold the PV from before an own relay edge for nb samples after the edge (at most hold_max samples in a row), else follow the reading"""
    def f(seq, on):
        out, held, since = [], None, 99
        for i, v in enumerate(seq):
            if i > 0 and on[i] != on[i - 1]: since, held = 0, out[-1]
            else: since += 1
            out.append(held if (held is not None and since < nb) else v)
        return out
    return f
def f_slew(limit):
    def f(seq, on):
        out = [seq[0]]
        for v in seq[1:]:
            d = v - out[-1]; out.append(out[-1] + max(-limit, min(limit, d)))
        return out
    return f
def f_slew_blank(limit, nb):
    def f(seq, on):
        b = f_blank(nb)(seq, on); return f_slew(limit)(b, on)
    return f
F = [('raw', f_raw), ('median 5 (50 s)', f_median(5)), ('median 7 (70 s)', f_median(7)), ('median 9 (90 s)', f_median(9)), ('mean 12 (120 s window)', f_mean(12)),
     ('slew 1 C / 10 s', f_slew(1.0)), ('slew 2 C / 10 s', f_slew(2.0)), ('blank 4 samples after an own edge', f_blank(4)), ('blank 5, then slew 2', f_slew_blank(2.0, 5))]
idx = [i for i in range(len(R)) if '2026-12-26T06:30:00Z' <= ts[i]]
ref = []
for i in idx:
    w = [T[k] for k in range(max(0, i - 30), min(len(R), i + 31)) if ON[k] and not any(ON[k - j] != ON[k - j - 1] for j in range(0, 5) if k - j - 1 >= 0)]
    ref.append(med(w) if w else T[i])
print('| filter | PV - trend sd (C) | mean (C) | min / max (C) | predicted PID duty sd (Kp 0.0182) | lag on a 3 C/min ramp (s) |\n|---|---|---|---|---|---|')
ramp = [20 + 0.5 * k for k in range(200)]; ron = [True] * 200
for name, f in F:
    pv = f(T, ON)
    e = [pv[i] - r for i, r in zip(idx, ref)]
    pr = f(ramp, ron); lag = max(0.0, (ramp[-1] - pr[-1]) / 0.5 * 10.0)
    print('| %s | %.2f | %+.2f | %.1f / %+.1f | %.3f | %.0f |' % (name, st.pstdev(e), st.mean(e), min(e), max(e), 0.0182 * st.pstdev(e), lag))
