#!/usr/bin/env python3
"""Summaries from run5.py CSVs. usage: summ.py spread C0.csv   |  summ.py cmp RESDIR CAND [BASE=C0]"""
import csv, sys, statistics as st
def f(x):
    try: return float(x)
    except: return None
def load(p): return list(csv.DictReader(open(p)))
def coneerr(r, n):
    v = [abs(f(r.get(n + z))) for z in ("_bot", "_mid", "_top") if f(r.get(n + z)) is not None]
    return v
def stats(vs):
    vs = [v for v in vs if v is not None]
    if not vs: return "n/a"
    return "%.2f +/-%.2f [%.2f..%.2f]" % (st.mean(vs), st.pstdev(vs), min(vs), max(vs))
def acc(r): return "4" not in (r.get("kind0", "") + r.get("kind1", "") + r.get("kind2", "")) and r.get("K0", "nan") != "nan"
if sys.argv[1] == "spread":
    R = load(sys.argv[2])
    for lvl in ("default", "cone6"):
        for br in ("nom", "low", "high", "asrun", "onez"):
            rs = [r for r in R if r["level"] == lvl and r["bracket"] == br]
            if not rs: continue
            a = [r for r in rs if acc(r)]
            print(f"{lvl:8} {br:6} n={len(rs)} accepted={len(a)}  hours {stats([f(r['end_h']) for r in rs])}  dwell_min {stats([f(r['dwell_min']) for r in rs])}")
            if a:
                for z, nm in enumerate(("bot", "mid", "top")[:1 if br == "onez" else 3]):
                    print(f"           zone {nm}: K {stats([f(r['K%d' % z]) for r in a])}  Kp {stats([f(r['Kp%d' % z]) for r in a])}  Ti {stats([f(r['Ti%d' % z]) for r in a])}  tau {stats([f(r['tau%d' % z]) for r in a])}  L {stats([f(r['L%d' % z]) for r in a])}")
                for n in ("c04", "c6", "c10"):
                    print(f"           cone {n}: max|err| over zones {stats([max(coneerr(r, n)) if coneerr(r, n) else None for r in a])}  per-zone mean signed bot/mid/top " + "/".join("%+.2f" % st.mean([f(r[n + '_' + z]) for r in a if f(r.get(n + '_' + z)) is not None] or [float('nan')]) for z in ("bot", "mid", "top")) + f"  trips {sum(int(r.get(n + '_trips') or 0) for r in a)}")
if sys.argv[1] == "cmp":
    # cmp RESDIR CAND [BASE]  : paired rows (plant, level, seed) against the base; per plant+level means over seeds
    d, cand = sys.argv[2], sys.argv[3]; base = sys.argv[4] if len(sys.argv) > 4 else "C0"
    B = {(r["bracket"], r["level"], r["seed"]): r for r in load(f"{d}/{base}.csv")}
    C = load(f"{d}/{cand}.csv")
    for lvl in ("default", "cone6"):
        for br in ("nom", "low", "high", "asrun", "onez"):
            rows = [(r, B.get((r["bracket"], r["level"], r["seed"]))) for r in C if r["level"] == lvl and r["bracket"] == br]
            rows = [(r, b) for r, b in rows if b]
            if not rows: continue
            dh = [f(r["end_h"]) - f(b["end_h"]) for r, b in rows]
            newref = sum(1 for r, b in rows if acc(b) and not acc(r)); newacc = sum(1 for r, b in rows if acc(r) and not acc(b))
            longer = sum(1 for x in dh if x > 0.005)
            ddw = [f(r["dwell_min"]) - f(b["dwell_min"]) for r, b in rows]
            out = f"{lvl:8} {br:6} n={len(rows)} dhours mean {st.mean(dh):+.2f} (min {min(dh):+.2f} max {max(dh):+.2f}) longer-runs {longer}  ddwell_min mean {st.mean(ddw):+.0f}  new-refusals {newref} new-accepts {newacc}"
            bothacc = [(r, b) for r, b in rows if acc(r) and acc(b)]
            if bothacc:
                dK = []
                for z in range(3):
                    v = [100 * (f(r["K%d" % z]) / f(b["K%d" % z]) - 1) for r, b in bothacc if f(r.get("K%d" % z)) and f(b.get("K%d" % z))]
                    dK.append("%+.1f" % st.mean(v) if v else "na")
                dc = []
                for n in ("c04", "c6", "c10"):
                    v = []
                    for r, b in bothacc:
                        for z in ("bot", "mid", "top"):
                            a, bb = f(r.get(n + "_" + z)), f(b.get(n + "_" + z))
                            if a is not None and bb is not None: v.append((a - bb))
                    dc.append("%+.2f(|max| %.2f)" % (st.mean(v), max(abs(x) for x in v)) if v else "na")
                trips = sum(int(r.get(n + "_trips") or 0) for r, b in bothacc for n in ("c04", "c6", "c10")) - sum(int(b.get(n + "_trips") or 0) for r, b in bothacc for n in ("c04", "c6", "c10"))
                out += f"\n           dK% bot/mid/top {'/'.join(dK)}  dcone(mean signed change, all zones) c04 {dc[0]} c6 {dc[1]} c10 {dc[2]}  firing trips change {trips:+d}"
            print(out)
