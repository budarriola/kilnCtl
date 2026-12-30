"""AGEWATCH phase 1c: estimator from the current while the relay is on (what the firmware task would port).
Per zone and firing: the median on-current in temperature bands. Reference = the same zone's own first N_REF valid firings (per band median). Never against a stored normal current.
Per firing: r[z] = median over the bands both have of band / reference band.  C = median of r over the zones with a record (the part common to all zones: mains, or ageing).
d[z] = r[z] / C (one zone against the others). Slow ageing against supply: the kiln figure is a median over the last firings (see FIG_N)."""
import os, sys, warnings, numpy as np
warnings.filterwarnings('ignore')
sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "proto"))
import aw
ROOT = os.environ.get("AW1C_ROOT", r"C:\wt\agewatch1c_s")
OUT = os.path.join(ROOT, "out"); TR = os.path.join(ROOT, "tr")
EDGES = [150, 350, 550, 750, 950, 1150, 1350]; NB = len(EDGES) - 1
MIN_N = 8          # on-periods in a band
N_REF = 3          # first valid firings of a zone make its reference

def load_series(tag, scale=None):
    """list of firings: dict(k, flags, ct[z] = (T array, amps array) or None, truth[z], v)"""
    fs = aw.load_fires(os.path.join(OUT, tag + ".txt")); rows = []
    for f in fs:
        p = os.path.join(TR, f"{tag}_s{f['series']}_f{f['k']}_ct.csv")
        if not os.path.exists(p): continue
        a = np.genfromtxt(p, delimiter=",", skip_header=1)
        if os.environ.get("AW1C_NOISE") and a.size: a = a.reshape(-1, 6).copy(); a[:, 2] = np.maximum(0.0, a[:, 2] + np.random.default_rng(f["series"] * 100 + f["k"]).normal(0.0, float(os.environ["AW1C_NOISE"]), len(a)))   # stress: extra sensor noise (A rms) on the recorded samples
        if scale is not None and a.size: a = a.reshape(-1, 6).copy(); sc = scale(f["k"]); a[:, 2] *= (np.array(sc)[a[:, 1].astype(int)] if np.ndim(sc) else sc)   # replay: a persistent supply change from firing k on (current follows the voltage linearly)
        nz = len(f["cone"]); ct = []
        a = a.reshape(-1, 6) if a.size else np.zeros((0, 6))
        for z in range(nz):
            m = a[:, 1] == z
            ct.append((a[m, 3], a[m, 2]) if m.any() else None)
        tru = [(1 - f["loss"]) if (f["lossz"] < 0 or f["lossz"] == z) else 1.0 for z in range(nz)]
        rows.append(dict(k=f["k"], f=f, nz=nz, ct=ct, truth=tru, v=float(a[:, 4].mean()) if len(a) else 1.0,
                         bad=bool(f["fault"] or f["trips"] > 0)))
    return rows

def band_medians(c):
    """c = (T, amps) -> array of NB medians (nan where fewer than MIN_N)"""
    out = np.full(NB, np.nan)
    if c is None: return out
    T, a = c
    for b in range(NB):
        m = (T >= EDGES[b]) & (T < EDGES[b + 1])
        if m.sum() >= MIN_N: out[b] = float(np.median(a[m]))
    return out

class Record:
    """one zone's own record"""
    def __init__(s): s.cand = []; s.ref = None; s.refk = []
    def add_ref(s, bm):
        s.cand.append(bm)
        if len(s.cand) >= N_REF:
            with np.errstate(all='ignore'): s.ref = np.nanmedian(np.stack(s.cand), 0)
    def ratio(s, bm):
        if s.ref is None: return None
        ok = np.isfinite(bm) & np.isfinite(s.ref)
        if ok.sum() < 2: return None
        return float(np.median(bm[ok] / s.ref[ok]))

class Watch:
    def __init__(s, nz): s.nz = nz; s.rec = [Record() for _ in range(nz)]; s.hist = []; s.k = 0
    def add(s, row):
        """row from load_series. returns dict(r, C, d) for this firing (None where no figure)"""
        r = [None] * s.nz
        usable = not row["bad"]
        for z in range(s.nz):
            bm = band_medians(row["ct"][z]) if usable else np.full(NB, np.nan)
            if not np.isfinite(bm).any(): continue
            rc = s.rec[z]
            if rc.ref is None: rc.add_ref(bm); rc.refk.append(len(s.hist))
            else: r[z] = rc.ratio(bm)
        have = [x for x in r if x is not None]
        out = dict(k=row["k"], r=r, C=None, d=[None] * s.nz, ref=any(rc.ref is None for rc in s.rec if rc.cand))
        if have:
            C = float(np.median(have)); out["C"] = C
            if len(have) >= 3:
                out["d"] = [None if x is None else x / C for x in r]
        s.hist.append(out)
        return out
