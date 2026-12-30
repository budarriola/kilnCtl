"""TCNOISE candidate (a): the detector, replayed on a 10 s log (real readings.csv columns in data/tcnoise/readings_cols.csv, or a sim trace).
Rule (per zone, once per 10 s sample k): d = reading[k] - reading[k-1]; the sample is a QUALIFYING EVENT when |d| >= D_MIN and the zone's own relay changed state in sample k
or k-1 and the sign agrees with that edge (off edge -> d < 0, on edge -> d > 0, or the sample after an off edge recovers: d > 0). N_EV events inside WIN_S seconds latch a per-zone warning
(advice only; never a fault, never gates, never changes a reading). Reports first detection time and the false positives on every other zone/time."""
import csv, sys, datetime
D_MIN, N_EV, WIN_S = 5.0, 3, 1800
def t(s): return datetime.datetime.strptime(s, '%Y-%m-%dT%H:%M:%SZ').timestamp()
def detect(times, temp, on, d_min=D_MIN, n_ev=N_EV, win=WIN_S):
    ev, first = [], None
    for k in range(2, len(temp)):
        if temp[k] is None or temp[k-1] is None: continue
        d = temp[k] - temp[k-1]
        if abs(d) < d_min: continue
        e_now, e_prev = on[k] != on[k-1], on[k-1] != on[k-2]
        ok = (e_now and (d > 0) == on[k]) or (e_prev and d > 0)
        if ok:
            ev.append(times[k]); ev = [x for x in ev if times[k] - x <= win]
            if len(ev) >= n_ev and first is None: first = times[k]
    return first, ev
if __name__ == '__main__':
    R = list(csv.DictReader(open(sys.argv[1] if len(sys.argv) > 1 else 'readings_cols.csv')))
    T = [t(r['time_iso']) for r in R]
    for z in range(3):
        temp = [float(r['z%d_temp_c' % z]) if r['z%d_temp_c' % z] != '' else None for r in R]
        on = [float(r['z%d_zone_amps' % z] or 0) > 5 for r in R]
        first, ev = detect(T, temp, on)
        big = max((abs(temp[k] - temp[k-1]), R[k]['time_iso']) for k in range(1, len(R)) if temp[k] is not None and temp[k-1] is not None)
        print('zone', z, 'first detection', R[[i for i in range(len(T)) if T[i] == first][0]]['time_iso'] if first else None, 'largest 10 s change', big)
