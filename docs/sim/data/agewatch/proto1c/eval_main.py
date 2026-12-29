"""AGEWATCH 1c: tables for the study document. usage: python eval_main.py <section>  (sections: healthy age zone step new events persist)"""
import sys, os, numpy as np, ev1c, cur, rules
from collections import defaultdict
NREF = int(os.environ.get("AW1C_NREF", "3"))
def runs(pat, nref=NREF):
    out = []
    for t in (sum([ev1c.tags(p) for p in pat], []) if isinstance(pat, (list, tuple)) else ev1c.tags(pat)):
        r = ev1c.run(t, nref)
        if r: out.append(r)
    return out
def pct(x, q): return float(np.percentile(x, q)) if len(x) else float("nan")

def healthy():
    print("## healthy series (mains model on), reference = first %d valid firings of each zone" % NREF)
    groups = [("mix 4 firings", "H_*"), ("events (lid, stop, drop, bias)", ["EVdrop*", "EVlid*", "EVstop*", "EVbias*"]), ("tube 60 s", "TUBE_*"), ("long 8 firings", "HL_*")]
    for name, pat in groups:
        rs = runs(pat)
        C = []; D = []; worst3 = []; fa = defaultdict(int)
        for r in rs:
            cs = []
            fa_s = defaultdict(bool)
            for j, o in enumerate(r["outs"]):
                if o["C"] is None: continue
                if all(j > x[-1] for x in r["refidx"] if x): pass
                if any(j <= max(x) for x in r["refidx"] if x): continue
                C.append(o["C"]); cs.append(o["C"])
                D += [x for x in o["d"] if x is not None]
                st = rules.state(r["outs"], r["nz"], NREF, j)
                if st["weaker"]: fa_s["weaker"] = True
                if st["zone"] is not None: fa_s["zone"] = True
                if st["step"] is not None: fa_s["step"] = True
                if st["wiring"]: fa_s["wiring"] = True
                if st["improve"]: fa_s["improve"] = True
            if len(cs) >= 3: worst3.append(min(np.median(cs[i:i + 3]) for i in range(len(cs) - 2)))
            for k in fa_s: fa[k] += 1
        print("- %s: %d series, %d firings after the reference. kiln ratio per firing: sd %.3f, min %.3f, 1st pct %.3f, max %.3f; zone against the others: min %.3f max %.3f; "
              "lowest median of 3: %s; series with a text: %s" % (name, len(rs), len(C), np.std(C) if C else 0, min(C) if C else 0, pct(C, 1), max(C) if C else 0, min(D) if D else 0, max(D) if D else 0,
              "%.3f" % min(worst3) if worst3 else "-", dict(fa) or "none"))

def _truth(r, j):
    return ev1c.kiln_truth(r["outs"][j])
def age():
    print("## ageing in all zones (S15: three healthy firings, then 5, 10, 15 percent loss at firings 3, 4, 5, then 15 percent), reference = first %d firings" % NREF)
    rs = runs("S15_*")
    print("series %d" % len(rs))
    print("| firing | true loss (mean) | last: mean error / abs | median of 3: mean error / abs | median of 5: mean error / abs | shown 'weaker' (median of 3 <= %.2f) |" % rules.LOSS_THR)
    for j in range(3, 9):
        row = defaultdict(list); shown = 0; n = 0; tr = []
        for r in rs:
            if len(r["outs"]) <= j or r["outs"][j]["C"] is None: continue
            t = _truth(r, j)
            if t is None: continue
            n += 1; tr.append(1 - t)
            for rule in ("last", "med3", "med5"):
                f = ev1c.figure(r, j, rule)
                row[rule].append((f - t) * 100.0)   # + = loss under-stated
            if rules.state(r["outs"], r["nz"], NREF, j)["weaker"]: shown += 1
        if not n: continue
        c = lambda k: "%+.1f / %.1f" % (np.mean(row[k]), np.mean(np.abs(row[k])))
        print("| %d | %.0f %% | %s | %s | %s | %d of %d |" % (j, 100 * np.mean(tr), c("last"), c("med3"), c("med5"), shown, n))
    found = 0
    for r in rs:
        if any(rules.state(r["outs"], r["nz"], NREF, j)["weaker"] for j in range(3, min(8, len(r["outs"])))): found += 1
    print("15 percent found within five firings after the loss began (firings 3 to 7): %d of %d series (%.0f %%)" % (found, len(rs), 100.0 * found / max(1, len(rs))))
    fm = defaultdict(lambda: [0, 0])
    for r in rs:
        p = ev1c.plant_of(r["tag"]); fm[p][1] += 1
        if any(rules.state(r["outs"], r["nz"], NREF, j)["weaker"] for j in range(3, min(8, len(r["outs"])))): fm[p][0] += 1
    print("by plant: " + ", ".join("%s %d/%d" % (p, a, b) for p, (a, b) in sorted(fm.items())))
