#!/usr/bin/env python3
"""Step 1 (AT-HEADROOM P4 reach): per run in which HR-C P reaches 0.80 for 10 min (base trajectory, log-only run KILN_RE_NOFIRE): T, stated level, P, dP/dT, P_reach, base outcome.
  python step1.py DATA_ROOT [--out FILE.tsv]   (DATA_ROOT = .../p4reach; reads rows/log/raw_*/at_*_relay.txt + rows_summary.txt and std/log/std_*.txt)
Event = the first 10 min HR-C print with c80 >= 60 (P at or over 0.80 for 10 min on the rail) and at least 4 values in the slope window (the rule's own minimum); 'cross' = the first print with c80 >= 60 whatever nn.
stored = DONE, dwell measured, no blocking flag (own rows: storable automatic / on request). at_stated = base T_test within 1 C of the stated level."""
import os, re, sys, glob
BLOCK = 0x4000 | 0x80 | 0x800 | 0x01 | 0x2000 | 0x10000 | 0x20000 | 0x80000 | 0x100000 | 0x200000 | 0x400000 | 0x800000 | 0x1000000  # AUTOTUNE_AZ_ACCEPT_BLOCK_FLAGS
REQ = 0x10000 | 0x400000 | 0x800000  # AUTOTUNE_AZ_ACCEPT_REQUEST_FLAGS (saveable on request)
def stored_ok(st, fl): return st == 5 and bool(fl & 0x100) and not (fl & 0x200) and ((fl & BLOCK) & ~REQ) == 0
DWELL_DONE = 0x100
R = re.compile(r"HRCR n=(\d+) T ([\d.]+) Tst ([\d.]+) zone (\d) P ([-\d.]+) nn (\d+) slope ([-\d.e]+) se ([-\d.e]+) Preach ([\d.]+) thr ([\d.]+) c80 (\d+) rail (\d)")
def ev(m):
    n, T, Tst, z, P, nn, sl, se, pr, thr, c80, rail = m.groups()
    sl = float(sl); se = float(se); P = float(P); T = float(T); Tst = float(Tst); nn = int(nn)
    plain = P + max(sl, 0.0) * (Tst - T) if nn >= 4 else P
    lcb = P + max(sl - se, 0.0) * (Tst - T) if nn >= 4 else P
    return dict(n=int(n), T=T, Tst=Tst, zone=int(z), P=P, nn=nn, slope=sl, se=se, Pr_lcb=lcb, Pr_plain=plain, c80=int(c80), fire_h=int(n) * 10 / 3600.0)
def pick(evs):
    cross = next((e for e in evs if e["c80"] >= 60), None)
    e = next((e for e in evs if e["c80"] >= 60 and e["nn"] >= 4), None)
    return cross, e
