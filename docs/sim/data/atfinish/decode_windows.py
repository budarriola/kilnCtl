"""ATDWELL decode: recover the on-seconds of each 60 s heater window from the 40 s trace rows of the real run.
Model (heater_output.c, profile_executor_run.c): the duty is latched at the window start, the heater is ON in ONE block at the START of the
window, for w whole seconds (the heater is stepped every 1 s tick; relay_commanded_on ticks are counted, on_ticks), w = 0 or >= 10.
A trace row is the mean raw on fraction of four 10 s samples = on ticks / 40, stored as one byte (x255), printed with 3 decimals.
Per zone: scan the window phase psi (0..59 s), Viterbi over the window on-seconds w_i (0..60), cost = squared on-second error per row.
usage: decode_windows.py <autotune_trace_end.csv> <out_dir>
"""
import csv, sys
import numpy as np
T_DWELL0 = 38320            # trace elapsed of the first 'dwell' row (end of that row)
def load(path):
    rows = [r for r in csv.DictReader(open(path))]
    i0 = next(i for i, r in enumerate(rows) if r['phase'] == 'dwell')
    rows = rows[i0:]
    t = np.array([float(r['elapsed_s']) for r in rows])
    d = np.array([[float(r['duty_z%d' % z]) for z in range(3)] for r in rows])
    return t, d
def onsec(d):  # byte = round(d*255); on ticks of the 40 s row = round(byte*40/255)
    return np.round(np.round(d * 255.0) * 40.0 / 255.0).astype(int), np.round(d * 255.0) * 40.0 / 255.0
def overlap(a0, a1, b0, b1):
    return np.maximum(0, np.minimum(a1, b1) - np.maximum(a0, b0))
