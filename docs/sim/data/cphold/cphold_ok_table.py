#!/usr/bin/env python3
"""Collect the ownerkiln rows of one or more modes into one CSV: per mode / bracket / current sensors / row: the checkpoint hold (from the phases line), end of run, state, T_test, run flags,
result kinds, gains computed, storable class, and for firing rows the cone error and trips. usage: cphold_ok_table.py <okdir> <out.csv> mode1 mode2 ..."""
import csv, glob, os, re, sys
d, out = sys.argv[1], sys.argv[2]
rows = []
for m in sys.argv[3:]:
    for sub in sorted(glob.glob(os.path.join(d, "m%s_*_*" % m))):
        if not os.path.isdir(sub): continue
        _, br, ct = os.path.basename(sub).split("_", 2)
        rs = os.path.join(sub, "rows_summary.txt")
        if not os.path.exists(rs): continue
        holds = {}
        for f in glob.glob(os.path.join(sub, "at_*.txt")):
            lvl = "cone6" if "cone6" in f else "default"
            t = open(f, errors="replace").read()
            p = re.search(r"phases: RAMP@\d+s HOLD@(\d+)s CLIMB@(\d+)s", t)
            holds[lvl] = (int(p.group(2)) - int(p.group(1))) if p else 0
        for l in open(rs, errors="replace").read().splitlines():
            if not l.strip(): continue
            parts = l.split(" | ")
            kind = parts[4] if len(parts) > 4 else "?"
            lvl = "cone6" if "cone 6 level" in kind else ("default" if "default level" in kind else "")
            t = re.search(r"(DONE|ABORTED|FAULTED|finished|ended unfinished|FAULTED and aborted|START REFUSED)[^,]*, (\d+ h \d+ min)", l)
            tt = re.search(r"T_test ([\d.]+|nan) C", l)
            fl = re.search(r"run flags (0x\w+) \[([^\]]*)\]", l)
            ks = re.search(r"result kinds returned ([A-Z/]+)", l)
            ga = re.search(r"gains computed Kp/Ti: ([^;]*(?:;[^;]*){0,2}); storable: ([\w ]+)", l)
            cone = re.search(r"cone error bottom/mid/top ([-+\d. /]+),", l)
            rows.append(dict(mode=m, bracket=br, ct=ct, row=kind[:70], hold_s=holds.get(lvl, "") if kind.startswith("AUTOTUNE") else "", end=t.group(2) if t else "", state=t.group(1) if t else "", T_test=tt.group(1) if tt else "",
                             flags=("%s [%s]" % (fl.group(1), fl.group(2))) if fl else "", kinds=ks.group(1) if ks else "", gains=ga.group(1) if ga else "", storable=ga.group(2) if ga else "", cone=cone.group(1).strip() if cone else "",
                             trips=("trips 0" if "trips 0" in l else ("trips>0" if "trips " in l else ""))))
seen = set(); ded = []
for r in rows:
    k = (r["mode"], r["bracket"], r["ct"], r["row"], r["end"], r["gains"], r["cone"])
    if k not in seen: seen.add(k); ded.append(r)
rows = ded
w = csv.DictWriter(open(out, "w", newline=""), list(rows[0].keys())); w.writeheader(); w.writerows(rows); print(len(rows), "rows")
