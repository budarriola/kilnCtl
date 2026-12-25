"""Compact table from g1q_matrix.ps1 CSV output(s): one line per plant and gain arm.
Usage: python g1q_summ.py label=file.csv [label=file.csv ...]   (one column group per label)"""
import csv, re, sys, collections

def load(path):
    out = collections.OrderedDict()
    for line in open(path, encoding="utf-8-sig"):
        line = line.rstrip("\n")
        if line.startswith("plant,arm"):
            continue
        m = re.match(r"^([^,]+),([^,]+),(.*)$", line)
        plant, arm, rest = m.groups()
        key = (plant, arm)
        d = out.setdefault(key, {"rows": {}, "gains": ""})
        if rest.startswith("(no rows"):
            d["rows"]["none"] = "no gains/aborted"
            continue
        # row,ct,guard,time_s,hm,field,gains  (row text may contain commas)
        mm = re.match(r"^(.*?),(on|off),([^,]*),([^,]*),([^,]*),([^,]*),(.*)$", rest)
        row, ct, guard, ts, hm, field, gains = mm.groups()
        short = "300" if row.startswith("300") else "1150"
        g = guard.split(" ")[0] if guard != "NOT DETECTED" else "NONE"
        val = f"{g} {ts}s ({hm}) {field}C" if guard != "NOT DETECTED" else f"NOT DETECTED ({field}C)"
        d["rows"][(short, ct)] = val
        mk = re.search(r"z0 own kind (\d) Kp ([0-9.]+) Ti (\d+)", gains)
        if mk:
            d["gains"] = f"kind {mk.group(1)} Kp {mk.group(2)} Ti {mk.group(3)}"
    return out

args = [a.split("=", 1) for a in sys.argv[1:]]
data = [(lab, load(f)) for lab, f in args]
keys = list(data[0][1].keys())
for k in keys:
    print(f"{k[0]:11s} {k[1]:8s}", end="")
    for lab, d in data:
        r = d.get(k)
        if not r:
            print(f" || {lab}: -", end=""); continue
        rows = r["rows"]
        if "none" in rows:
            print(f" || {lab}: {rows['none']}", end=""); continue
        print(f" || {lab}: [{r['gains']}] 300off {rows.get(('300','off'),'-')}; 300on {rows.get(('300','on'),'-')}; 1150 {rows.get(('1150','off'),'-')}", end="")
    print()
