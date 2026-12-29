"""AGEWATCH 1c: the rules that turn the per-firing ratios of cur.Watch into texts. All thresholds in one place (the study table gives the numbers behind them)."""
import numpy as np
NEED_POST = 3        # firings after the reference before a kiln figure is shown (before: "measuring")
LOSS_THR = 0.92      # median of the last 3 kiln ratios at or below this: "weaker than when new"
FIG_N = 5            # the shown number is the median of the last 5 (or fewer) kiln ratios, rounded to 5 points
ZONE_THR = 0.90      # a zone against the others (median of its last 2 firings) at or below this: "this zone is weaker than the others"
STEP_THR = 0.85      # one firing: a zone against the others at or below this (and against its own previous firing): "current dropped"
SWAP_TOL = 0.06      # two zones move in opposite directions with a product within this of 1: wiring changed, not a fault
IMPROVE_THR = 1.08   # median of the last 3 kiln ratios at or above this: "stronger than when measured"
def state(outs, nz, nref_firings, upto):
    """what the dashboard would say after firing index `upto`. outs = list of cur.Watch.add() results. returns dict"""
    po = [o for o in outs[:upto + 1] if o["C"] is not None]
    st = dict(n_post=len(po), fig=None, weaker=False, improve=False, zone=None, step=None, wiring=False, shown=None)
    if len(po) >= 1:
        o = outs[upto]
        d = o["d"]
        # single firing step in one zone
        if any(x is not None for x in d):
            lows = [(x, z) for z, x in enumerate(d) if x is not None and x <= STEP_THR]
            highs = [(x, z) for z, x in enumerate(d) if x is not None and x >= 1.0 / STEP_THR]
            if lows and highs and abs(lows[0][0] * highs[0][0] - 1.0) <= SWAP_TOL * 2: st["wiring"] = True
            elif lows: st["step"] = min(lows)[1]
    if len(po) >= NEED_POST:
        cs = [o["C"] for o in po]
        m3 = float(np.median(cs[-3:])); m5 = float(np.median(cs[-FIG_N:]))
        st["fig"] = m5
        st["weaker"] = m3 <= LOSS_THR
        st["improve"] = m3 >= IMPROVE_THR
        # one zone against the others, median of its last 2 firings
        dz = []
        for z in range(nz):
            xs = [o["d"][z] for o in po[-2:] if o["d"][z] is not None]
            dz.append(float(np.median(xs)) if len(xs) == 2 else None)
        low = [(x, z) for z, x in enumerate(dz) if x is not None and x <= ZONE_THR]
        if low: st["zone"] = min(low)[1]
        st["dz"] = dz
    return st