if sys.argv[1] == "verdict":
    # verdict RESDIR CAND[,CAND..] [BASE] [TAGsuffix]: per plant+level, paired by seed. Noise band = max(population sd of the base's mean-|cone error| over seeds, 0.05).
    d = sys.argv[2]; cands = sys.argv[3].split(","); base = sys.argv[4] if len(sys.argv) > 4 else "C0"; tag = sys.argv[5] if len(sys.argv) > 5 else ""
    Bl = load(f"{d}/{base}{tag}.csv")
    def mabs(r, n):
        v = coneerr(r, n); return sum(v) / len(v) if v else None
    print("cand plant level | hours saved mean(min..max) | longer | new-ref | new-acc | acc base->cand | cone04 d(band) | cone6 d(band) | cone10 d(band) | trips base->cand | worse?")
    for cand in cands:
        C = load(f"{d}/{cand}{tag}.csv")
        for br in ("nom", "low", "high", "asrun", "onez"):
            for lvl in ("default", "cone6"):
                bs = {r["seed"]: r for r in Bl if r["bracket"] == br and r["level"] == lvl}; cs = {r["seed"]: r for r in C if r["bracket"] == br and r["level"] == lvl}
                seeds = [s for s in cs if s in bs]
                if not seeds: continue
                dh = [f(cs[s]["end_h"]) - f(bs[s]["end_h"]) for s in seeds]
                newref = sum(1 for s in seeds if acc(bs[s]) and not acc(cs[s])); newacc = sum(1 for s in seeds if acc(cs[s]) and not acc(bs[s]))
                both = [s for s in seeds if acc(bs[s]) and acc(cs[s])]
                cols = []; worse = []
                for n in ("c04", "c6", "c10"):
                    eb = [mabs(bs[s], n) for s in both]; ec = [mabs(cs[s], n) for s in both]
                    pr = [(a, b) for a, b in zip(eb, ec) if a is not None and b is not None]
                    if len(pr) < 2: cols.append("n/a"); continue
                    diff = st.mean(b - a for a, b in pr); band = max(st.pstdev([a for a, b in pr]), 0.05)
                    cols.append("%+.2f(%.2f)" % (diff, band))
                    if diff > band: worse.append(n)
                tb = sum(int(bs[s].get(n + "_trips") or 0) for s in both for n in ("c04", "c6", "c10")); tc = sum(int(cs[s].get(n + "_trips") or 0) for s in both for n in ("c04", "c6", "c10"))
                tab = sum(int(bs[s].get("at_trips") or 0) for s in seeds); tac = sum(int(cs[s].get("at_trips") or 0) for s in seeds)
                tn = sum(int(cs[s].get(n + "_trips") or 0) for s in seeds if acc(cs[s]) and not acc(bs[s]) for n in ("c04", "c6", "c10"))
                print(f"{cand} {br} {lvl} | {-st.mean(dh):+.2f} ({-max(dh):+.2f}..{-min(dh):+.2f}) | {sum(1 for x in dh if x > 0.005)} | {newref} | {newacc} | {sum(acc(bs[s]) for s in seeds)}/{len(seeds)}->{sum(acc(cs[s]) for s in seeds)}/{len(seeds)} | {cols[0]} | {cols[1]} | {cols[2]} | firing {tb}->{tc} (new-accept rows {tn}), autotune {tab}->{tac} | {','.join(worse) or 'no'}")
if sys.argv[1] == "params":
    # params RESDIR CAND [BASE] [TAG]: mean percent change of K, tau, L, Kp, Ti per zone (both accepted), per plant and level
    d, cand = sys.argv[2], sys.argv[3]; base = sys.argv[4] if len(sys.argv) > 4 else "C0"; tag = sys.argv[5] if len(sys.argv) > 5 else ""
    Bl = load(f"{d}/{base}{tag}.csv"); C = load(f"{d}/{cand}{tag}.csv")
    for br in ("nom", "low", "high", "asrun", "onez"):
        for lvl in ("default", "cone6"):
            bs = {r["seed"]: r for r in Bl if r["bracket"] == br and r["level"] == lvl}; both = [(r, bs[r["seed"]]) for r in C if r["bracket"] == br and r["level"] == lvl and r["seed"] in bs and acc(r) and acc(bs[r["seed"]])]
            if not both: continue
            out = []
            for z in range(3 if br != "onez" else 1):
                parts = []
                for k in ("K", "tau", "L", "Kp", "Ti"):
                    v = [100 * (f(r.get(k + str(z))) / f(b.get(k + str(z))) - 1) for r, b in both if f(r.get(k + str(z))) and f(b.get(k + str(z)))]
                    parts.append("%s %+.1f" % (k, st.mean(v)) if v else "%s na" % k)
                out.append("z%d: %s" % (z, " ".join(parts)))
            print(f"{cand} {br} {lvl} n={len(both)} | " + " | ".join(out))
