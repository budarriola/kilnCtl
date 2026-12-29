"""AGEWATCH 1c evaluation helpers: per series the per-firing figures from cur.Watch against the true power."""
import os, glob, numpy as np, cur
def tags(pat): return sorted(os.path.basename(p)[:-5] for p in glob.glob(os.path.join(cur.OUT, pat + ".done")))
def plant_of(t):
    for p in ["large", "ok2", "ok5", "oz22", "oz44", "small"]:
        if t.endswith("_" + p) or ("_" + p + "_") in t: return p
    return "?"
def run(tag, nref=3, scale=None):
    cur.N_REF = nref
    rows = cur.load_series(tag, scale)
    if len(rows) < 2: return None
    nz = rows[0]["nz"]; w = cur.Watch(nz); outs = []
    for r in rows: outs.append(w.add(r))
    # firings that made the reference of each zone
    nref_idx = [list(w.rec[z].refk) for z in range(nz)]
    reft = [np.mean([rows[i]["truth"][z] for i in nref_idx[z]]) if nref_idx[z] else None for z in range(nz)]
    for i, o in enumerate(outs):
        o["truth_rel"] = [None if reft[z] is None else rows[i]["truth"][z] / reft[z] for z in range(nz)]
        o["v"] = rows[i]["v"]
    return dict(tag=tag, rows=rows, outs=outs, nz=nz, refidx=nref_idx)
def post(res):
    """outs after the reference of every zone that has one (list of (post index 1.., out))"""
    last_ref = max([max(ix) for ix in res["refidx"] if ix] or [-1])
    return [(j + 1, o) for j, o in enumerate(res["outs"][last_ref + 1:]) if o["C"] is not None]
def kiln_truth(o):
    v = [t for t, r in zip(o["truth_rel"], o["r"]) if r is not None and t is not None]
    return float(np.mean(v)) if v else None
def figure(res, upto, rule):
    """kiln current figure after firing index upto (inclusive) by rule: last, med3, med5, best23 (higher of med3 and the last two's median)"""
    cs = [o["C"] for o in res["outs"][:upto + 1] if o["C"] is not None]
    if not cs: return None
    if rule == "last": return cs[-1]
    if rule == "med3": return float(np.median(cs[-3:]))
    if rule == "med5": return float(np.median(cs[-5:]))
    if rule == "med4": return float(np.median(cs[-4:]))
    if rule == "best23": return max(float(np.median(cs[-3:])), float(np.median(cs[-2:])))
    raise ValueError(rule)
