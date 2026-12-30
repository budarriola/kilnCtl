#!/usr/bin/env python3
"""Compact table of the ownerkiln rows of run_rows.py outputs: summ.py ROOT CONFIG[,CONFIG] [ct]  (ct on|off, default on).
Per row: bracket, level, end state, time (h min), T_test, kinds, flags, saveable, HR-C fire window (when the scratch print is in the raw log)."""
import os, re, sys
root = sys.argv[1]; cfgs = sys.argv[2].split(","); cts = sys.argv[3].split(",") if len(sys.argv) > 3 else ["on"]
for c in cfgs:
    for ct in cts:
        for b in ("nom", "low", "high", "asrun"):
            d = os.path.join(root, c, "raw_%s_ct%s_z3" % (b, ct))
            f = os.path.join(d, "rows_summary.txt")
            if not os.path.exists(f): print(c, b, ct, "MISSING"); continue
            for l in open(f):
                m = re.search(r"AUTOTUNE (cone 6|default) level.*?result kinds returned (\S+) \| (DONE|NOT DONE|[A-Z ]+?), (\d+ h \d+ min), T_test (\S+) C.*?run flags 0x(\w+) \[([^\]]*)\].*?storable: (.*)$", l)
                if not m: print(c, b, ct, "UNPARSED", l[:100]); continue
                lvl = m.group(1)
                fire = ""
                raw = os.path.join(d, "at_%s_ct%s_%s_relay.txt" % (b, ct, "cone6" if lvl == "cone 6" else "default"))
                if os.path.exists(raw):
                    t = open(raw).read()
                    fm = re.search(r"HRC FIRE n=(\d+) zone (\d) level ([\d.]+) P ([\d.]+) thr ([\d.]+)", t)
                    if fm: n = int(fm.group(1)) * 10; fire = " fire@%dh%02d lvl %s P %s thr %s" % (n // 3600, n % 3600 // 60, fm.group(3), fm.group(4), fm.group(5))
                print("%-5s %-5s ct%-3s %-7s %-8s %-11s T%-5s %-22s sv=%s%s | %s" % (c, b, ct, lvl, m.group(3), m.group(4), m.group(5), m.group(2), m.group(8), fire, m.group(7)))