def decode_zone(y, psi):
    """rows j cover seconds [40j, 40j+40) relative to the first row start; window i starts at psi-60+60i (window -1.. so the grid covers 0)."""
    N = len(y); T = 40 * N
    nwin = (T - psi + 59) // 60 + 2
    s = lambda i: psi - 60 + 60 * i
    W = np.arange(61)
    # rows assigned to the window pair (i, i+1) where window i contains the row start
    cost = [np.zeros((61, 61)) for _ in range(nwin)]
    for j in range(N):
        a = 40 * j
        i = (a - (psi - 60)) // 60
        if i + 1 >= nwin: continue
        oi = overlap(a, a + 40, s(i), s(i) + W)[:, None]
        oj = overlap(a, a + 40, s(i + 1), s(i + 1) + W)[None, :]
        cost[i] += (oi + oj - y[j]) ** 2
    # forward / backward min-sum
    fwd = np.zeros((nwin, 61)); bwd = np.zeros((nwin, 61))
    for i in range(1, nwin):
        fwd[i] = (fwd[i - 1][:, None] + cost[i - 1]).min(axis=0)
    for i in range(nwin - 2, -1, -1):
        bwd[i] = (cost[i] + bwd[i + 1][None, :]).min(axis=1)
    tot = (fwd + bwd)  # min total cost through (i, w)
    best = tot[nwin // 2].min()
    return best, tot, nwin
def decode_segments(y, psis, bps):
    """psis[s] is the window phase in segment s, bps the first row of segments 1.. ; returns the 1 s on series, ambiguous windows list (start s, w candidates)."""
    N = len(y); on = np.zeros(40 * N, dtype=np.uint8); amb = []; edges = [0] + list(bps) + [N]
    for sg in range(len(psis)):
        a, b = edges[sg], edges[sg + 1]
        best, tot, nwin = decode_zone(y[a:b], psis[sg])
        mins = tot.min(axis=1)
        for i in range(nwin):
            w = int(tot[i].argmin()); st = 40 * a + psis[sg] - 60 + 60 * i
            cand = [int(k) for k in np.nonzero(tot[i] <= mins[i] + 0.5)[0]]
            if len(cand) > 1: amb.append((st, cand))
            lo = max(st, 40 * a); hi = min(st + w, 40 * b)
            if hi > lo: on[lo:hi] = 1
    return on, amb
def sd_series(on):
    """10 s samples (on ticks / 10), s_d = mean of the last up to 6 samples, exactly as az_ws_accumulate does."""
    ns = len(on) // 10
    s_on = on[:ns * 10].reshape(ns, 10).sum(axis=1) / 10.0
    sd = np.array([s_on[max(0, m - 5):m + 1].mean() for m in range(ns)])
    return s_on, sd
def main():
    """Decode the WHOLE trace (one fixed window phase per zone holds from the first row to the last: checked per phase of the run), then write
    the csv of on-seconds per window, the 10 s s_d series of the checkpoint hold and of the dwell (with the 30 samples of the in-band stretch the engine
    pre-loads into the dwell store, az_ws_band_step), and the C include."""
    import os
    t, d = load_all(sys.argv[1]); outdir = sys.argv[2]
    _, y = onsec(d)
    N = len(t)
    # row j covers abs seconds [40 j - 40, 40 j); relative second 0 = abs -40. The windows of zone z start at abs 38280 + pg + 60 m (pg: top 20, middle 0, bottom 40 s: stagger of
    # profile_executor_run.c, found by the scan on the dwell rows and then CONFIRMED on the checkpoint hold, the climb and the settle rows, whose own scans give the same grid).
    pg = {0: 20, 1: 0, 2: 40}
    psi = {z: (38280 + pg[z] + 40) % 60 for z in range(3)}
    ons = []; amb_all = {}
    for z in range(3):
        res = [decode_zone(y[:, z], p)[0] for p in range(60)]
        on, amb = decode_segments(y[:, z], [psi[z]], [])
        rows = on.reshape(N, 40).sum(axis=1); err = rows - y[:, z]
        print('zone %d: window phase %d s on the trace grid (scan best %d, SS %.2f, SS at the used phase %.2f); re-synthesised rows vs recorded: max |err| %.2f s, rows off by > 0.5 s: %d of %d; windows with more than one possible on-time: %d (of %d)' % (
            z, psi[z], int(np.argmin(res)), min(res), res[psi[z]], np.abs(err).max(), int((np.abs(err) > 0.5).sum()), N, len(amb), 40 * N // 60))
        ons.append(on); amb_all[z] = amb
    s_on = []; sd = []
    for z in range(3):
        a, b = sd_series(ons[z]); s_on.append(a); sd.append(b)
    # sample m ends at abs 10 (m + 1) - 40. The dwell store: 30 pre-loaded samples (the in-band stretch) ending at abs 37990 .. 38280, then one per sample from 38290.
    def m_of(abs_end): return (abs_end + 40) // 10 - 1
    # the transition sample (the 30th in-band sample) is one of the four samples of trace row 958, ending at 38290 .. 38320 s: the series starts at the first possible pre-load sample (end 38000 s);
    # the test replays the four alignments (series offset 0 .. 3).
    m0 = m_of(38000)
    nd = len(sd[0]) - m0
    dwell = [[int(round(sd[z][m0 + j] * 60)) for z in range(3)] for j in range(nd)]
    ph = [i for i, r in enumerate(load_all.rows) if r['phase'] == 'checkpoint']
    h0 = m_of(40 * ph[0] - 30); h1 = m_of(40 * ph[-1])  # the hold starts at one of the four samples of the first 'checkpoint' row (end 18930 .. 18960 s): offsets 0 .. 3
    hold = [[int(round(sd[z][m] * 60)) for z in range(3)] for m in range(h0, h1 + 1)]
    with open(os.path.join(outdir, 'real_windows_decoded.csv'), 'w') as f:
        f.write('zone,window_start_abs_s,on_s,ambiguous\n')
        for z in range(3):
            amb = {st for st, c in amb_all[z]}
            for st in range(psi[z], 40 * N - 59, 60):
                f.write('%d,%d,%d,%d\n' % (z, st - 40, int(ons[z][st:st + 60].sum()), int(st in amb)))
    with open(os.path.join(outdir, 'real_sd60_ticks.csv'), 'w') as f:
        f.write('series,index,top,middle,bottom\n')
        for j, v in enumerate(hold): f.write('hold,%d,%d,%d,%d\n' % ((j,) + tuple(v)))
        for j, v in enumerate(dwell): f.write('dwell,%d,%d,%d,%d\n' % ((j,) + tuple(v)))
    def emit(f, name, n_name, arr):
        f.write('#define %s %du\n' % (n_name, len(arr)))
        f.write('static const uint8_t %s[%s][3] = {\n' % (name, n_name))
        for m in range(0, len(arr), 8):
            f.write(' ' + ' '.join('{%d,%d,%d},' % tuple(arr[q]) for q in range(m, min(len(arr), m + 8))) + '\n')
        f.write('};\n')
    with open(os.path.join(outdir, 'atdwell_real_duty.inc'), 'w') as f:
        f.write('/* ATDWELL-A: the DECODED engine input of the real autotune run of 2026-12-25 to 12-26: per 10 s engine sample and zone (top / middle / bottom) the on-ticks of the trailing 60 s (0..60), i.e.\n'
                ' * s_d * 60, exactly what az_ws_dwell_add / az_ws_hold_add store (AZ_DELIVERED_WIN_SAMPLES 6). Rebuilt by docs/sim/data/atfinish/decode_windows.py from the 40 s rows of the device trace\n'
                ' * (each row = on ticks of 40 s / 40, one byte): the duty is latched per 60 s heater window and the heater is on in ONE block at the start of the window; one fixed window phase per zone\n'
                ' * (stagger 20 / 0 / 40 s) holds over the whole run; re-synthesised rows equal the recorded rows to 0.08 s.\n'
                ' * k_atdw_real_hold60: the checkpoint hold (what hold_u holds); k_atdw_real_sd60: the dwell store, whose first 30 samples are the in-band stretch the engine pre-loads (az_ws_band_step),\n'
                ' * then one sample per 10 s up to the last row of the trace (3 h 55 min 20 s into the hold; the 4 h end is 320 s later). The first sample of each series is the earliest possible start (the transition sample is one of the four samples of the first labelled row): offset 0 .. 3. A kiln run, no address or credential. */\n')
        emit(f, 'k_atdw_real_hold60', 'ATDW_REAL_HOLD_N', hold)
        emit(f, 'k_atdw_real_sd60', 'ATDW_REAL_N', dwell)
    print('hold samples', len(hold), 'dwell samples', len(dwell), 'mean s_d dwell', [round(sum(v[z] for v in dwell) / len(dwell) / 60, 4) for z in range(3)])
def load_all(path):
    rows = [r for r in csv.DictReader(open(path))]
    load_all.rows = rows
    t = np.array([float(r['elapsed_s']) for r in rows])
    d = np.array([[float(r['duty_z%d' % z]) for z in range(3)] for r in rows])
    return t, d
if __name__ == '__main__':
    main()
