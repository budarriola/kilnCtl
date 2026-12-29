#!/usr/bin/env python3
"""ADAPTCMP study tables (docs/sim/ADAPTCMP_STUDY.md). Reads the ADCHEAD / ADCFIRE / ADCWHY lines sim_adaptcmp.exe prints
(rows/<plant>_<seq>_<arm>.txt, arm 0 = learning OFF, 1 = ON) and prints the markdown tables of the study.
usage: adaptcmp_tables.py <rows_dir> [section]   section: main | path | worse | weak | why | all (default all)"""
import os, re, sys, glob, collections

KEYS = ["cone", "K_before", "K_after", "Kp_before", "Kp_after", "Ki_after", "ring", "applied", "ratio", "fit", "base", "coupling_writes", "end_state", "peak"]
ZN = ["bot", "mid", "top"]
PLANTS = ["ok3", "large3", "small3", "oz22", "oz44"]
PNAME = {"ok3": "ownerkiln3 (3 zones)", "large3": "large 3-zone (x1.5 mass)", "small3": "small 3-zone (fast)", "oz22": "one-zone, 22000", "oz44": "one-zone, large 44000"}
SEQS = ["a", "b", "c", "d", "e", "f", "gp", "gm", "h1", "h2", "i", "q", "qp", "qm", "qf"]
SNAME = {"a": "a cone 6 x8", "b": "b alt 04/6", "c": "c cone 10", "d": "d no hold", "e": "e load", "f": "f aging", "gp": "g K+30%", "gm": "g K-30%", "h1": "h TC +5 C", "h2": "h TC drop", "i": "i stopped", "q": "q ladder", "qp": "q ladder K+30%", "qm": "q ladder K-30%", "qf": "q ladder + aging"}


def parse(path):
    rows = {}
    why = collections.defaultdict(dict)
    wall = None
    for line in open(path, errors="replace"):
        if line.startswith("WALL"):
            wall = line.split()[1]
        m = re.match(r'ADCFIRE tag (\S+) seq (\S+) learn (\d) k (\d+) prof "([^"]*)" hours (\S+) finished (\d) faulted (\d) trips (\d+) (.*)', line)
        if m:
            tail = m.group(10).split()
            seg, cur = {}, None
            for t in tail:
                if t in KEYS:
                    cur = t
                    seg[cur] = []
                elif cur:
                    seg[cur].append(t)
            d = dict(k=int(m.group(4)), prof=m.group(5), hours=float(m.group(6)), finished=int(m.group(7)), faulted=int(m.group(8)), trips=int(m.group(9)))
            d["cone"] = [float(x) for x in seg["cone"]]
            for key in ("K_before", "K_after", "Kp_before", "Kp_after", "Ki_after"):
                d[key] = [float(x) for x in seg[key]]
            d["ring"] = [int(x) for x in seg["ring"]]
            d["applied"] = [int(x) for x in seg["applied"]]
            d["ratio"] = [tuple(float(y) for y in x.split("/")) for x in seg["ratio"]]
            d["fit"] = [(float(x.split("/")[0]), int(x.split("/")[1])) for x in seg["fit"]]
            d["base"] = [float(x) for x in seg["base"]]
            rows[d["k"]] = d
        m = re.match(r'ADCWHY tag \S+ seq \S+ learn \d k (\d+) zone (\d) refusal "([^"]*)"', line)
        if m:
            why[int(m.group(1))][int(m.group(2))] = m.group(3)
    return rows, why, wall


def load(d):
    data = {}
    for f in glob.glob(os.path.join(d, "*.txt")):
        b = os.path.basename(f)[:-4].split("_")
        if len(b) != 3:
            continue
        p, s, l = b[0], b[1], int(b[2])
        data[(p, s, l)] = parse(f)
    return data


def f2(x):
    return "%+.2f" % x


