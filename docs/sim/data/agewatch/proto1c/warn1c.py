"""AGEWATCH 1c item 5: warning before a start. The learned duty near the top temperature of earlier firings of the same or a lower cone (they reached the temperature of this
program), moved to the present power with the zone's current ratios. usage: python warn1c.py"""
import os, sys, json, numpy as np, ev1c, cur
sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "proto"))
import aw, evalmeas as E, fullmeas as F, agewatch
U_AV = 0.90         # duty the kiln can sustain with the supply 5 percent low (power minus 10 percent) and a margin
CONE_C = 25.0       # one cone in degrees C (cone 04 to 10 spans about 225 C over 9 steps)
def windows(tag, f, nz):
    """per zone valid 5 minute windows: (T, u) of the firing"""
    p = os.path.join(E.TR, f"{tag}_s{f['series']}_f{f['k']}.csv")
    d = aw.load_trace(p); rows = aw.zone_windows(d, nz)
    rt = np.array([r["rt"] for r in rows]); rtp = rt.copy(); rtp[1:] |= rt[:-1]; rtp[2:] |= rt[:-2]
    jump = np.array([r["jump"] for r in rows]); st = np.array([r["state"] for r in rows])
    ok = (jump < aw.JUMP) & (st == 1) & (~rtp)
    out = []
    for z in range(nz):
        T = np.array([r["T"][z] for r in rows])[ok]; u = np.array([r["u"][z] for r in rows])[ok]
        out.append((T, u))
    return out, float(np.max(d["sp"])), bool(rt.any())
def duty_near(T, u, Tp, half=25.0):
    m = (T >= Tp - half) & (T <= Tp + 5.0)
    if m.sum() < 2: return None, None
    sl = None
    mm = (T >= Tp - 100.0) & (T <= Tp + 5.0)
    if mm.sum() >= 5 and np.ptp(T[mm]) > 40: sl = float(np.polyfit(T[mm], u[mm], 1)[0])
    return float(np.mean(u[m])), sl
def predict(hist, w, Tp, nz):
    """per zone: the most recent valid earlier firing in which THIS ZONE reached Tp (its own reading) gives the duty near Tp; moved to the present power by the zone's ratios.
    A zone no earlier firing took to Tp ("hotter than recorded"): no duty prediction; flagged 'hot' when its latest firing ended at full power (it had no reserve then).
    returns (shortfall C or None, dict(up, rho, uh, hot))"""
    best = 0.0; got = False; up = 0.0; rho = 1.0; uh = 0.0; hot = False; slp = 0.0008
    for z in range(nz):
        if w[z] is None: continue
        c = [h for h in hist if h["valid"] and h["rz"][z] is not None and len(h["win"][z][0]) and h["win"][z][0].max() >= Tp - 5.0]
        if not c:
            lv = [h for h in hist if h["valid"] and len(h["win"][z][0]) >= 3]
            if lv:
                T, u = lv[-1]["win"][z]; o = np.argsort(T)[-3:]
                if float(np.mean(u[o])) >= 0.97 and w[z] <= 1.0: hot = True
            continue
        h = c[-1]; u, sl = duty_near(*h["win"][z], Tp)
        if u is None: continue
        got = True
        pred = u * h["rz"][z] / w[z]
        if pred > up: up, rho, uh, slp = pred, h["rz"][z] / w[z], u, max(sl if sl is not None else 0.0, 0.0008)
        if pred >= U_AV:
            slope = max(sl if sl is not None else 0.0, 0.0008)
            best = max(best, (pred - U_AV) / slope)
    return (best if got else None), dict(up=up, rho=rho, uh=uh, hot=hot, slp=slp)
def main():
    pats = ["A30_8_*", "A15_3_*", "AR*", "NEW_*", "Z30_*", "H_*", "EV*", "TUBE_*", "NOCT_*", "S15_*", "S15Z_*", "S50_*", "NEWOLD_*"]
    res = []
    for pat in pats:
        for t in F.tags(pat):
            try: rows = E.series(t); crow = cur.load_series(t)
            except Exception: continue
            if len(rows) < 4 or len(crow) != len(rows): continue
            nz = rows[0]["nz"]; cur.N_REF = 3
            w = cur.Watch(nz); wt = agewatch.Watch(nz); hist = []
            for k, (r, cr) in enumerate(zip(rows, crow)):
                f = r["f"]
                try: win, peak, rtl = windows(t, f, nz)
                except Exception: win = None
                short = (min(f["cone"]) <= -0.35) or (not f["fin"] and not f["stop"])
                old = None
                if k >= 3 and wt.xref is not None and wt.post() and win is not None:
                    import warnlib as W
                    old = {m: W.predict_short(wt, peak, m) for m in ("last",)}["last"]
                hist_ok = [h for h in hist]
                zr = [None] * nz
                # recent zone ratios: median of the last 3 firings (reference firings count as 1.0)
                zl = []
                for z in range(nz):
                    xs = [h["rz"][z] for h in hist[-3:] if h["rz"][z] is not None]
                    zl.append(float(np.median(xs)) if xs and len(w.rec[z].refk) >= cur.N_REF else None)
                new, why = (None, {}) if (win is None or not hist) else predict(hist, zl, peak, nz)
                res.append(dict(tag=t, k=k, short=bool(short), old=old, new=new, why=why, up=(why or {}).get("up") if isinstance(why, dict) else None, rho=(why or {}).get("rho") if isinstance(why, dict) else None, hot=(why or {}).get("hot") if isinstance(why, dict) else None, slp=(why or {}).get("slp") if isinstance(why, dict) else None, shortc=-min(f["cone"]) * CONE_C, lid=r["f"]["lid"], stop=f["stop"], fin=f["fin"]))
                o = w.add(cr); wt.add(r["zd"], r["flags"])
                zr = [(1.0 if (o["r"][z] is None and cr["ct"][z] is not None) else o["r"][z]) for z in range(nz)]
                if win is not None: hist.append(dict(peak=peak, win=win, rz=zr, valid=bool(not cr["bad"] and not f["stop"] and f["fin"] and not rtl)))
    json.dump(res, open(os.path.join(os.environ.get("AW1C_DATA", "."), "warn1c_cases.json"), "w"))
    return res
def table(res, key, thr, subset=None):
    g = (lambda x: x[key] or 0.0)
    rr = [x for x in res if (subset is None or subset(x))]
    tp = sum(1 for x in rr if g(x) > thr and x["short"]); fp = sum(1 for x in rr if g(x) > thr and not x["short"])
    fn = sum(1 for x in rr if g(x) <= thr and x["short"]); tn = sum(1 for x in rr if g(x) <= thr and not x["short"])
    return tp, fp, fn, tn
if __name__ == "__main__":
    res = main(); print(len(res))
    base = lambda x: x["old"] is not None   # the same firings as phase 1 (reference and a post firing of the temperature method)
    for name, key, sub in (("phase 1 rule (last firing, temperature), the same firings", "old", base), ("current rule on the same firings", "new", base), ("current rule on every firing from the 4th", "new", lambda x: x["k"] >= 3)):
        for thr in (0.0, 30.0):
            print(name, "warn if shortfall >%g C:" % thr, "hits %d false alarms %d misses %d quiet-and-fine %d" % table(res, key, thr, sub), "(n=%d)" % sum(1 for x in res if sub(x)))