def zone():
    print("## one zone ageing alone (S15Z: 30 percent over two firings from firing 3)")
    rs = runs("S15Z_*"); ok = 0; n = 0; wrong = 0; nm = 0; rows = []
    for r in rs:
        z0 = int(r["tag"].split("_z")[-1])
        if r["nz"] == 1: continue
        n += 1; named = None
        for j in range(5, len(r["outs"])):
            st = rules.state(r["outs"], r["nz"], NREF, j)
            if st["zone"] is not None: named = st["zone"]; break
        rows.append((r["tag"], named))
        if named == z0: ok += 1
        elif named is None: nm += 1
        else: wrong += 1
    print("zone named correctly (by firing 8, 2 to 5 firings after the loss): %d of %d series, not named %d, wrong zone %d" % (ok, n, nm, wrong))
    print("unnamed/wrong: " + ", ".join("%s->%s" % x for x in rows if not x[0].endswith("_z%s" % x[1])))
def step():
    print("## one of several parallel elements fails in one zone (S50: zone keeps 75 or 50 percent from firing 4)")
    rs = runs("S50_*"); res = defaultdict(lambda: [0, 0, 0])
    for r in rs:
        fr = int(r["tag"].split("_f")[-1]); z0 = 2 if "_521_" in r["tag"] else (0 if r["nz"] == 1 else 1)
        if r["nz"] == 1: z0 = 0
        j = 4
        if len(r["outs"]) <= j: continue
        st = rules.state(r["outs"], r["nz"], NREF, j)
        o = r["outs"][j]
        key = "%d %%" % fr
        res[key][1] += 1
        if r["nz"] == 1:   # one zone: only the kiln figure (and the step against the zone's own previous firing)
            r0 = o["r"][0]
            if r0 is not None and r0 <= 0.88: res[key][0] += 1
            continue
        if st["step"] == z0: res[key][0] += 1
        if st["step"] is not None and st["step"] != z0: res[key][2] += 1
    for k, (a, b, w) in sorted(res.items()): print("- step to %s: shown after that firing and right zone: %d of %d, wrong zone %d" % (k, a, b, w))
def new():
    print("## new elements after weak ones (NEWOLD: elements 20 percent weak from firing 0, replaced before firing 6); NEW: aged 30 percent, replaced at 6")
    for pat in ("NEWOLD_*", "NEW_*"):
        rs = runs(pat)
        for j in (6, 7, 8):
            v = []; imp = 0; weak = 0; n = 0
            for r in rs:
                if len(r["outs"]) <= j or r["outs"][j]["C"] is None: continue
                st = rules.state(r["outs"], r["nz"], NREF, j); n += 1
                v.append(ev1c.figure(r, j, "med3")); imp += int(st["improve"]); weak += int(st["weaker"])
            if n: print("- %s firing %d: median-of-3 ratio mean %.3f (min %.3f max %.3f); text 'stronger than when measured' %d of %d; 'weaker' %d" % (pat, j, np.mean(v), min(v), max(v), imp, n, weak))