def stats(rows, nz, skip=()):
    ks = [k for k in sorted(rows) if k not in skip]
    if not ks:
        return None
    out = {}
    out["end"] = [rows[ks[-1]]["cone"][z] for z in range(nz)] if ks else [float("nan")] * nz
    out["over"] = [max(rows[k]["cone"][z] for k in ks) for z in range(nz)]
    out["under"] = [min(rows[k]["cone"][z] for k in ks) for z in range(nz)]
    out["faults"] = sum(rows[k]["faulted"] for k in rows)
    out["unfin"] = sum(1 for k in rows if not rows[k]["finished"] and not rows[k]["faulted"])
    out["hours"] = sum(rows[k]["hours"] for k in ks) / max(1, len(ks))
    return out


def main_table(data):
    print("| plant | sequence | arm | end error (cone) | worst over | worst under | faults | unfinished | mean h | firings |")
    print("|---|---|---|---|---|---|---|---|---|---|")
    for p in PLANTS:
        for s in SEQS:
            for l in (0, 1):
                if (p, s, l) not in data:
                    continue
                rows = data[(p, s, l)][0]
                nz = len(rows[0]["cone"]) if rows else 3
                skip = (3,) if s == "i" else ()
                st = stats(rows, nz, skip)
                if st is None:
                    continue
                fm = lambda v: " / ".join(f2(x) for x in v)
                print("| %s | %s | %s | %s | %s | %s | %d | %d | %.1f | %d |" % (PNAME[p], SNAME[s], "ON" if l else "OFF", fm(st["end"]), fm(st["over"]), fm(st["under"]), st["faults"], st["unfin"], st["hours"], len(rows)))


def worse_table(data, thr=0.1):
    print("| plant | sequence | firing | zone | OFF error | ON error | ON worse by | ON K / OFF K (stored before) | learner state before (ring, applied) | why |")
    print("|---|---|---|---|---|---|---|---|---|---|")
    n = 0
    ident0 = bad0 = 0
    for p in PLANTS:
        for s in SEQS:
            if (p, s, 0) not in data or (p, s, 1) not in data:
                continue
            off, on = data[(p, s, 0)][0], data[(p, s, 1)][0]
            why = data[(p, s, 1)][1]
            if 0 in off and 0 in on:
                ident0 += 1
                if any(abs(a - b) > 1e-9 for a, b in zip(off[0]["cone"], on[0]["cone"])) or abs(off[0]["hours"] - on[0]["hours"]) > 1e-9:
                    bad0 += 1
            for k in sorted(set(off) & set(on)):
                if s == "i" and k == 3:
                    continue
                if not (off[k]["finished"] and on[k]["finished"]):
                    continue
                for z in range(len(on[k]["cone"])):
                    dw = abs(on[k]["cone"][z]) - abs(off[k]["cone"][z])
                    if dw > thr:
                        n += 1
                        prev = on[k - 1] if k > 0 and (k - 1) in on else None
                        st = "firing %d: ring %d applied %d" % (k, prev["ring"][z], prev["applied"][z]) if prev else "first firing (learner untouched)"
                        print("| %s | %s | %d | %s | %s | %s | %+.2f | %.0f / %.0f | %s | %s |" % (PNAME[p], SNAME[s], k, ZN[z] if len(on[k]["cone"]) == 3 else "zone", f2(off[k]["cone"][z]), f2(on[k]["cone"][z]), dw, on[k]["K_before"][z], off[k]["K_before"][z], st, why.get(k - 1, {}).get(z, "")[:60] if k > 0 else ""))
    print("\n%d firing-zones worse with learning ON by more than %.2f cone (both arms finished). Firing 0 identical in both arms: %d of %d sequences differ (0 expected: nothing was learned yet)." % (n, thr, bad0, ident0))