def hm(h): m = int(round(h * 60)); return "%d h %02d min" % (m // 60, m % 60)
def std_rows(path, tag):
    out = []; head = ""; pend = []; tt = float("nan"); ts = float("nan"); seen = {}
    for l in open(path, errors="replace").read().splitlines():
        if re.match(r"^(-- |## |### )", l): head = l.strip()[:60]
        m = R.search(l)
        if m: pend.append(ev(m)); continue
        m = re.match(r"\s+T_test ([\d.]+|nan) \(T\* ([\d.]+)", l)
        if m: tt = float(m.group(1)); ts = float(m.group(2)); continue
        m = re.match(r"\s+(\S+): ticks=(\d+) \(([\d.]+) h\) state=(\d+) flags=(0x[0-9A-Fa-f]+)", l)
        if m:
            name = m.group(1); k = (head, name); seen[k] = seen.get(k, 0) + 1
            cross, e = pick(pend)
            if cross:
                fl = int(m.group(5), 16); st = int(m.group(4)); stated = cross["Tst"]
                stored = stored_ok(st, fl)
                row = dict(src=tag, row="%s | %s #%d" % (head[:40], name, seen[k]), state="st%d %s" % (st, m.group(5)), ttest=tt, tstar=ts, end_h=float(m.group(3)), stored=stored,
                           at_stated=bool(tt == tt and tt >= stated - 1.0), cross=cross)
                row.update(e if e else cross); row["noevent"] = e is None
                out.append(row)
            pend = []; tt = float("nan"); ts = float("nan")
    return out
def own_rows(root):
    out = []
    for f in sorted(glob.glob(os.path.join(root, "rows", "log", "raw_*", "at_*_relay.txt"))):
        b = os.path.basename(f); m = re.match(r"at_(\w+)_ct(on|off)_(cone6|default)_relay.txt", b)
        br, ct, lv = m.groups()
        evs = [ev(x) for x in R.finditer(open(f, errors="replace").read())]
        cross, e = pick(evs)
        summ = open(os.path.join(os.path.dirname(f), "rows_summary.txt")).read().splitlines()
        sl = [s for s in summ if ("cone 6 level" if lv == "cone6" else "default level") in s]
        s = sl[0] if sl else ""
        done = "| DONE," in s; tm = re.search(r"T_test ([\d.]+) C", s); tt = float(tm.group(1)) if tm else float("nan")
        sv = re.search(r"storable: (.*)$", s); sv = sv.group(1).strip() if sv else "?"
        em = re.search(r"(?:DONE|NOT DONE), (\d+) h (\d+) min", s); eh = int(em.group(1)) + int(em.group(2)) / 60 if em else float("nan")
        stated = 1222.2 if lv == "cone6" else 948.5
        row = dict(src="own", row="%s ct%s %s" % (br, ct, lv), state=("DONE" if done else "NOT DONE") + "/" + sv, ttest=tt, tstar=float("nan"), end_h=eh,
                   stored=done and sv in ("automatic", "on request"), at_stated=bool(tt == tt and tt >= stated - 1.0), cross=cross)
        if not cross: row["none"] = True; row["Tst"] = stated
        else: row.update(e if e else cross); row["noevent"] = e is None
        out.append(row)
    return out
def all_rows(root):
    rows = own_rows(root)
    for x in ("e3q", "m1", "tube"):
        p = os.path.join(root, "std", "log", "std_%s.txt" % x)
        if os.path.exists(p): rows += std_rows(p, x)
    return rows
if __name__ == "__main__":
    root = sys.argv[1]
    rows = all_rows(root)
    out = open(sys.argv[sys.argv.index("--out") + 1], "w", newline="\n") if "--out" in sys.argv else sys.stdout
    out.write("src\trow\tbase_state\tT_C\tTstated_C\tP\tnn\tdPdT\tse\tP_reach_lcb\tP_reach_plain\tfire_at\tcross_nn\tbase_ttest\tTstar\tbase_end\tstored\tat_stated\n")
    seen = set()
    for r in rows:
        if r.get("none"):
            out.write("%s\t%s\t%s\t-\t%.1f\t-\t-\t-\t-\t-\t-\t-\t-\t%.1f\t-\t%s\t%s\t%s\n" % (r["src"], r["row"], r["state"], r["Tst"], r["ttest"], hm(r["end_h"]) if r["end_h"] == r["end_h"] else "?", "Y" if r["stored"] else "n", "Y" if r["at_stated"] else "n")); continue
        key = (r["src"], r["row"].split("|")[-1].split("#")[0], round(r["T"], 1), round(r["P"], 4), r["ttest"])
        if r["src"] != "own" and key in seen: continue
        seen.add(key)
        out.write("%s\t%s\t%s\t%.1f\t%.1f\t%.4f\t%d\t%.6f\t%.6f\t%.4f\t%.4f\t%s\t%d\t%.1f\t%.1f\t%s\t%s\t%s\n" % (r["src"], r["row"], r["state"], r["T"], r["Tst"], r["P"], r["nn"], r["slope"], r["se"], r["Pr_lcb"], r["Pr_plain"], hm(r["fire_h"]),
              r["cross"]["nn"], r["ttest"], r["tstar"], hm(r["end_h"]) if r["end_h"] == r["end_h"] else "?", "Y" if r["stored"] else "n", "Y" if r["at_stated"] else "n"))