def persist():
    print("## a persistent supply change replayed on the recorded currents (current x f from firing 3 on), rule: median of the last 3 ratios <= %.2f" % rules.LOSS_THR)
    for f in (0.95, 0.97, 1.0, 1.03):
        sc = (lambda k, f=f: f if k >= 3 else 1.0)
        fa = 0; n = 0; det = 0; nd = 0; imp = 0
        for pat in ("HL_*",):
            for t in ev1c.tags(pat):
                r = ev1c.run(t, NREF, sc)
                if not r: continue
                n += 1
                if any(rules.state(r["outs"], r["nz"], NREF, j)["weaker"] for j in range(3, len(r["outs"]))): fa += 1
                if any(rules.state(r["outs"], r["nz"], NREF, j)["improve"] for j in range(3, len(r["outs"]))): imp += 1
        for t in ev1c.tags("S15_*"):
            r = ev1c.run(t, NREF, sc)
            if not r: continue
            nd += 1
            if any(rules.state(r["outs"], r["nz"], NREF, j)["weaker"] for j in range(3, min(8, len(r["outs"])))): det += 1
        print("- supply x%.2f: healthy series with 'weaker' %d of %d, with 'stronger' %d; 15 percent ageing found within five firings %d of %d" % (f, fa, n, imp, det, nd))

def nosensor():
    """the temperature-only figure of phase 1 (agewatch.Watch, 'cons') on the same series with the mains model on: from what true loss a text 'weaker than when new' is honest"""
    import evalmeas as E, fullmeas as F
    thr_list = (0.92, 0.90, 0.88, 0.85, 0.80)
    bins = [(-1, 0.03), (0.03, 0.10), (0.10, 0.15), (0.15, 0.20), (0.20, 0.25), (0.25, 0.30), (0.30, 0.45)]
    hit = defaultdict(lambda: [0] * len(thr_list)); cnt = defaultdict(int); hs = [0] * len(thr_list); hn = 0; hf = [0] * len(thr_list); hnf = 0
    pats = ["H_*", "EV*", "NOCT_*", "TUBE_*", "A30_8_*", "A15_3_*", "AR*", "S15_*", "S15Z_*", "NEWOLD_*"]
    for pat in pats:
        healthy = pat in ("H_*", "EV*", "NOCT_*", "TUBE_*")
        for t in F.tags(pat):
            try: rows = E.series(t)
            except Exception: continue
            if len(rows) < 3: continue
            outs, w = E.run_watch(rows, "cons"); sf = [False] * len(thr_list)
            for o in outs:
                if w.xref is None or o["p"] is None: continue
                ke = F.kiln_err(o)
                if ke is None: continue
                p, tr = ke[0], ke[1]; loss = 1.0 - tr
                if healthy:
                    hnf += 1
                    for i, th in enumerate(thr_list):
                        if p <= th: hf[i] += 1; sf[i] = True
                    continue
                b = next(i for i, (lo, hi) in enumerate(bins) if lo <= loss < hi) if loss < 0.45 else len(bins) - 1
                cnt[b] += 1
                for i, th in enumerate(thr_list):
                    if p <= th: hit[b][i] += 1
            if healthy:
                hn += 1
                for i in range(len(thr_list)):
                    if sf[i]: hs[i] += 1
    print("## no sensors: the temperature figure (kiln, 'better of the last two') against the true loss, mains model on")
    print("| figure at or below | " + " | ".join("%.2f" % th for th in thr_list) + " |"); print("|---|" + "---|" * len(thr_list))
    print("| healthy firings with the text (of %d) | " % hnf + " | ".join(str(x) for x in hf) + " |")
    print("| healthy series with the text (of %d) | " % hn + " | ".join(str(x) for x in hs) + " |")
    for b, (lo, hi) in enumerate(bins):
        if cnt[b]: print("| true loss %d to %d %% (%d firings) | " % (max(0, lo) * 100, hi * 100, cnt[b]) + " | ".join("%.0f %%" % (100.0 * x / cnt[b]) for x in hit[b]) + " |")

def events():
    print("## events inside a series (event before firing 4 of 8; reference = firings 0 to 2)")
    for t in ev1c.tags("EVS_*"):
        r = ev1c.run(t, NREF)
        if not r: continue
        line = []
        for j in range(len(r["outs"])):
            o = r["outs"][j]; st = rules.state(r["outs"], r["nz"], NREF, j)
            fl = [n for n in ("step", "wiring", "zone", "weaker", "improve") if st[n] not in (None, False)]
            line.append("%d:%s%s" % (j, "ref" if any(j in x for x in r["refidx"]) else ("%.3f" % o["C"] if o["C"] else "-"), "[" + ",".join("%s%s" % (n, st[n] if n in ("step", "zone") else "") for n in fl) + "]" if fl else ""))
        refs = [x for x in r["refidx"]]
        print("- %s: records started at firings %s; %s" % (t, refs, " ".join(line)))
        if "swap" in t or "rewire" in t:   # the user presses 'measure again' for the flagged zones after the flagged firing: a new record starts, no more flags
            import cur as C
            rows = C.load_series(t); w = C.Watch(r["nz"]); outs = []
            for j, row in enumerate(rows):
                if j == 5:
                    for z in range(r["nz"]): w.rec[z] = C.Record()
                outs.append(w.add(row))
            print("  after 'measure again' before firing 5: new references at firings %s, flags afterwards: %s" % ([list(x.refk) for x in w.rec], [n for j in range(5, len(outs)) for n in ("step",) if rules.state(outs, r["nz"], NREF, j)["step"] is not None] or "none"))

