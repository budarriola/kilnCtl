"""Relay reconstruction from the run log (written in round 3, unchanged since). Delivered heater state per 1 s from the logged duty and the sampled relay state."""
import math
import numpy as np

WINDOW_S = 60.0   # heater_window_ms 60000 (snapshot_start.json)
MIN_ON_S = 10.0   # max(heater_min_on_ms 10000, HEATER_MIN_ON_MS_FLOOR 10000): firmware/KilnFW/App/drivers/control/heater_output.h:49
MIN_OFF_S = 0.1   # heater_min_off_ms 100


def window_on_rule(duty):
    """heater_output.c:98-103 (heater_output_duty_ex): on_ms = (uint32)(duty x window_ms); below min_on it is rendered OFF (not rounded up, not carried over);
    window - on below min_off is rendered full ON. The running min-on hold (heater_output.c:121-131) cannot trigger once every on-time is at least the floor."""
    if not (duty > 0.0):
        return 0.0
    on = math.floor(min(duty, 1.0) * WINDOW_S * 1000.0) / 1000.0
    if on < MIN_ON_S:
        return 0.0
    if WINDOW_S - on < MIN_OFF_S:
        return WINDOW_S
    return on


def reconstruct_relay(t, duty, relay, running, t_end, chunk=1200.0):
    """Delivered heater state per 1 s from the logged duty and the logged relay_on samples (polls about 10.6 s apart).
    1. Window phase: per 20 min chunk, the phase (1 s steps) whose duty-derived windows reproduce most relay samples.
    2. Per window: the on-time of the rule above; where it contradicts the samples inside the window, the on-time (0, or MIN_ON_S..WINDOW_S in 0.5 s steps) with the
       fewest mismatches wins (ties: closest to the rule). Returns (on fraction per 1 s second index, share of samples matched, share matched by the rule alone)."""
    n = int(t_end) + 2
    on_sec = np.zeros(n)
    idx = np.where(running & np.isfinite(duty))[0]
    if len(idx) == 0:
        return on_sec, 1.0, 1.0
    tt, dd, rr = t[idx], duty[idx], relay[idx]
    matched = matched_rule = total = 0
    for c0 in np.arange(tt[0], tt[-1] + 1.0, chunk):
        m = (tt >= c0) & (tt < c0 + chunk)
        if m.sum() < 5:
            continue
        tc, dc, rc = tt[m], dd[m], rr[m]
        # duty at the window start: the last poll at or before it
        best = None
        for ph in range(0, int(WINDOW_S)):
            k = np.floor((tc - ph) / WINDOW_S)
            starts = k * WINDOW_S + ph
            j = np.searchsorted(tc, starts, side="right") - 1
            d_at = np.where(j >= 0, dc[np.clip(j, 0, None)], 0.0)
            on_t = np.array([window_on_rule(x) for x in d_at])
            pred = (tc - starts) < on_t
            score = int((pred == rc).sum())
            if best is None or score > best[0]:
                best = (score, ph)
        ph = best[1]
        # each chunk paints only [c0, c1): windows of two chunks never overlap (round 5 fix: they used to, 594 s had on-fraction ~2)
        c1 = c0 + chunk if c0 + chunk <= tt[-1] else float('inf')
        w0 = math.floor((c0 - ph) / WINDOW_S)
        w1 = math.floor((min(c1, tt[-1]) - ph) / WINDOW_S)
        for w in range(int(w0), int(w1) + 1):
            s0 = w * WINDOW_S + ph
            j = np.searchsorted(tc, s0, side="right") - 1
            if j >= 0:
                d0 = dc[j]
            else:   # window starts before the chunk's first poll: the last poll before it, from the whole log
                jg = np.searchsorted(tt, s0, side="right") - 1
                d0 = dd[jg] if jg >= 0 else 0.0
            rule = window_on_rule(d0)
            sm = (tc >= s0) & (tc < s0 + WINDOW_S)
            tau, st = tc[sm] - s0, rc[sm]
            def mism(on):
                return int(((tau < on) != st).sum())
            on = rule
            total += len(tau)
            matched_rule += len(tau) - mism(rule)
            if len(tau) and mism(rule) > 0:
                cands = [0.0] + list(np.arange(MIN_ON_S, WINDOW_S + 0.01, 0.5))
                on = min(cands, key=lambda x: (mism(x), abs(x - rule)))
            matched += len(tau) - mism(on)
            a, b = max(s0, c0, 0.0), min(s0 + on, c1, n - 1.0)
            # paint the on interval [s0, s0+on) on the 1 s grid (fractional edge seconds)
            x = a
            while x < b:
                sec = int(math.floor(x))
                if sec >= n:
                    break
                on_sec[sec] += min(b, sec + 1.0) - x
                x = sec + 1.0
    assert on_sec.max() <= 1.0 + 1e-9, 'relay reconstruction: on-fraction above 1 (a window painted twice)'
    return on_sec, (matched / total if total else 1.0), (matched_rule / total if total else 1.0)
