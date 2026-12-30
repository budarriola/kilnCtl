#!/usr/bin/env python3
"""ownerkiln nominal bracket, sensors on: the checkpoint duty shifted by a fixed error (Q2, ownerkiln). usage: ok_bias_table.py <okdir>"""
import re, os, sys
d = sys.argv[1]
def sig(l):
    t = re.search(r"(DONE|FAULTED[^,]*|finished|ended unfinished)[^,]*, (\d+ h \d+ min)", l); k = re.search(r"result kinds returned ([A-Z/]+)", l)
    g = re.search(r"gains computed Kp/Ti: ([^;]*;[^;]*;[^;]*); storable: ([\w ]+)", l); c = re.search(r"cone error bottom/mid/top ([-+\d. /]+),", l)
    f = re.search(r"run flags (0x\w+)", l); tt = re.search(r"T_test ([\d.]+) C", l); lv = "cone6" if "cone 6 level" in l else ("default" if "default level" in l else "fire")
    return "%s: %s T_test %s %s %s flags %s | Kp/Ti %s | %s%s" % (lv, t.group(2) if t else "-", tt.group(1) if tt else "-", k.group(1) if k else "", "", f.group(1) if f else "", g.group(1) if g else "-", g.group(2) if g else "-", (" | cone " + c.group(1)) if c else "")
for tag in ["m0"] + ["mb" + b for b in ["-0.10", "-0.05", "-0.02", "0.02", "0.05", "0.10"]]:
    f = os.path.join(d, tag + "_nom_on", "rows_summary.txt")
    if not os.path.exists(f): print(tag, "missing"); continue
    print("== " + tag)
    for l in open(f).read().splitlines():
        if l.strip() and "SHADOW" not in l: print("   " + sig(l))