def path_table(data):
    print("| plant | sequence | zone | K path over the firings (stored K after each firing) | Kp path | firings with a change | last 3 firings change |")
    print("|---|---|---|---|---|---|---|")
    for p in PLANTS:
        for s in SEQS:
            if (p, s, 1) not in data:
                continue
            rows = data[(p, s, 1)][0]
            if not rows:
                continue
            nz = len(rows[0]["cone"])
            ks = sorted(rows)
            for z in range(nz):
                k0 = rows[ks[0]]["K_before"][z]
                path = [k0] + [rows[k]["K_after"][z] for k in ks]
                kp0 = rows[ks[0]]["Kp_before"][z]
                kpp = [kp0] + [rows[k]["Kp_after"][z] for k in ks]
                nch = sum(1 for a, b in zip(path, path[1:]) if abs(b - a) > 1e-3 * a)
                if nch == 0:
                    continue
                last3 = (path[-1] / path[-4] - 1) * 100 if len(path) >= 4 else float("nan")
                print("| %s | %s | %s | %s | %s | %d | %+.1f%% |" % (PNAME[p], SNAME[s], ZN[z] if nz == 3 else "zone", " > ".join("%.0f" % x for x in path), " > ".join("%.4f" % x for x in kpp), nch, last3))


def weak_table(data):
    print("| plant | sequence | arm | first firing the stored-K warning (ratio < 0.7) shows | first firing a measure-only warning (fit K / baseline < 0.7, 4+ observations) would show | final stored K / baseline | smallest fit / baseline |")
    print("|---|---|---|---|---|---|---|")
    for p in PLANTS:
        for s in SEQS:
            if (p, s, 1) not in data:
                continue
            rows = data[(p, s, 1)][0]
            if not rows:
                continue
            nz = len(rows[0]["cone"])
            res = []
            for z in range(nz):
                fw = None
                mw = None
                minfit = 9.0
                for k in sorted(rows):
                    r = rows[k]["ratio"][z]
                    if fw is None and r[1] > 0:
                        fw = k + 1
                    kf, n = rows[k]["fit"][z]
                    if kf > 0 and n >= 4:
                        minfit = min(minfit, kf / rows[k]["base"][z])
                        if mw is None and kf / rows[k]["base"][z] < 0.7:
                            mw = k + 1
                last = rows[max(rows)]["ratio"][z][0]
                res.append((fw, mw, last, minfit))
            if all(r[0] is None and r[1] is None for r in res) and s not in ("f",):
                print("| %s | %s | ON | none | none | %s | %s |" % (PNAME[p], SNAME[s], " / ".join("%.2f" % r[2] for r in res), " / ".join("%.2f" % r[3] if r[3] < 9 else "-" for r in res)))
            else:
                print("| %s | %s | ON | %s | %s | %s | %s |" % (PNAME[p], SNAME[s], " / ".join(str(r[0]) if r[0] else "-" for r in res), " / ".join(str(r[1]) if r[1] else "-" for r in res), " / ".join("%.2f" % r[2] for r in res), " / ".join("%.2f" % r[3] if r[3] < 9 else "-" for r in res)))


def why_table(data):
    cls = [("stretched", "run stretched"), ("fewobs", "only "), ("clustered", "too clustered"), ("implausible", "implausible"), ("stopped", "faulted or stopped"), ("gathering", "still gathering"), ("applied/none", "")]
    col = {}
    for (p, s, l), (rows, why, w) in data.items():
        if l != 1:
            continue
        for k, zz in why.items():
            for z, txt in zz.items():
                for name, pat in cls:
                    if (pat and pat in txt) or (not pat):
                        col[(p, name)] = col.get((p, name), 0) + 1
                        break
    print("| plant (ON arms, all sequences, all zone-firings) | " + " | ".join(c[0] for c in cls) + " |")
    print("|---|" + "---|" * len(cls))
    for p in PLANTS:
        print("| %s | " % PNAME[p] + " | ".join(str(col.get((p, c[0]), 0)) for c in cls) + " |")


if __name__ == "__main__":
    d = sys.argv[1]
    sec = sys.argv[2] if len(sys.argv) > 2 else "all"
    data = load(d)
    for name, fn in (("main", main_table), ("path", path_table), ("worse", worse_table), ("weak", weak_table), ("why", why_table)):
        if sec in ("all", name):
            print("\n### %s\n" % name)
            fn(data)
