"""AGEFW-3 item 1: when is the notice "your elements are weaker, this program may not reach its top temperature" justified?
Reads the series of sim_agewatch (one process per plant, cone, loss and series, run_one.sh style: AW_AGE_START=3 AW_AGE_N=1 AW_AGE_END=loss, 8 firings),
replays the recorded on-currents through the SHIPPED measurement core (ew_replay.exe = persist/element_watch.c), and for the firings 6 and 7 (three or four ratios
after the references: the kiln figure is shown) asks, from the state shown BEFORE the firing, whether each rule would have printed the notice, and whether
the firing really ended short (a zone 0.35 cone or more under the plan, or not finished) or more than 10 percent later than the same series' healthy firings 0 to 2.
usage: python start_table.py <scratch root with out/ tr/ plants/ ew_replay.exe> [g]            (AGEFW3_ROOT overrides; g = the gradual series)"""
import os, re, sys, subprocess, statistics, collections, math

ROOT = sys.argv[1] if len(sys.argv) > 1 else os.environ.get("AGEFW3_ROOT", r"C:\wt\agefw3_s")
MODE = sys.argv[2] if len(sys.argv) > 2 else ""   # "" = the whole loss at the third firing, "g" = growing over firings 3, 4, 5 (gradual ageing)
OUT, TR, PL = (os.path.join(ROOT, d) for d in ("out", "tr", "plants"))
EXE = os.path.join(ROOT, "ew_replay.exe")
TOPS = {"04": 1056.8, "6": 1212.8, "10": 1276.2}   # the plan's highest target (hold 10 min), C
LIMIT = 1355.0                                      # the kiln's stated maximum in the simulations (RX_KILN_MAX)
PLANTS = ["own3", "own2", "large1", "small3"]
PLANT_TEXT = {"own3": "three zones, owner-like (variant 5)", "own2": "three zones, owner-like (variant 4)", "large1": "one zone, large", "small3": "three zones, small"}
LOSSES = [0, 10, 15, 20, 30]
CONES = ["04", "6", "10"]
SERIES = [1, 2, 3]
ST_WEAKER = 3          # ew_state_t
ST_STEP = 6
NZ = {"own3": 3, "own2": 3, "large1": 1, "small3": 3}
LATE = 1.10            # later than this times the healthy firings' hours
SHORT_CONE = -0.35

def parse_fires(path):
    rows = {}
    for ln in open(path, errors="replace"):
        if not ln.startswith("AWFIRE"):
            continue
        m = re.search(r" k (\d+) .* hours ([\d.]+) finished (\d) faulted (\d) trips (\d+) cone ([-+\d. ]+?) K_before", ln)
        if not m:
            continue
        rows[int(m.group(1))] = dict(hours=float(m.group(2)), fin=int(m.group(3)), flt=int(m.group(4)), trips=int(m.group(5)), cone=[float(x) for x in m.group(6).split()])
    return rows

def replay(tag, series, n):
    r = subprocess.run([EXE, os.path.join(TR, f"{tag}_s{series}"), str(n)], capture_output=True, text=True).stdout
    out = {}
    for ln in r.splitlines():
        p = ln.split()
        if p and p[0] == "EWOUT":
            k, st, z, pc, cnt, need, stage, zones, lu = map(int, p[1:10])
            out[k] = dict(state=st, zone=z, percent=pc, counted=cnt, stage=stage, zones=zones)
    return out

def model_of(plant):
    """per zone (alpha, beta, tamb) of the stored heating model (RXZ lines with alpha/beta), None when the plant file has no loss model"""
    zs = []
    for ln in open(os.path.join(PL, plant + ".txt")):
        if ln.startswith("RXZ"):
            d = dict(zip(ln.split()[2::2], ln.split()[3::2]))
            a, b, t = float(d.get("alpha", 0)), float(d.get("beta", 0)), float(d.get("tamb", 0))
            if a > 0:
                zs.append((a, b, t))
    return zs or None

def u_hold(m, t):
    a, b, ta = m
    k4 = lambda c: (c + 273.15) ** 4
    return a * (t - ta) + b * (k4(t) - k4(ta))

def rules(o, top, model, nz):
    """the notice rules: name -> bool. o = the state shown before the firing. A kiln-wide step (every zone of the kiln dropped in one firing: a loss that came fast) counts as weaker too."""
    allzones = o["state"] == ST_STEP and bin(o["zones"]).count("1") == nz
    weaker = o["state"] == ST_WEAKER or allzones
    p = o["percent"]
    r = {}
    for thr in (10, 15, 20):
        for frac in (0.80, 0.85, 0.90):
            r[f"plain loss>={thr} top>{int(frac*100)}%"] = weaker and p >= thr and top > frac * LIMIT
    r["weaker >=10 alone"] = weaker and p >= 10
    for x in (0.90, 0.95, 1.00):
        if model:
            need = max(u_hold(m, top) for m in model) / max(1e-3, 1.0 - p / 100.0)
            r[f"model need>={x:.2f}"] = weaker and p >= 10 and need >= x
        else:
            r[f"model need>={x:.2f}"] = r["plain loss>=10 top>90%"]   # without a stored model the plain rule stands
    return r