def wiring():
    """sensor wiring swapped between zones 0 and 1 with a strong gain difference (replay: zone 0 x1.25, zone 1 x0.80 from firing 4) on the healthy event series"""
    print("## replay: two current sensors swapped (zone 0 x1.25, zone 1 x0.80 from firing 4)")
    for t in ev1c.tags("EVS_quiet_*"):
        r = ev1c.run(t, NREF, lambda k: [1.25, 0.80, 1.0] if k >= 4 else [1.0, 1.0, 1.0])
        print("- %s: %s" % (t, " ".join("%d:%s" % (j, [n for n in ("step", "wiring", "zone", "weaker") if (lambda s: s[n] not in (None, False))(rules.state(r["outs"], r["nz"], NREF, j))]) for j in range(3, len(r["outs"])))))

def figsd():
    print("## spread of the kiln figure on healthy long series (HL, 8 firings, reference firings 0 to 2), by rule")
    rs = runs("HL_*")
    for rule in ("last", "med3", "med5"):
        v = []
        for r in rs:
            for j in range(5, len(r["outs"])):
                f = ev1c.figure(r, j, rule)
                if f is not None: v.append(f)
        print("- %s: n %d, mean %.3f, sd %.3f, min %.3f, max %.3f (a single firing's mains: -5 to +3 percent is a current of 0.95 to 1.03)" % (rule, len(v), np.mean(v), np.std(v), min(v), max(v)))

def wide():
    """stress: between firings the supply is drawn again, uniform 0.95 to 1.03 on top of the model's own spread (replay on the recorded currents)"""
    import random
    print("## stress: an extra independent supply factor per firing, uniform 0.95 to 1.03 (current), rule median of 3 <= %.2f" % rules.LOSS_THR)
    fa = 0; n = 0; mn = 9.0; det = 0; nd = 0; errs = []
    for rep in range(5):
        for t in ev1c.tags("HL_*"):
            rnd = random.Random(hash((t, rep)) & 0xffff); fac = [0.95 + 0.08 * rnd.random() for _ in range(12)]
            r = ev1c.run(t, NREF, lambda k: fac[k])
            if not r: continue
            n += 1
            if any(rules.state(r["outs"], r["nz"], NREF, j)["weaker"] for j in range(3, len(r["outs"]))): fa += 1
            for j in range(3, len(r["outs"])):
                f = ev1c.figure(r, j, "med3")
                if f: mn = min(mn, f)
        for t in ev1c.tags("S15_*"):
            rnd = random.Random(hash((t, rep)) & 0xffff); fac = [0.95 + 0.08 * rnd.random() for _ in range(12)]
            r = ev1c.run(t, NREF, lambda k: fac[k])
            if not r: continue
            nd += 1
            if any(rules.state(r["outs"], r["nz"], NREF, j)["weaker"] for j in range(3, min(8, len(r["outs"])))): det += 1
            j = 7
            if len(r["outs"]) > j and r["outs"][j]["C"] is not None: errs.append((ev1c.figure(r, j, "med3") - ev1c.kiln_truth(r["outs"][j])) * 100)
    print("- healthy long series with 'weaker': %d of %d (lowest median of 3: %.3f); 15 percent ageing found within five firings: %d of %d; error of the median of 3 at firing 7: mean %+.1f, mean abs %.1f points" % (fa, n, mn, det, nd, np.mean(errs), np.mean(np.abs(errs))))
if __name__ == "__main__":
    for s in sys.argv[1:]: globals()[s]()