def collect(extra_filter=None):
    cells = collections.defaultdict(list)   # (plant, cone, loss) -> list of dict(truth..., rules...)
    for pl in PLANTS:
        model = model_of(pl)
        for cone in CONES:
            for loss in LOSSES:
                for s in SERIES:
                    tag = f"{pl}_c{cone}_l{loss}{MODE if loss else ''}_s{s}"
                    f = os.path.join(OUT, tag + ".txt")
                    if not os.path.exists(os.path.join(OUT, tag + ".done")) or not os.path.exists(f):
                        continue
                    fires = parse_fires(f)
                    if len(fires) < 8:
                        continue
                    ew = replay(tag, s, 8)
                    base = [fires[k] for k in range(3)]
                    h0 = statistics.median([b["hours"] for b in base])
                    c0 = statistics.median([min(b["cone"]) for b in base])
                    for k in (6, 7):
                        fk = fires[k]
                        if fk["flt"] or fk["trips"]:
                            continue
                        cmin = min(fk["cone"])
                        short = (cmin <= SHORT_CONE) or not fk["fin"]
                        late = fk["hours"] > LATE * h0
                        newshort = ((cmin <= SHORT_CONE) and not (c0 <= SHORT_CONE)) or (not fk["fin"]) or late   # short or late that the healthy firings of the same series did not show
                        shown = ew[k - 1]
                        cells[(pl, cone, loss)].append(dict(short=short or late, newshort=newshort, cmin=cmin, c0=c0, hours=fk["hours"], h0=h0, shown=shown,
                                                            r=rules(shown, TOPS[cone], model, NZ[pl])))
    return cells

def tally(cells, key, truth):
    tp = fp = fn = tn = 0
    for rows in cells.values():
        for x in rows:
            t, p = x[truth], x["r"][key]
            tp += t and p; fp += (not t) and p; fn += t and (not p); tn += (not t) and (not p)
    return tp, fp, fn, tn

def main():
    cells = collect()
    n = sum(len(v) for v in cells.values())
    print(f"## firings judged: {n} (series with 8 firings, firings 6 and 7, state shown before the firing)\n")
    keys = list(next(iter(cells.values()))[0]["r"].keys())
    for truth, label in (("short", "ended short (0.35 cone under, not finished) or more than 10 percent later than the series' healthy firings"),
                         ("newshort", "the same, but short only where the series' healthy firings were not (the loss made the difference)")):
        print(f"### Rules against: {label}\n")
        print("| Rule | notice, firing short or late (hits) | notice, firing fine (false) | no notice, firing short or late (missed) | no notice, fine |")
        print("|---|---|---|---|---|")
        for k in keys:
            tp, fp, fn, tn = tally(cells, k, truth)
            print(f"| {k} | {tp} | {fp} | {fn} | {tn} |")
        print()
    print("### Per cell (notice rule shown first: plain loss>=10 top>90%; then the model rule need>=1.00): firings with the notice / firings short or late (vs healthy) / firings judged\n")
    for pl in PLANTS:
        print(f"**{PLANT_TEXT[pl]}**\n")
        print("| Cone | Loss | judged | shown weaker (percent shown) | plain: notice | plain: of those short or late | short or late (all) | model: notice | model: of those short or late |")
        print("|---|---|---|---|---|---|---|---|---|")
        for cone in CONES:
            for loss in LOSSES:
                rows = cells.get((pl, cone, loss), [])
                if not rows:
                    continue
                kp, km = "plain loss>=10 top>90%", "model need>=1.00"
                nw = [x["shown"]["percent"] for x in rows if x["shown"]["state"] == ST_WEAKER]
                a = sum(x["r"][kp] for x in rows); a_t = sum(x["r"][kp] and x["newshort"] for x in rows)
                b = sum(x["r"][km] for x in rows); b_t = sum(x["r"][km] and x["newshort"] for x in rows)
                tot = sum(x["newshort"] for x in rows)
                print(f"| {cone} | {loss} | {len(rows)} | {len(nw)} ({','.join(map(str, nw))}) | {a} | {a_t} | {tot} | {b} | {b_t} |")
        print()

if __name__ == "__main__":
    main()
